//===- PrepareReleases.cpp - What the release of a variable evaluates -----===//
//
// The release of a variable reestablishes the assignment that drives it and
// evaluates that assignment again (IEEE 1800-2023 10.6.2). A second evaluation
// shows only if it may give another value than the last one. For each
// assignment of which that is so, this declares the storage through which a
// release makes its process run.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareTopology.h"
#include "RepeatedValue.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSwitch.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

static std::optional<StringRef> getVariablePath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

} // namespace

void DesignPreparation::prepareReleases() {
  Type i64 = builder.getI64Type();
  auto declareStorage = [&](std::string path, StringRef label,
                            Operation *source) -> uint64_t {
    while (descriptors.count(path))
      path += '$';
    DescriptorInfo storage{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(source), i64,
                           sim::NetResolutionKind::Wire};
    storage.rootType = i64;
    descriptors[path] = storage;
    auto declaration = sim::SimStorageDeclOp::create(
        builder, getSemanticLocation(source), storage.id, storage.scopeId, i64,
        sim::Lifetime::Design, builder.getStringAttr(path),
        builder.getStringAttr(label), schedule::ComputeObservabilityKindAttr{},
        sim::VPITypeSemanticsAttr{});
    sim::mark<sim::metadata::InternalState>(declaration);
    return storage.id;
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
  RepeatedValue continuous(semanticSymbols, descriptors,
                           /*waitsForCallees=*/false);
  RepeatedValue procedural(semanticSymbols, descriptors,
                           /*waitsForCallees=*/true);
  auto mayDiffer = [](Operation *expression, RepeatedValue &repeated) {
    const bool calls = expression
                           ->walk([](semantic::SVCallExpressionOp) {
                             return WalkResult::interrupt();
                           })
                           .wasInterrupted();
    return calls && !repeated.holds(expression);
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
          mayDiffer(sides[1], continuous))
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
          return mayDiffer(&expression, continuous);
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
    const bool evaluatedAgain = mayDiffer(sides[1], procedural);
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

void DesignPreparation::markRepeatableCalls() {
  RepeatedValue repeated(semanticSymbols, descriptors,
                         /*waitsForCallees=*/false);
  semanticRoot.walk([&](semantic::SVCallExpressionOp history) {
    StringRef name = history.getCalleeName();
    SmallVector<Operation *> arguments = getChildren(history);
    if (!history.getIsSystemCall() || arguments.empty() ||
        (!isSampledValueFunction(name) && !isGlobalSampledFunction(name)))
      return;
    arguments.front()->walk([&](semantic::SVCallExpressionOp call) {
      if (!call.getIsSystemCall() && !call.getIsBuiltinMethod() &&
          repeated.holdsForArguments(call))
        sim::mark<sim::metadata::RepeatableCall>(call);
    });
  });
}

} // namespace talos::simlowering
