//===- MarkStateOnlyWaits.cpp - Runs that change only variables ----------===//
//
// Two combinational blocks can wake each other forever with values that they
// take back before they end. The runtime then leaves out a run that would do
// nothing new (runtime/lib/SlotConvergence.h). It has to know that a run
// changes nothing that it cannot compare, and does the same each time that it
// begins with the same state. This pass marks the waits from which that holds.
//
// What a run reads does not matter. Whatever it reads apart from variables and
// nets, such as an object or a container, only runs without a mark change.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Analysis/Liveness.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMARKSTATEONLYWAITSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// Whether the runtime can compare two values of `type` by their bits. A handle
/// can name another object of the same address later.
bool holdsBits(Type type) {
  return isa<FloatType>(type) || analysis::isPlainValueType(type);
}

/// The results of operations and the arguments of the function that `value` can
/// be, or that it selects from if `selects`. Nothing if that is unknown.
SetVector<Value> getSources(Value value, bool selects) {
  SetVector<Value> values, sources;
  values.insert(value);
  for (size_t index = 0; index != values.size(); ++index) {
    Value current = values[index];
    if (Operation *definition = current.getDefiningOp()) {
      if (selects &&
          isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
              sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(definition))
        values.insert(definition->getOperand(0));
      else
        sources.insert(current);
      continue;
    }
    auto argument = cast<BlockArgument>(current);
    Block *block = argument.getOwner();
    if (block->isEntryBlock()) {
      sources.insert(current);
      continue;
    }
    for (auto predecessor = block->pred_begin();
         predecessor != block->pred_end(); ++predecessor) {
      auto branch =
          dyn_cast<BranchOpInterface>((*predecessor)->getTerminator());
      Value incoming =
          branch ? branch.getSuccessorOperands(
                       predecessor.getSuccessorIndex())[argument.getArgNumber()]
                 : Value();
      if (!incoming)
        return {};
      values.insert(incoming);
    }
  }
  return sources;
}

bool isAllocated(Value source) {
  return source.getDefiningOp<sim::SimRefAllocOp>() != nullptr;
}

/// Whether `reference` names a variable of the design, or storage that the
/// function itself allocates.
bool isNamedStorage(Value reference) {
  SetVector<Value> sources = getSources(reference, /*selects=*/true);
  return !sources.empty() && llvm::all_of(sources, [](Value source) {
    return isa<BlockArgument>(source) || isAllocated(source) ||
           source.getDefiningOp<sim::SimContextStorageOp>();
  });
}

/// Whether the function itself allocates the storage that `reference` names.
bool isOwnStorage(Value reference) {
  SetVector<Value> sources = getSources(reference, /*selects=*/true);
  return !sources.empty() && llvm::all_of(sources, isAllocated);
}

/// Whether `value`, which is live while the process waits, is the same in each
/// run and is no storage of the process itself.
bool isSameInEachRun(Value value) {
  if (isa<sim::RefType>(value.getType()) &&
      llvm::any_of(getSources(value, /*selects=*/true), isAllocated))
    return false;
  SetVector<Value> values;
  values.insert(value);
  for (size_t index = 0; index != values.size(); ++index) {
    SetVector<Value> sources = getSources(values[index], /*selects=*/false);
    if (sources.size() != 1)
      return false;
    // The entry block runs once.
    Operation *definition = sources.front().getDefiningOp();
    if (!definition || definition->getBlock()->isEntryBlock())
      continue;
    if (definition->getNumRegions() || !isMemoryEffectFree(definition))
      return false;
    values.insert(definition->operand_begin(), definition->operand_end());
  }
  return true;
}

/// Whether the process carries something of one run into the next one in its
/// own frame.
bool keepsValues(Operation *wait) {
  Block *resumed = wait->getSuccessor(0);
  Liveness liveness(wait->getParentOp());
  ArrayRef<BlockArgument> arguments = resumed->getArguments();
  // The last one can be the countdown of an exchange filter. It decides only
  // when the filter compares the inputs, and not what a run does.
  if (schedule::has<schedule::Field::ExchangeState>(wait) &&
      !arguments.empty() && arguments.back().getType().isInteger(32))
    arguments = arguments.drop_back();
  return !llvm::all_of(arguments, isSameInEachRun) ||
         !llvm::all_of(liveness.getLiveIn(resumed), isSameInEachRun);
}

