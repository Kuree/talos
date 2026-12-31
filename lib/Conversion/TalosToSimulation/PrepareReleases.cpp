//===- PrepareReleases.cpp - What the release of a variable evaluates -----===//
//
// The release of a variable reestablishes the assignment that drives it and
// evaluates that assignment again (IEEE 1800-2023 10.6.2). A second evaluation
// shows only if it may give another value than the last one. For each
// assignment of which that is so, this declares the storage through which a
// release makes its process run.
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
    // Holds the epoch of the procedural assign that is active, or 0.
    std::optional<uint64_t> owner;
    // The offset and width of each part that is evaluated without a delay.
    SmallVector<int64_t> reevaluatedBits;
  };
  llvm::StringMap<ReleasedVariable> released;
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      release.walk([&](Operation *value) {
        std::optional<StringRef> path = getVariablePath(value);
        if (!path)
          return;
        auto variable = descriptors.find(*path);
        if (variable != descriptors.end() &&
            variable->second.kind == DescriptorInfo::Kind::Storage)
          released[*path].releases.push_back(value);
      });
  });
  if (released.empty() && !enableVPITimingWrites)
    return;
  auto findReleased = [&](StringRef path) -> ReleasedVariable * {
    // vpi_put_value may release any variable (IEEE 1800-2023 38.34).
    if (enableVPITimingWrites)
      if (auto storage = descriptors.find(path);
          storage != descriptors.end() &&
          storage->second.kind == DescriptorInfo::Kind::Storage)
        released.try_emplace(path);
    auto found = released.find(path);
    return found == released.end() ? nullptr : &found->second;
  };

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

  // A process that evaluates a continuous assignment or a port connection
  // waits only for the operands of its expression, that of a procedural assign
  // also for what the called functions read.
  analysis::SourcePurityAnalysis purity(
      [&](SymbolRefAttr ref) -> Operation * {
        return ref ? semanticSymbols.lookup(ref.getLeafReference().getValue())
                   : nullptr;
      },
      caseCannotReport);
  auto allowExternalRead = [&](bool waitsForCallees) {
    return [&, waitsForCallees](Operation *reference, Operation *declaration,
                                bool inCallee) {
      return (!inCallee || waitsForCallees) &&
             canWaitForRead(reference, declaration, descriptors);
    };
  };
  auto mayDiffer = [&](Operation *expression, bool waitsForCallees) {
    return !purity.isPureExpression(expression,
                                    allowExternalRead(waitsForCallees));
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
          mayDiffer(sides[1], /*waitsForCallees=*/false))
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
          return mayDiffer(&expression, /*waitsForCallees=*/false);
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
  struct AssignedVariable {
    // Each place where a procedural assign or a deassign names the variable.
    SmallVector<Operation *> names;
    bool evaluatedAgain = false;
  };
  llvm::MapVector<StringRef, AssignedVariable> assigned;
  semanticRoot.walk([&](semantic::SVProceduralAssignStatementOp assign) {
    SmallVector<Operation *> children = getChildren(assign);
    if (assign.getIsForce() || children.size() != 1 ||
        !isa<semantic::SVAssignmentExpressionOp>(children.front()))
      return;
    SmallVector<Operation *> sides = getChildren(children.front());
    if (sides.size() != 2)
      return;
    const bool evaluatedAgain = mayDiffer(sides[1], /*waitsForCallees=*/true);
    std::optional<uint64_t> epoch;
    sides[0]->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      ReleasedVariable *variable = path ? findReleased(*path) : nullptr;
      if (!variable)
        return;
      AssignedVariable &names = assigned[*path];
      names.names.push_back(value);
      if (!evaluatedAgain)
        return;
      names.evaluatedAgain = true;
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
          if (auto found = assigned.find(*path); found != assigned.end())
            found->second.names.push_back(value);
      });
  });
  for (auto &[path, variable] : assigned) {
    if (!variable.evaluatedAgain)
      continue;
    uint64_t owner =
        declareStorage((path + ".$release_owner").str(),
                       "__talos_release_owner", variable.names.front());
    released.find(path)->second.owner = owner;
    for (Operation *name : variable.names)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          name, builder.getI64IntegerAttr(owner));
  }

  llvm::DenseMap<uint64_t, const ReleasedVariable *> storages;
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
  for (auto &[path, variable] : released) {
    if (variable.epochs.empty())
      continue;
    for (Operation *release : variable.releases)
      describeRelease(release, variable);
    if (enableVPITimingWrites)
      storages[descriptors.find(path)->second.id] = &variable;
  }
  if (!storages.empty())
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (const ReleasedVariable *variable = storages.lookup(storage.getId()))
        describeRelease(storage, *variable);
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

    // Mark pure-read user calls in the sampled operand.
    arguments.front()->walk([&](semantic::SVCallExpressionOp call) {
      if (call.getIsSystemCall() || call.getIsBuiltinMethod())
        return;
      auto *summary = purity.getCallee(call);
      if (!summary)
        return;
      SmallVector<Attribute, 4> writableEntries;
      llvm::DenseMap<uint64_t, unsigned> budgets;
      for (auto [reference, decl] : summary->externalReads) {
        if (!decl || decl->getParentOfType<semantic::SVSubroutineSymbolOp>())
          return;
        auto variable = dyn_cast<semantic::SVVariableSymbolOp>(decl);
        auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(decl);
        auto net = dyn_cast<semantic::SVNetSymbolOp>(decl);
        if (!net &&
            (!variable ||
             variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static))
          return;
        StringRef path = getHierarchyName(decl);
        auto found = descriptors.find(path);
        if (found == descriptors.end())
          return;
        const DescriptorInfo &desc = found->second;
        bool isNet = desc.kind == DescriptorInfo::Kind::Net;
        if (!isNet && !isContextResolvableStorage(desc))
          return;
        if (!isNet && !mayWrite(desc.id))
          continue;
        Type type = desc.type;
        auto indices = selectSample(reference, type);
        if (isNet && !sim::getPackedWidth(type) && !isa<FloatType>(type))
          return;
        SmallVector<NamedAttribute, 6> fields;
        if (!indices.empty()) {
          fields.push_back(
              builder.getNamedAttr("root_type", TypeAttr::get(desc.type)));
          fields.push_back(builder.getNamedAttr(
              "indices", builder.getDenseI64ArrayAttr(indices)));
        }
        fields.push_back(builder.getNamedAttr(
            "id", builder.getI64IntegerAttr(desc.id)));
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
                fields.push_back(builder.getNamedAttr(
                    "default_dynamic", builder.getUnitAttr()));
            }
          }
        }
        auto entry = DictionaryAttr::get(context, fields);
        if (llvm::is_contained(writableEntries, entry))
          continue;
        auto &remaining = budgets.try_emplace(desc.id, 64).first->second;
        if (!sim::isManagedHistoryType(type) &&
            !sim::countClockedSampleLeaves(type, remaining))
          return;
        writableEntries.push_back(entry);
      }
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
            if (found != descriptors.end() &&
                isContextResolvableStorage(found->second) &&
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
