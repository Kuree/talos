//===- PrepareReleases.cpp - What the release of a variable evaluates -----===//
//
// The release of a variable reestablishes the assignment that drives it and
// evaluates that assignment again (IEEE 1800-2023 10.6.2). A call can have
// observable effects even when its result stays the same. A ref port and
// its actual share the same storage (23.3.3.2).
//
//===----------------------------------------------------------------------===//

#include "CaseChecks.h"
#include "PrepareDesign.h"

#include "DesignDescriptorMaterializer.h"
#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareTopology.h"

#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/Simulation/ClockedSample.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

static SymbolRefAttr getReferencedVariable(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  return {};
}

static std::optional<StringRef> getVariablePath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

} // namespace

bool canWaitForRead(Operation *reference, Operation *declaration,
                    const llvm::StringMap<DescriptorInfo> &descriptors) {
  // A call may write the variables of another subroutine. The place of an
  // object that a handle selects, and the contents of a container, are not
  // known here.
  if (declaration->getParentOfType<semantic::SVSubroutineSymbolOp>())
    return false;
  std::optional<StringRef> path = getVariablePath(reference);
  StringRef resolvedPath = path ? *path : getHierarchyName(declaration);
  if (resolvedPath.empty())
    return false;
  auto found = descriptors.find(resolvedPath);
  if (found == descriptors.end() ||
      (found->second.kind != DescriptorInfo::Kind::Storage &&
       found->second.kind != DescriptorInfo::Kind::Net) ||
      !sim::getSampledValueWidth(found->second.type).has_value())
    return false;
  SmallVector<sim::ManagedHandleSlot> managedSlots;
  if (!sim::getManagedHandleSlots(found->second.type, managedSlots))
    return false;
  return llvm::all_of(managedSlots, [](const sim::ManagedHandleSlot &slot) {
    return slot.kindMask ==
           static_cast<uint32_t>(sim::ManagedHandleKind::String);
  });
}

uint64_t DesignPreparation::declareInternalStorage(std::string path,
                                                   StringRef label, Type type,
                                                   Operation *source) {
  while (descriptors.count(path))
    path += '$';
  DescriptorInfo storage{DescriptorInfo::Kind::Storage, nextStorageId++,
                         getScopeId(source), type,
                         sim::NetResolutionKind::Wire};
  storage.rootType = type;
  descriptors[path] = storage;
  auto declaration = sim::SimStorageDeclOp::create(
      builder, getSemanticLocation(source), storage.id, storage.scopeId, type,
      sim::Lifetime::Design, builder.getStringAttr(path),
      builder.getStringAttr(label), schedule::ComputeObservabilityKindAttr{},
      sim::VPITypeSemanticsAttr{});
  sim::mark<sim::metadata::InternalState>(declaration);
  return storage.id;
}

