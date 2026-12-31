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
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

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
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(op))
    return connection.getInternalPath();
  return getStaticNamedPath(op);
}

/// Bits of a variable, counted in its storage.
struct StoragePart {
  uint64_t id, offset, width;
  /// Whether these are the exact bits, or the smallest known part with them.
  bool exact;

  uint64_t end() const {
    return width > UINT64_MAX - offset ? UINT64_MAX : offset + width;
  }
  bool overlaps(const StoragePart &other) const {
    return id == other.id && offset < other.end() && other.offset < end();
  }
};

/// The part of a variable that `name` and the selects around it below `end`
/// denote. Two names of the same storage, also through ref ports (23.3.3.2),
/// give parts of the same variable.
static std::optional<StoragePart>
getStoragePart(Operation *name, Operation *end,
               const llvm::StringMap<DescriptorInfo> &descriptors) {
  std::optional<StringRef> path = getVariablePath(name);
  auto found = path ? descriptors.find(*path) : descriptors.end();
  if (found == descriptors.end() ||
      found->second.kind != DescriptorInfo::Kind::Storage)
    return std::nullopt;
  const DescriptorInfo &variable = found->second;
  auto width = sim::getElementStorageSpan(variable.type);
  StoragePart part{variable.id, variable.viewOffset, width.value_or(UINT64_MAX),
                   width.has_value()};
  for (Operation *selected = name; selected != end;) {
    Operation *select = selected->getParentOp();
    if (!isa<semantic::SVMemberAccessExpressionOp,
             semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(select))
      break;
    // An index is read, not driven.
    if (getChildren(select).front() != selected)
      return std::nullopt;
    auto window = getStaticSelectWindow(select);
    part.exact &= window.has_value();
    if (!part.exact)
      break;
    part.offset += window->first;
    part.width = window->second;
    selected = select;
  }
  return part;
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
  auto declareCounter = [&](Operation *name, StringRef suffix,
                            StringRef label) -> int64_t {
    return declareInternalStorage((*getVariablePath(name) + suffix).str(),
                                  label, builder.getI64Type(), name);
  };
  auto setEpoch = [&](Operation *op, int64_t epoch) {
    sim::set<sim::metadata::ReleaseEpochStorage>(
        op, builder.getI64IntegerAttr(epoch));
  };

  // A name in an assignment target, a deassign or a release.
  struct Target {
    Operation *name;
    StoragePart part;
  };
  // Assignments that a release has evaluated again.
  struct Driver {
    StoragePart part;
    int64_t epoch;
    bool immediate;
    int64_t owner = -1;
  };
  llvm::MapVector<uint64_t, SmallVector<Target, 1>> releases;
  llvm::DenseMap<uint64_t, SmallVector<Driver, 1>> drivers;
  auto collectTargets = [&](Operation *target, SmallVector<Target> &targets) {
    target->walk([&](Operation *name) {
      auto part = getStoragePart(name, target, descriptors);
      // A VPI release can reach any variable.
      if (part && (enableVPITimingWrites || releases.contains(part->id)))
        targets.push_back({name, *part});
    });
  };
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      release.walk([&](Operation *name) {
        if (auto part = getStoragePart(name, release, descriptors))
          releases[part->id].push_back({name, *part});
      });
  });
  if (releases.empty() && !enableVPITimingWrites)
    return;

  auto addDriver = [&](Operation *driver, ArrayRef<Target> targets,
                       bool delayed) {
    if (targets.empty())
      return;
    int64_t epoch = declareCounter(targets.front().name, ".$release_epoch",
                                   "__talos_release_epoch");
    setEpoch(driver, epoch);
    for (const Target &target : targets)
      drivers[target.part.id].push_back(
          {target.part, epoch, !delayed && target.part.exact});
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
      if (assignment->getParentOp() != driver || sides.size() != 2 ||
          !needsEvaluation(sides[1]))
        return;
      SmallVector<Target> targets;
      collectTargets(sides[0], targets);
      addDriver(assignment, targets, delayed);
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
    SmallVector<Target> targets;
    if (!target.empty() && !target.front().empty()) {
      for (Operation &expression : target.front())
        collectTargets(&expression, targets);
    } else if (input) {
      auto part = getStoragePart(connection, connection, descriptors);
      if (part && (enableVPITimingWrites || releases.contains(part->id)))
        targets.push_back({connection, *part});
    }
    addDriver(connection, targets, /*delayed=*/false);
  }

  // Of the procedural assigns of a variable, only the active one may run again
  // (10.6.1). Partition each variable at target boundaries. An assign
  // replaces the owners of just the intervals it covers. A deassign
  // clears the same intervals when it executes.
  struct Assigned {
    Target target;
    std::optional<int64_t> epoch;
  };
  llvm::MapVector<uint64_t, SmallVector<Assigned, 1>> assigned;
  semanticRoot.walk([&](Operation *op) {
    SmallVector<Target> targets;
    std::optional<int64_t> epoch;
    if (auto assign = dyn_cast<semantic::SVProceduralAssignStatementOp>(op)) {
      SmallVector<Operation *> children = getChildren(assign);
      if (assign.getIsForce() || children.size() != 1 ||
          !isa<semantic::SVAssignmentExpressionOp>(children.front()))
        return;
      SmallVector<Operation *> sides = getChildren(children.front());
      if (sides.size() != 2)
        return;
      collectTargets(sides[0], targets);
      if (!targets.empty() && needsEvaluation(sides[1])) {
        epoch = declareCounter(targets.front().name, ".$release_epoch",
                               "__talos_release_epoch");
        setEpoch(assign, *epoch);
      }
    } else if (auto deassign =
                   dyn_cast<semantic::SVProceduralDeassignStatementOp>(op);
               deassign && !deassign.getIsRelease()) {
      collectTargets(deassign, targets);
    }
    for (const Target &target : targets)
      assigned[target.part.id].push_back({target, epoch});
  });
  for (auto &[id, names] : assigned) {
    SmallVector<uint64_t> bounds;
    for (const Assigned &assign : names)
      bounds.append({assign.target.part.offset, assign.target.part.end()});
    llvm::sort(bounds);
    bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());

    SmallVector<int64_t> owners(bounds.size(), -1);
    auto forParts = [&](const Assigned &assign, auto visit) {
      const auto &target = assign.target.part;
      auto start = llvm::lower_bound(bounds, target.offset);
      for (size_t i = start - bounds.begin(); bounds[i] < target.end(); ++i)
        visit(owners[i], StoragePart{target.id, bounds[i],
                                     bounds[i + 1] - bounds[i], target.exact});
    };
    // Plain copies need no reevaluation, but can displace an owner.
    for (const Assigned &assign : names)
      if (assign.epoch)
        forParts(assign, [&](int64_t &owner, StoragePart part) {
          if (owner < 0)
            owner = declareCounter(assign.target.name, ".$release_owner",
                                   "__talos_release_owner");
          drivers[part.id].push_back(
              {part, *assign.epoch, /*immediate=*/true, owner});
        });
    for (const Assigned &assign : names) {
      SmallVector<int64_t> parts;
      forParts(assign, [&](int64_t owner, StoragePart part) {
        if (owner >= 0)
          parts.append(
              {static_cast<int64_t>(part.offset - assign.target.part.offset),
               static_cast<int64_t>(part.width), assign.epoch.value_or(0),
               owner, /*immediate=*/true});
      });
      if (parts.size() == 5)
        sim::set<sim::metadata::ReleaseOwnerStorage>(
            assign.target.name, builder.getI64IntegerAttr(parts[3]));
      else if (!parts.empty())
        sim::set<sim::metadata::ReleasedParts>(
            assign.target.name, builder.getDenseI64ArrayAttr(parts));
    }
  }

  auto describeRelease = [&](Operation *op, const StoragePart &released) {
    SmallVector<int64_t> parts;
    for (const Driver &driver : drivers.lookup(released.id)) {
      if (!released.overlaps(driver.part))
        continue;
      uint64_t low = std::max(released.offset, driver.part.offset);
      uint64_t high = std::min(released.end(), driver.part.end());
      parts.append({static_cast<int64_t>(low - released.offset),
                    high == UINT64_MAX ? 0 : static_cast<int64_t>(high - low),
                    driver.epoch, driver.owner, driver.immediate});
    }
    if (!parts.empty())
      sim::set<sim::metadata::ReleasedParts>(
          op, builder.getDenseI64ArrayAttr(parts));
  };
  for (auto &[id, targets] : releases)
    for (const Target &target : targets)
      describeRelease(target.name, target.part);
  if (enableVPITimingWrites)
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      describeRelease(storage, {storage.getId(), 0, UINT64_MAX, true});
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