/// Whether an operation that writes `value` through `reference` changes only
/// what the runtime can compare, or storage that ends with the run.
bool writesState(Value reference, Type value) {
  return holdsBits(value) ? isNamedStorage(reference) : isOwnStorage(reference);
}

/// Whether a run that executes `operation`, which is no call, can still have a
/// mark.
bool keepsMark(Operation *operation) {
  if (isMemoryEffectFree(operation) ||
      operation->hasTrait<OpTrait::HasRecursiveMemoryEffects>())
    return true;
  if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
    return writesState(store.getReference(), store.getValue().getType());
  if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation))
    return holdsBits(drive.getValue().getType());
  if (auto update = dyn_cast<sim::SimNBAEnqueueOp>(operation))
    return !update.getDelay() && !update.getClockingOutput() &&
           holdsBits(update.getValue().getType());
  // The runtime notes the beginning of the triggered state (15.5.3).
  if (auto trigger = dyn_cast<sim::SimEventTriggerOp>(operation))
    return !trigger.getDelay() && !trigger.getNonblocking();
  if (isa<sim::SimRefAllocOp,
          // The runtime notes output and new processes. The end of the
          // simulation ends the loop too.
          sim::SimDisplayOp, sim::SimSpawnOp, sim::SimDeferredEnqueueOp,
          sim::SimDeferredFlushOp, sim::SimErrorOp, sim::SimFatalOp,
          sim::SimFinishOp,
          // These read what only a step of the scheduler or a run without a
          // mark changes.
          sim::SimTimeNowOp, sim::SimEventTriggeredOp,
          sim::SimSchedulerCohortOp, sim::SimTerminationRequestedOp,
          sim::SimManagedWatchOp, sim::SimObserverBindOp,
          sim::SimAssertionEnabledOp, sim::SimAssertionActionStateOp,
          sim::SimSampledReadOp,
          // These are about the run itself.
          sim::SimStatusCheckOp, sim::SimGCSafepointOp, sim::SimControlEnterOp,
          sim::SimControlLeaveOp, sim::SimProcessOwnUpdatesOp,
          sim::SimObserverReadsBeginOp, sim::SimObserverReadsDiscardOp,
          sim::SimObserverManagedReadOp,
          // Only a run without a mark reads the coverage.
          sim::SimCoveragePointHitOp>(operation))
    return true;
  // A new string changes nothing that exists.
  if (operation->hasTrait<sim::OpTrait::AllocatesManagedStorage>())
    return llvm::all_of(operation->getResultTypes(),
                        llvm::IsaPred<sim::StringType>) &&
           llvm::all_of(operation->getOperandTypes(), [](Type type) {
             return isa<sim::StringType>(type) || holdsBits(type);
           });
  // A collection can clear a weak reference at any time.
  auto interface = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!interface || isa<sim::SimWeakGetOp>(operation))
    return false;
  SmallVector<MemoryEffects::EffectInstance> effects;
  interface.getEffects(effects);
  return llvm::all_of(effects, [](const MemoryEffects::EffectInstance &effect) {
    SideEffects::Resource *resource = effect.getResource();
    return isa<MemoryEffects::Read>(effect.getEffect()) &&
           (resource == sim::StorageResource::get() ||
            resource == sim::NetResource::get() ||
            resource == sim::HeapResource::get() ||
            resource == sim::InventoryResource::get());
  });
}

/// The subroutine that `operation` calls by name.
StringRef getStaticCallee(Operation *operation) {
  return llvm::TypeSwitch<Operation *, StringRef>(operation)
      .Case<sim::SimCallOp, sim::SimClassDirectCallOp, sim::SimTaskCallOp>(
          [](auto call) { return call.getCallee(); })
      .Default(StringRef());
}