void DesignPreparation::prepareReleases() {
  Type i64 = builder.getI64Type();
  auto declareStorage = [&](std::string path, StringRef label,
                            Operation *source) {
    return declareInternalStorage(std::move(path), label, i64, source);
  };
  auto addEpoch = [&](Operation *op, uint64_t epoch) {
    SmallVector<int64_t> epochs;
    if (auto earlier = sim::get<sim::metadata::ReleaseEpochStorage>(op))
      llvm::append_range(epochs, earlier.asArrayRef());
    if (!llvm::is_contained(epochs, static_cast<int64_t>(epoch)))
      epochs.push_back(epoch);
    sim::set<sim::metadata::ReleaseEpochStorage>(
        op, builder.getDenseI64ArrayAttr(epochs));
  };

  struct ReleasedVariable {
    // The operand of each release that names the variable.
    SmallVector<Operation *> releases;
    // The epochs that a release advances.
    SmallVector<uint64_t> epochs;
    // Names which set or clear the active procedural assignment.
    SmallVector<Operation *> assigns;
    bool repeatAssign = false;
    // Holds the epoch of the procedural assign that is active, or 0.
    std::optional<uint64_t> owner;
    // The offset and width of each part that is evaluated without a delay.
    SmallVector<int64_t> reevaluatedBits;
  };
  llvm::MapVector<uint64_t, ReleasedVariable> released;
  auto findReleased = [&](StringRef path,
                          bool create = false) -> ReleasedVariable * {
    auto storage = descriptors.find(path);
    if (storage == descriptors.end() ||
        storage->second.kind != DescriptorInfo::Kind::Storage)
      return nullptr;
    // A VPI release can reach any variable.
    uint64_t id = storage->second.id;
    if (create || enableVPITimingWrites)
      return &released[id];
    auto found = released.find(id);
    return found == released.end() ? nullptr : &found->second;
  };
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      release.walk([&](Operation *value) {
        if (auto path = getVariablePath(value))
          if (auto *variable = findReleased(*path, /*create=*/true))
            variable->releases.push_back(value);
      });
  });
  if (released.empty() && !enableVPITimingWrites)
    return;

  // `bits` is empty for a part whose place is not known here.
  using BitWindow = std::optional<std::pair<uint64_t, uint64_t>>;
  auto addDriver = [&](StringRef path, Operation *driver, bool delayed,
                       BitWindow bits) {
    ReleasedVariable *variable = findReleased(path);
    if (!variable)
      return;
    if (variable->epochs.empty())
      variable->epochs.push_back(declareStorage(
          (path + ".$release_epoch").str(), "__talos_release_epoch", driver));
    addEpoch(driver, variable->epochs.front());
    if (!delayed && bits)
      variable->reevaluatedBits.append({static_cast<int64_t>(bits->first),
                                        static_cast<int64_t>(bits->second)});
  };
  auto getWholeVariable = [&](StringRef path) -> BitWindow {
    auto variable = descriptors.find(path);
    if (variable == descriptors.end())
      return std::nullopt;
    auto width = sim::getElementStorageSpan(variable->second.type);
    return width ? BitWindow({0, *width}) : std::nullopt;
  };
  // Visits each variable that the assignment target `target` names.
  auto addTargets = [&](Operation *target, Operation *driver, bool delayed) {
    target->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      if (!path)
        return;
      BitWindow bits = getWholeVariable(*path);
      for (Operation *selected = value; selected != target;) {
        Operation *select = selected->getParentOp();
        if (!isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(select))
          break;
        // An index is read, not driven.
        if (getChildren(select).front() != selected)
          return;
        BitWindow window = getStaticSelectWindow(select);
        bits = bits && window
                   ? BitWindow({bits->first + window->first, window->second})
                   : std::nullopt;
        selected = select;
      }
      addDriver(*path, driver, delayed, bits);
    });
  };

  // The driver already waits for its variable and net operands, including
  // whole handles and containers. Following a handle can read something
  // else. Always repeat calls, including built-in methods (10.6.2).
  auto needsEvaluation = [&](Operation *expression) {
    return expression
        ->walk([&](Operation *op) {
          if (isa<semantic::SVCallExpressionOp,
                  semantic::SVNewClassExpressionOp,
                  semantic::SVCopyClassExpressionOp,
                  semantic::SVAssignmentExpressionOp>(op) ||
              sim::has<sim::metadata::ClassField>(op))
            return WalkResult::interrupt();
          if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op);
              unary && isIncrementOrDecrement(unary.getOperatorKind()))
            return WalkResult::interrupt();
          // A missing associative key can warn on a read (7.8.6).
          if (isa<semantic::SVMemberAccessExpressionOp,
                  semantic::SVElementSelectExpressionOp>(op)) {
            auto children = getChildren(op);
            if (children.empty())
              return WalkResult::interrupt();
            auto type =
                children.front()->getAttrOfType<TypeAttr>("semantic_type");
            if (!type ||
                isa<semantic::ClassHandleType, semantic::VirtualInterfaceType,
                    semantic::AssocArrayType>(type.getValue()))
              return WalkResult::interrupt();
          }
          if (auto ref = getReferencedVariable(op)) {
            auto path = getVariablePath(op);
            auto found = path ? descriptors.find(*path) : descriptors.end();
            if (found != descriptors.end() &&
                (found->second.kind == DescriptorInfo::Kind::Storage ||
                 found->second.kind == DescriptorInfo::Kind::Net))
              return WalkResult::advance();
            if (!isa_and_nonnull<semantic::SVParameterSymbolOp,
                                 semantic::SVEnumValueSymbolOp,
                                 semantic::SVSpecparamSymbolOp>(
                    semanticSymbols.lookup(ref.getLeafReference().getValue())))
              return WalkResult::interrupt();
          }
          return WalkResult::advance();
        })
        .wasInterrupted();
  };

  semanticRoot.walk([&](semantic::SVContinuousAssignSymbolOp driver) {
    auto delays = driver->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
    const bool delayed =
        getRuntimePropagationDelay(driver) ||
        (delays && llvm::any_of(delays.asArrayRef(),
                                [](int64_t delay) { return delay != 0; }));
    driver.walk([&](semantic::SVAssignmentExpressionOp assignment) {
      SmallVector<Operation *> sides = getChildren(assignment);
      if (assignment->getParentOp() == driver && sides.size() == 2 &&
          needsEvaluation(sides[1]))
        addTargets(sides[0], assignment, delayed);
    });
  });
  for (semantic::SVPortConnectionOp connection : portAliases.connections) {
    const bool input =
        connection.getDirection() == semantic::SVArgumentDirection::In;
    if (!input &&
        connection.getDirection() != semantic::SVArgumentDirection::Out)
      continue;
    Region &source = input ? connection.getActual() : connection.getInternal();
    Region &target = input ? connection.getInternal() : connection.getActual();
    if (source.empty() ||
        llvm::none_of(source.front(), [&](Operation &expression) {
          return needsEvaluation(&expression);
        }))
      continue;
    if (!target.empty() && !target.front().empty()) {
      for (Operation &expression : target.front())
        addTargets(&expression, connection, /*delayed=*/false);
    } else if (auto path = connection.getInternalPath(); path && input) {
      addDriver(*path, connection, /*delayed=*/false, getWholeVariable(*path));
    }
  }

  // Of the procedural assigns of a variable, only the active one may run again
  // (10.6.1). Each has its own epoch, and the variable's owner storage tells
  // which one a release advances.
  semanticRoot.walk([&](semantic::SVProceduralAssignStatementOp assign) {
    SmallVector<Operation *> children = getChildren(assign);
    if (assign.getIsForce() || children.size() != 1 ||
        !isa<semantic::SVAssignmentExpressionOp>(children.front()))
      return;
    SmallVector<Operation *> sides = getChildren(children.front());
    if (sides.size() != 2)
      return;
    const bool evaluatedAgain = needsEvaluation(sides[1]);
    std::optional<uint64_t> epoch;
    sides[0]->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      ReleasedVariable *variable = path ? findReleased(*path) : nullptr;
      if (!variable)
        return;
      variable->assigns.push_back(value);
      if (!evaluatedAgain)
        return;
      variable->repeatAssign = true;
      if (!epoch) {
        epoch = declareStorage((*path + ".$release_epoch").str(),
                               "__talos_release_epoch", assign);
        addEpoch(assign, *epoch);
      }
      variable->epochs.push_back(*epoch);
    });
  });
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp deassign) {
    if (!deassign.getIsRelease())
      deassign.walk([&](Operation *value) {
        if (std::optional<StringRef> path = getVariablePath(value))
          if (auto *variable = findReleased(*path))
            variable->assigns.push_back(value);
      });
  });

  auto describeRelease = [&](Operation *op, const ReleasedVariable &variable) {
    for (uint64_t epoch : variable.epochs)
      addEpoch(op, epoch);
    if (variable.owner)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          op, builder.getI64IntegerAttr(*variable.owner));
    if (!variable.reevaluatedBits.empty())
      sim::set<sim::metadata::ReleaseReevaluatedBits>(
          op, builder.getDenseI64ArrayAttr(variable.reevaluatedBits));
  };
  for (auto &[id, variable] : released) {
    if (variable.repeatAssign) {
      Operation *first = variable.assigns.front();
      variable.owner =
          declareStorage((*getVariablePath(first) + ".$release_owner").str(),
                         "__talos_release_owner", first);
      for (Operation *name : variable.assigns)
        sim::set<sim::metadata::ReleaseOwnerStorage>(
            name, builder.getI64IntegerAttr(*variable.owner));
    }
    for (Operation *release : variable.releases)
      describeRelease(release, variable);
  }
  if (enableVPITimingWrites)
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (auto found = released.find(storage.getId()); found != released.end())
        describeRelease(storage, found->second);
}