bool DesignPreparation::hasDeclaredValue(Operation *symbol) {
  auto variable = dyn_cast<semantic::SVVariableSymbolOp>(symbol);
  auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(symbol);
  if ((!variable ||
       variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
      (!property ||
       property.getLifetime() != semantic::SVVariableLifetime::Static))
    return false;
  // The declaration of a ref port is the one of its actual.
  return !getChildren(symbol).empty() ||
         portAliases.refViews.count(getHierarchyName(symbol));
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
    return decl &&
           (isa<semantic::SVFormalArgumentSymbolOp>(decl) ||
            getMergedFormalVariable(decl) || isAutomaticLocalSymbol(decl));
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
  if (preparedCaptures.writesInterfaceMember)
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
      readsRetainedStorage, caseCannotReport);
  sim::forEachDesignOp(module, [&](sim::SimStorageDeclOp storage) {
    if (!mayWrite(storage.getId()))
      sim::mark<sim::metadata::NeverWritten>(storage);
  });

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
      sim::mark<sim::metadata::HistoryCall>(call);
      // A call that only depends on what it reads can also be evaluated on the
      // values of an earlier tick, if all of them can be kept.
      auto refuse = [&](StringRef name) {
        sim::set<sim::metadata::SampledExternalReads>(
            call,
            builder.getArrayAttr(builder.getDictionaryAttr(
                builder.getNamedAttr("name", builder.getStringAttr(name)))));
      };
      Operation *objectRead = nullptr;
      const auto *summary = purity.getCallee(call, &objectRead);
      if (!summary) {
        if (objectRead)
          refuse(getHierarchyName(objectRead));
        return;
      }
      struct Part {
        Type type;
        SmallVector<int64_t> indices;
        bool declared;
      };
      struct Root {
        StringRef name;
        Type type;
        SmallVector<Part, 2> parts;
      };
      llvm::MapVector<std::pair<uint64_t, unsigned>, Root> roots;
      for (auto [reference, decl] : summary->externalReads) {
        StringRef path = getHierarchyName(decl);
        auto found = descriptors.find(path);
        if (found == descriptors.end() ||
            (found->second.kind != DescriptorInfo::Kind::Storage &&
             found->second.kind != DescriptorInfo::Kind::Net))
          return refuse(path);
        const DescriptorInfo &desc = found->second;
        bool isNet = desc.kind == DescriptorInfo::Kind::Net;
        if (!isNet && !mayWrite(desc.id))
          continue;
        Part part{desc.type, SmallVector<int64_t>(desc.viewIndices),
                  !isNet && hasDeclaredValue(decl)};
        if (desc.packedViewOffset || (isNet && desc.viewOffset)) {
          // Keep the whole vector that a ref port or a net names a part of.
          part.type = desc.rootType;
          for (int64_t index : part.indices)
            part.type = sim::getAggregateElementType(part.type, index);
        } else {
          llvm::append_range(part.indices, selectSample(reference, part.type));
        }
        if (!sim::getSampledValueWidth(part.type))
          return refuse(path);
        Root &root = roots[{desc.id, isNet}];
        root.name = path;
        root.type = desc.rootType ? desc.rootType : desc.type;
        // A read of an array also supplies all reads below it. Charge the
        // budget only after merging both orders of overlapping reads.
        auto covers = [](const Part &outer, const Part &inner) {
          return ArrayRef<int64_t>(inner.indices)
                     .take_front(outer.indices.size()) ==
                 ArrayRef<int64_t>(outer.indices);
        };
        if (llvm::any_of(root.parts, [&](const Part &known) {
              return covers(known, part);
            }))
          continue;
        llvm::erase_if(root.parts,
                       [&](const Part &known) { return covers(part, known); });
        root.parts.push_back(std::move(part));
      }
      SmallVector<Attribute, 4> entries;
      for (auto &[key, root] : roots) {
        unsigned remaining = 64;
        for (Part &part : root.parts) {
          bool managed = false;
          if (!sim::countClockedSampleLeaves(part.type, remaining, &managed))
            return refuse(root.name);
          SmallVector<NamedAttribute, 7> fields{
              builder.getNamedAttr("name", builder.getStringAttr(root.name)),
              builder.getNamedAttr("id", builder.getI64IntegerAttr(key.first)),
              builder.getNamedAttr("is_net", builder.getBoolAttr(key.second)),
              builder.getNamedAttr("type", TypeAttr::get(part.type))};
          if (!part.indices.empty()) {
            fields.push_back(
                builder.getNamedAttr("root_type", TypeAttr::get(root.type)));
            fields.push_back(builder.getNamedAttr(
                "indices", builder.getDenseI64ArrayAttr(part.indices)));
          }
          if (part.declared)
            fields.push_back(
                builder.getNamedAttr("declared", builder.getUnitAttr()));
          entries.push_back(builder.getDictionaryAttr(fields));
        }
      }
      sim::mark<sim::metadata::RepeatableCall>(call);
      if (!entries.empty())
        sim::set<sim::metadata::SampledExternalReads>(
            call, builder.getArrayAttr(entries));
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