/// The only wait of `process` if no event at it can be lost where the runtime
/// leaves out a run that would change nothing: the wait of always_comb,
/// always_latch, a whole always @*, a continuous assignment or a port for
/// whatever it reads, or one that an initial procedure reaches only once.
Operation *getWait(sim::SimFuncOp process) {
  sim::EntryKind kind = process.getEntryKind();
  if (kind != sim::EntryKind::AlwaysComb &&
      kind != sim::EntryKind::AlwaysLatch && kind != sim::EntryKind::Always &&
      kind != sim::EntryKind::Continuous && kind != sim::EntryKind::PortInput &&
      kind != sim::EntryKind::PortOutput && kind != sim::EntryKind::Initial)
    return nullptr;
  Operation *wait = nullptr;
  for (Block &block : process.getBody()) {
    Operation *terminator = block.getTerminator();
    if (!sim::isSuspensionOp(terminator) || isa<sim::SimTaskCallOp>(terminator))
      continue;
    if (wait || !isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
                     sim::SimSuspendObserveOp>(terminator))
      return nullptr;
    wait = terminator;
  }
  if (!wait)
    return nullptr;
  // An explicit @(...) counts its events.
  if (kind == sim::EntryKind::Always &&
      !schedule::has<schedule::metadata::topLevelWildcardWait>(wait))
    return nullptr;
  Block *resumed = wait->getSuccessor(0);
  if (kind == sim::EntryKind::Initial &&
      (resumed == wait->getBlock() || resumed->isReachable(wait->getBlock())))
    return nullptr;
  return wait;
}

class TalosSimMarkStateOnlyWaitsPass final
    : public impl::TalosSimMarkStateOnlyWaitsPassBase<
          TalosSimMarkStateOnlyWaitsPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    SymbolTable symbols(getOperation());
    bodies.clear();
    for (auto process : getOperation().getOps<sim::SimFuncOp>()) {
      Operation *wait = process.isExternal() ? nullptr : getWait(process);
      if (!wait || !changesOnlyState(process, symbols) || keepsValues(wait))
        continue;
      schedule::set<schedule::metadata::stateOnlyWait>(
          wait, UnitAttr::get(&getContext()));
      ++numWaits;
    }
  }

private:
  /// What the body of one function does.
  struct Body {
    bool keepsMark = true;
    bool waits = false;
    bool assignsNonblocking = false;
    SmallVector<StringRef> callees;
  };
  llvm::DenseMap<Operation *, Body> bodies;

  const Body &getBody(sim::SimFuncOp function) {
    auto [entry, inserted] = bodies.try_emplace(function);
    Body &body = entry->second;
    if (!inserted)
      return body;
    function.getBody().walk([&](Operation *operation) {
      if (StringRef callee = getStaticCallee(operation); !callee.empty()) {
        body.callees.push_back(callee);
        // The callee may write what a reference names.
        body.keepsMark =
            llvm::all_of(operation->getOperands(), [](Value value) {
              return !isa<sim::RefType>(value.getType()) ||
                     isNamedStorage(value);
            });
      } else if (sim::isSuspensionOp(operation)) {
        body.waits = true;
      } else {
        body.keepsMark = keepsMark(operation);
        body.assignsNonblocking |= isa<sim::SimNBAEnqueueOp>(operation);
      }
      return body.keepsMark ? WalkResult::advance() : WalkResult::interrupt();
    });
    return body;
  }

  /// Whether all that `process` executes, with all that it calls, keeps a mark.
  bool changesOnlyState(sim::SimFuncOp process, const SymbolTable &symbols) {
    // Nothing else assigns to a variable of always_comb or always_latch (IEEE
    // 1800-2023 9.2.2.2, 9.2.2.3). The nonblocking assignments of two other
    // processes to one variable keep their order.
    const bool singleWriter =
        process.getEntryKind() == sim::EntryKind::AlwaysComb ||
        process.getEntryKind() == sim::EntryKind::AlwaysLatch;
    SetVector<Operation *> functions;
    functions.insert(process);
    for (size_t index = 0; index != functions.size(); ++index) {
      const Body &body = getBody(cast<sim::SimFuncOp>(functions[index]));
      if (!body.keepsMark || (body.waits && index != 0) ||
          (body.assignsNonblocking && !singleWriter))
        return false;
      for (StringRef name : body.callees) {
        auto callee = symbols.lookup<sim::SimFuncOp>(name);
        if (!callee || callee.isExternal())
          return false;
        functions.insert(callee);
      }
    }
    return true;
  }
};

} // namespace
} // namespace talos