// The part of an unpacked variable that this read can inspect. A dynamic
// index needs every element of its last constant prefix (16.5.1).
static SmallVector<int64_t> selectSample(Operation *reference, Type &type) {
  SmallVector<int64_t> indices;
  while (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    Operation *parent = reference->getParentOp();
    if (!isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                         semantic::SVElementSelectExpressionOp>(parent) ||
        getChildren(parent).front() != reference)
      break;
    auto view = getStaticStorageView(parent);
    if (failed(view) || view->indices.size() != indices.size() + 1)
      break;
    indices.push_back(view->indices.back());
    type = view->viewType;
    reference = parent;
  }
  return indices;
}

static bool isConstantTrueExpression(Operation *expression) {
  if (!expression)
    return false;
  auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!semanticType)
    return false;
  if (std::optional<uint64_t> width =
          getSemanticPackedWidth(semanticType.getValue())) {
    if (*width == 0 || *width > std::numeric_limits<unsigned>::max())
      return false;
    std::optional<StringRef> spelling = getConstantSpelling(expression);
    if (!spelling)
      return false;
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, static_cast<unsigned>(*width),
                       getSemanticLocation(expression));
    return succeeded(parsed) && !(parsed->value & ~parsed->unknown).isZero();
  }
  if (isa<semantic::RealType, semantic::ShortRealType, semantic::RealtimeType>(
          semanticType.getValue())) {
    std::optional<StringRef> spelling = getConstantSpelling(expression);
    if (!spelling)
      return false;
    double value = 0.0;
    return !spelling->getAsDouble(value) && value != 0.0;
  }
  return false;
}

