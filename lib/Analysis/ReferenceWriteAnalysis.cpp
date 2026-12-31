//===- ReferenceWriteAnalysis.cpp - Writes behind a reference -------------===//

#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationSwitches.h"

#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace talos::analysis {

/// Whether an operation is a wait that only watches its operands, apart from
/// those that it passes to its continuation. A task call also suspends, but
/// its callee can write; so can any operation that is not named here.
static bool onlyWatches(Operation *op) {
  return isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
             sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
             sim::SimSuspendClockSetOp, sim::SimSuspendEventOrderOp,
             sim::SimSuspendObserveOp, schedule::NativeSuspendChangeOp,
             schedule::NativeSuspendEdgeOp, schedule::NativeSuspendEdgeIffOp,
             schedule::NativeSuspendAnyOp, schedule::NativeSuspendClockSetOp,
             schedule::NativeSuspendEventOrderOp,
             schedule::NativeSuspendObserveOp>(op);
}

bool isReferenceType(Type type) {
  return isa<sim::RefType, sim::NetType, sim::DriverType, sim::ArgumentRefType,
             sim::ReferencePathType>(type);
}

bool ReferenceWriteAnalysis::isBoundFormal(Value value) {
  auto argument = dyn_cast<BlockArgument>(value);
  if (!argument || !argument.getOwner()->isEntryBlock())
    return false;
  auto function = dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
  return function &&
         function.getArgAttr(argument.getArgNumber(),
                             sim::metadata::DescriptorId::getNameStr());
}

bool ReferenceWriteAnalysis::visitUse(
    OpOperand &use, llvm::function_ref<void(Value)> follow) const {
  Operation *op = use.getOwner();
  unsigned index = use.getOperandNumber();
  auto enter = [&](StringRef callee, unsigned formal) {
    auto function = symbols.lookup<sim::SimFuncOp>(callee);
    if (!function || function.isExternal() || function.getBody().empty() ||
        formal >= function.getNumArguments())
      return true;
    follow(function.getArgument(formal));
    return false;
  };
  if (auto call = dyn_cast<sim::SimCallOp>(op))
    return enter(call.getCallee(), index);
  if (auto spawn = dyn_cast<sim::SimSpawnOp>(op))
    return enter(spawn.getCallee(), index);
  if (auto call = dyn_cast<sim::SimTaskCallOp>(op);
      call && index < call.getArgumentCount())
    return enter(call.getCallee(), index);
  if (auto bind = dyn_cast<sim::SimObserverBindOp>(op)) {
    // The captures follow the context argument. A dependency is only watched.
    if (index < static_cast<unsigned>(bind.getCaptureCount()))
      return enter(bind.getEvaluator(), index + 1);
    return false;
  }
  if (isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
          sim::SimReturnOp>(op))
    return true;

  if (auto branch = dyn_cast<BranchOpInterface>(op))
    if (std::optional<BlockArgument> argument =
            branch.getSuccessorBlockArgument(index)) {
      follow(*argument);
      return false;
    }
  if (mayWriteThrough(use))
    return true;
  for (Value result : op->getResults())
    if (isReferenceType(result.getType()))
      follow(result);
  return false;
}

bool mayWriteThrough(OpOperand &use) {
  Operation *op = use.getOwner();
  if (onlyWatches(op))
    return false;
  // Output formats a net's strength by its handle, and a frame that holds a
  // formal only keeps its storage alive.
  if (isa<sim::SimDisplayOp, sim::SimStringOutputFormatOp,
          sim::SimClockingOutputTrackOp, sim::SimClockingOutputCurrentOp,
          sim::SimClockingBlockEventPendingOp,
          sim::SimClockingBlockEventOccurredOp, sim::SimNetReadOp,
          sim::SimNetCountDriversOp, sim::SimDriverReadOp,
          sim::SimSampledReadOp, sim::SimArgumentRefLoadOp,
          sim::SimArgumentRefFrameRetainOp, sim::SimArgumentRefFrameReleaseOp>(
          op))
    return false;

  auto interface = dyn_cast<MemoryEffectOpInterface>(op);
  if (!interface)
    return true;
  SmallVector<MemoryEffects::EffectInstance> effects;
  interface.getEffects(effects);
  bool declared = false, onlyReads = true;
  for (const auto &effect : effects) {
    bool reads = isa<MemoryEffects::Read>(effect.getEffect());
    onlyReads &= reads;
    if (effect.getValue() != use.get())
      continue;
    if (!reads)
      return true;
    declared = true;
  }
  return !declared && !onlyReads;
}

bool ReferenceWriteAnalysis::mayWrite(Value reference) {
  if (auto found = known.find(reference); found != known.end())
    return found->second;
  llvm::DenseSet<Value> seen{reference};
  SmallVector<Value> pending{reference};
  bool writes = false;
  while (!writes && !pending.empty()) {
    Value value = pending.pop_back_val();
    if (auto found = known.find(value); found != known.end()) {
      writes = found->second;
      continue;
    }
    writes = llvm::any_of(value.getUses(), [&](OpOperand &use) {
      return visitUse(use, [&](Value next) {
        if (!isBoundFormal(next) && seen.insert(next).second)
          pending.push_back(next);
      });
    });
  }
  // Nothing that was reached writes, or this one does.
  if (writes)
    known[reference] = true;
  else
    for (Value value : seen)
      known[value] = false;
  return writes;
}

void forEachWriteWithoutReference(
    sim::SimDesignOp design,
    llvm::function_ref<void(Operation *, schedule::ComputeResourceKind,
                            uint64_t)>
        write) {
  for (auto pass : design.getOps<sim::SimPassSwitchDeclOp>()) {
    write(pass, schedule::ComputeResourceKind::Net, pass.getLhsNetId());
    if (!sim::isDirectedSwitch(pass))
      write(pass, schedule::ComputeResourceKind::Net, pass.getRhsNetId());
  }
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (!function.isExternal())
      continue;
    for (unsigned index = 0; index != function.getNumArguments(); ++index) {
      auto descriptor = function.getArgAttrOfType<IntegerAttr>(
          index, sim::metadata::DescriptorId::getNameStr());
      Type type = function.getArgumentTypes()[index];
      if (descriptor && isReferenceType(type))
        write(function,
              isa<sim::RefType>(type) ? schedule::ComputeResourceKind::Storage
                                      : schedule::ComputeResourceKind::Net,
              descriptor.getUInt());
    }
  }
}

} // namespace talos::analysis