void DesignPreparation::markRepeatableCalls() {
  SmallVector<semantic::SVCallExpressionOp> histories;
  SmallVector<semantic::SVCallExpressionOp> outputs;
  semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
    if (call.getHasOutputArguments())
      outputs.push_back(call);
    StringRef name = call.getCalleeName();
    if (call.getIsSystemCall() && name != "$sampled" &&
        (isSampledValueFunction(name) || isGlobalSampledFunction(name)))
      histories.push_back(call);
  });
  if (histories.empty())
    return;

  // A gate and a variable read inside a sampled call both need their live
  // history if anything can write the storage after initialization (16.9.3).
  // Use the storage id so a write through a port or a view counts too.
  llvm::DenseSet<uint64_t> written;
  auto record = [&](StringRef path) {
    auto found = descriptors.find(path);
    if (found == descriptors.end())
      return false;
    if (found->second.kind == DescriptorInfo::Kind::Storage)
      written.insert(found->second.id);
    return true;
  };
  for (const auto &[source, paths] : preparedCaptures.writtenDescriptors) {
    StringRef initializer;
    if (isa<semantic::SVVariableSymbolOp, semantic::SVClassPropertySymbolOp>(
            source))
      initializer = getHierarchyName(source);
    for (const auto &path : paths)
      if (path.getKey() != initializer)
        record(path.getKey());
  }
  for (auto connection : portAliases.connections)
    if (connection.getDirection() == semantic::SVArgumentDirection::In)
      if (auto path = connection.getInternalPath())
        record(*path);

  // Output and inout arguments have a copy-out assignment. A writable ref
  // has none (13.5.2). Count it at each call site, including calls from
  // tasks, methods and other functions that forward a reference.
  bool unknown = !preparedCaptures.mayRunForeignCode.empty();
  auto recordActual = [&](Operation *actual) {
    std::optional<BindingReference> binding;
    while (!(binding = getBindingReference(actual))) {
      if (!isa<semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp,
               semantic::SVMemberAccessExpressionOp>(actual))
        return false;
      SmallVector<Operation *> children = getChildren(actual);
      if (children.empty())
        return false;
      actual = children.front();
      auto type = actual->getAttrOfType<TypeAttr>("semantic_type");
      if (!type ||
          isa<semantic::VirtualInterfaceType, semantic::ClassHandleType>(
              type.getValue()))
        return false;
    }
    if (record(binding->path))
      return true;
    Operation *decl = binding->symbol
                          ? semanticSymbols.lookup(
                                binding->symbol.getLeafReference().getValue())
                          : nullptr;
    // The storage of a forwarded ref is accounted for at its callers.
    return decl && (isa<semantic::SVFormalArgumentSymbolOp>(decl) ||
                    isAutomaticLocalSymbol(decl));
  };
  for (auto call : outputs) {
    if (call.getIsSystemCall() || call.getIsBuiltinMethod()) {
      // System tasks can also take writable arrays without a copy-out.
      call.walk([&](Operation *op) {
        if (auto binding = getBindingReference(op))
          record(binding->path);
      });
      continue;
    }
    Operation *callee =
        preparedUnits.resolveDirectCallee(call, semanticSymbols);
    if (!callee) {
      auto candidates = preparedUnits.resolveVirtualInterfaceCallees(call);
      if (!candidates.empty())
        callee = candidates.front()->source;
    }
    if (!callee) {
      unknown = true;
      break;
    }
    SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
    for (Operation *op : getChildren(callee))
      if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(op))
        formals.push_back(formal);
    auto actuals = getChildren(call);
    if (actuals.size() < formals.size()) {
      unknown = true;
      break;
    }
    // A receiver precedes the actual arguments.
    for (auto [formal, actual] :
         llvm::zip_equal(formals, ArrayRef(actuals).take_back(formals.size())))
      if (formal.getDirection() == semantic::SVArgumentDirection::Ref &&
          !formal.getIsConst().value_or(false) && !recordActual(actual))
        unknown = true;
  }

  // A virtual interface may select any instance, including one whose port
  // aliases storage declared outside the interface (25.9).
  auto hasWrites = [](const auto &byUnit) {
    return llvm::any_of(
        byUnit, [](const auto &entry) { return !entry.second.empty(); });
  };
  if (hasWrites(preparedCaptures.virtualInterfacePartWrittenMembers) ||
      hasWrites(preparedCaptures.virtualInterfaceWholeWrittenMembers))
    semanticRoot.walk([&](semantic::SVVariableSymbolOp variable) {
      if (getInterfaceMemberOwner(variable))
        record(getHierarchyName(variable));
    });
  // A ref port can have a view even when it denotes the whole variable.
  auto isWholeStorage = [](const DescriptorInfo &desc) {
    return desc.kind == DescriptorInfo::Kind::Storage &&
           (!desc.rootType || desc.rootType == desc.type) && !desc.viewOffset &&
           !desc.packedViewOffset && desc.viewIndices.empty();
  };
  auto mayWrite = [&](uint64_t id) {
    return unknown || enableVPITimingWrites || written.contains(id);
  };

  analysis::SourcePurityAnalysis purity(
      [&](SymbolRefAttr ref) -> Operation * {
        return ref ? semanticSymbols.lookup(ref.getLeafReference().getValue())
                   : nullptr;
      },
      caseCannotReport);
  MLIRContext *context = builder.getContext();

  for (auto history : histories) {
    StringRef name = history.getCalleeName();
    SmallVector<Operation *> arguments = getChildren(history);
    if (arguments.empty())
      continue;

    // Only histories bind the external reads of a called function.
    // In $sampled and bare assertions only its arguments are sampled
    // (16.5.1).
    arguments.front()->walk([&](semantic::SVCallExpressionOp call) {
      if (invalid || call.getIsSystemCall() || call.getIsBuiltinMethod())
        return;
      // A nested history handles its own operand. Its clock and gate,
      // like const casts, are evaluated at their current values.
      for (Operation *parent = call->getParentOp(); parent != history;
           parent = parent->getParentOp()) {
        if (isConstCast(parent) || isConstantSizeQueryCall(parent))
          return;
        auto outer = dyn_cast<semantic::SVCallExpressionOp>(parent);
        if (outer && outer.getIsSystemCall() &&
            outer.getCalleeName() != "$sampled" &&
            (isSampledValueFunction(outer.getCalleeName()) ||
             isGlobalSampledFunction(outer.getCalleeName())))
          return;
      }
      const auto *summary = purity.getCallee(call);
      SmallVector<analysis::SourcePurityAnalysis::Read> reads;
      if (summary) {
        llvm::append_range(reads, summary->externalReads);
      } else {
        // A call that cannot be repeated can still run once per tick.
        // Collect the reads of its callees too (16.9.3).
        llvm::SmallSetVector<Operation *, 8> functions;
        if (auto *fn = preparedUnits.resolveDirectCallee(call, semanticSymbols))
          functions.insert(fn);
        for (size_t i = 0; i < functions.size(); ++i) {
          Operation *fn = functions[i];
          fn->walk([&](Operation *op) {
            if (auto nested = dyn_cast<semantic::SVCallExpressionOp>(op)) {
              if (!nested.getIsSystemCall() && !nested.getIsBuiltinMethod())
                if (auto *callee = preparedUnits.resolveDirectCallee(
                        nested, semanticSymbols))
                  functions.insert(callee);
              return;
            }
            auto symbol = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
            if (!symbol)
              return;
            auto *decl = semanticSymbols.lookup(symbol.getLeafReference());
            if (!isa_and_nonnull<semantic::SVVariableSymbolOp,
                                 semantic::SVNetSymbolOp,
                                 semantic::SVClassPropertySymbolOp>(decl) ||
                fn->isProperAncestor(decl))
              return;
            auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(decl);
            if ((property && property.getLifetime() !=
                                 semantic::SVVariableLifetime::Static) ||
                preparedCaptures.reads(fn, getHierarchyName(decl)))
              reads.push_back({op, decl});
          });
        }
      }
      bool repeatable = summary != nullptr;
      SmallVector<Attribute, 4> writableEntries;
      // A read of an array also supplies all reads below it. Charge the
      // budget only after merging both orders of overlapping reads.
      struct Projection {
        Operation *decl;
        Type type;
        SmallVector<int64_t> indices;
      };
      llvm::MapVector<std::pair<uint64_t, unsigned>, SmallVector<Projection, 2>>
          projections;
      for (auto [reference, decl] : reads) {
        StringRef path = getHierarchyName(decl);
        auto unsupported = [&] {
          // Report the read once, before the tick evaluator and the
          // default-value expression each get a copy of this call.
          emitError(getSemanticLocation(reference))
              << "cannot sample '" << path << "'";
          invalid = true;
        };
        auto found = descriptors.find(path);
        if (found == descriptors.end())
          return unsupported();
        const DescriptorInfo &desc = found->second;
        bool isNet = desc.kind == DescriptorInfo::Kind::Net;
        if (!isNet && !isWholeStorage(desc))
          return unsupported();
        // An unwritten variable still has its declaration value at every
        // tick. An unwritten net may have a different time-zero default.
        if (!isNet && !mayWrite(desc.id))
          continue;
        Type type = desc.type;
        auto indices = selectSample(reference, type);
        if (!sim::getSampledValueWidth(type))
          return unsupported();
        auto &parts = projections[{desc.id, isNet}];
        ArrayRef<int64_t> pathIndices(indices);
        if (llvm::any_of(parts, [&](const Projection &part) {
              return pathIndices.take_front(part.indices.size()) ==
                     ArrayRef<int64_t>(part.indices);
            }))
          continue;
        llvm::erase_if(parts, [&](const Projection &part) {
          return ArrayRef<int64_t>(part.indices).take_front(indices.size()) ==
                 pathIndices;
        });
        parts.push_back({decl, type, std::move(indices)});
      }
      for (auto &[key, parts] : projections) {
        unsigned remaining = 64;
        for (auto &[decl, type, indices] : parts) {
          bool managed = false;
          if (!sim::countClockedSampleLeaves(type, remaining, &managed))
            repeatable = false;
          StringRef path = getHierarchyName(decl);
          const auto &desc = descriptors.find(path)->second;
          bool isNet = key.second;
          SmallVector<NamedAttribute, 7> fields;
          fields.push_back(
              builder.getNamedAttr("name", builder.getStringAttr(path)));
          if (!indices.empty()) {
            fields.push_back(
                builder.getNamedAttr("root_type", TypeAttr::get(desc.type)));
            fields.push_back(builder.getNamedAttr(
                "indices", builder.getDenseI64ArrayAttr(indices)));
          }
          fields.push_back(
              builder.getNamedAttr("id", builder.getI64IntegerAttr(desc.id)));
          fields.push_back(
              builder.getNamedAttr("is_net", builder.getBoolAttr(isNet)));
          fields.push_back(builder.getNamedAttr("type", TypeAttr::get(type)));
          if (!isNet) {
            if (auto snap = sampleDefaultSnapshots.find(decl);
                snap != sampleDefaultSnapshots.end()) {
              fields.push_back(builder.getNamedAttr(
                  "default_snapshot", builder.getI64IntegerAttr(snap->second)));
            } else {
              SmallVector<Operation *> init = getChildren(decl);
              if (init.size() == 1) {
                if (auto spelling = getConstantSpelling(init.front()))
                  fields.push_back(builder.getNamedAttr(
                      "default_constant", builder.getStringAttr(*spelling)));
                else
                  fields.push_back(builder.getNamedAttr("default_dynamic",
                                                        builder.getUnitAttr()));
              }
            }
          }
          writableEntries.push_back(DictionaryAttr::get(context, fields));
        }
      }
      if (repeatable)
        sim::mark<sim::metadata::RepeatableCall>(call);
      if (!writableEntries.empty())
        sim::set<sim::metadata::SampledExternalReads>(
            call, builder.getArrayAttr(writableEntries));
    });

    // Mark $past gates that are provably always true (or unwritten in SV).
    if (name == "$past" && history.getArgumentCount() >= 3 &&
        arguments.size() >= 3 &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[2])) {
      Operation *gate = arguments[2];
      // Preserve the identity of a whole variable through ref ports
      // before lowering the two gates in their respective scopes.
      gate->walk([&](Operation *op) {
        if (auto path = getVariablePath(op)) {
          auto found = descriptors.find(*path);
          if (found != descriptors.end() && isWholeStorage(found->second))
            sim::set<sim::metadata::DescriptorId>(
                op, builder.getI64IntegerAttr(found->second.id));
        }
      });
      // An iff condition is evaluated at the edge. Equal calls can share
      // that evaluation only when they have no effects of their own.
      if (gate->walk([](semantic::SVCallExpressionOp) {
                return WalkResult::interrupt();
              })
              .wasInterrupted() &&
          purity.isPureExpression(
              gate, [](Operation *, Operation *, bool) { return true; }))
        gate->walk([](semantic::SVCallExpressionOp nested) {
          sim::mark<sim::metadata::RepeatableCall>(nested);
        });
      if (isConstantTrueExpression(gate)) {
        sim::mark<sim::metadata::AlwaysTrueGate>(gate);
      } else if (SymbolRefAttr ref = getReferencedVariable(gate)) {
        if (!sim::has<sim::metadata::ClassField>(gate) &&
            !gate->hasAttr(clockingAccessDirectionAttrName) &&
            !gate->hasAttr("talos.current_sampled_value")) {
          Operation *decl =
              semanticSymbols.lookup(ref.getLeafReference().getValue());
          auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(decl);
          auto property =
              dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(decl);
          bool isStaticVar =
              (variable && variable.getLifetime() ==
                               semantic::SVVariableLifetime::Static) ||
              (property && property.getLifetime() ==
                               semantic::SVVariableLifetime::Static);
          if (isStaticVar) {
            auto found = descriptors.find(getHierarchyName(decl));
            SmallVector<Operation *> init = getChildren(decl);
            if (found != descriptors.end() && isWholeStorage(found->second) &&
                !written.contains(found->second.id) && init.size() == 1 &&
                isConstantTrueExpression(init.front())) {
              if (!mayWrite(found->second.id))
                sim::mark<sim::metadata::AlwaysTrueGate>(gate);
              else
                sim::mark<sim::metadata::UnwrittenTrueGate>(gate);
            }
          }
        }
      }
    }
  }
}

} // namespace talos::simlowering
