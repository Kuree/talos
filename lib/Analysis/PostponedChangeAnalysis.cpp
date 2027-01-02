//===- PostponedChangeAnalysis.cpp - Changes that $strobe can't make -----===//

#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::analysis {

using namespace sim;

PostponedEffect getPostponedEffect(Operation *operation, bool root) {
  // Only the monitor itself may wait for a new evaluation (21.2.3).
  if (isa<SimSuspendDelayOp>(operation) ||
      (!root && isTypedSuspensionOp(operation)))
    return {{}, "waits"};
  return llvm::TypeSwitch<Operation *, PostponedEffect>(operation)
      .Case<SimRefStoreOp, SimArgumentRefStoreOp, SimManagedStoreOp,
            SimManagedElementStoreOp, SimManagedBitsDynStoreOp,
            SimContainerNotifyOwnerOp>(
          [](auto store) { return PostponedEffect{store.getReference(), {}}; })
      .Case([](SimRefCopyOp op) {
        return PostponedEffect{op.getDestination(), {}};
      })
      .Case<SimManagedNBAEnqueueOp, SimManagedNBAEnqueueMaskedOp,
            SimReferencePathNBAEnqueueOp, SimContinuousUpdateOp,
            SimDriverDriveOp, SimDriverDriveInertialOp,
            SimRefStoreProceduralPathOp, SimProceduralPathRegisterOp,
            SimDriverDriveInertialStrengthPairOp, SimDriverDriveDelayedNetOp,
            SimDriverDriveChangedOp, SimMosDriveDelayedOp, SimNBAEnqueueOp,
            SimNetWriteOp, SimOverrideOp, SimDynamicOverrideOp,
            SimReleaseOverrideOp>(
          [](Operation *) { return PostponedEffect{{}, {}, true}; })
      .Case([](SimEventTriggerOp) {
        return PostponedEffect{{}, "triggers an event"};
      })
      .Case([](SimSpawnOp) { return PostponedEffect{{}, "starts a process"}; })
      .Case([](SimRandomSetStateOp) {
        return PostponedEffect{
            {}, "changes the state of a random number generator"};
      })
      .Case<SimProcessControlOp, SimProcessSetRandomStateOp>([](Operation *op) {
        if (!op->getOperand(0).getDefiningOp<SimProcessCurrentOp>())
          return PostponedEffect{};
        return PostponedEffect{
            {},
            isa<SimProcessControlOp>(op)
                ? "controls a process"
                : "changes the state of a random number generator"};
      })
      // Built-in objects check the actual handle in their runtime entry points.
      .Case<SimContainerSwapOp, SimContainerDeleteOp, SimContainerWriteOp,
            SimContainerImportFixedOp, SimQueuePopOp, SimQueuePushBackOp>(
          [](auto op) { return PostponedEffect{op.getContainer(), {}}; })
      .Case<SimQueueDeleteOp, SimQueueInsertOp>(
          [](auto op) { return PostponedEffect{op.getQueue(), {}}; })
      .Case<SimAssocWriteOp, SimAssocDeleteOp, SimAssocSetDefaultOp>(
          [](auto op) { return PostponedEffect{op.getArray(), {}}; })
      .Default([](Operation *) { return PostponedEffect{}; });
}

bool needsPostponedChecks(SimFuncOp function) {
  return function.getBody()
      .walk([](Operation *op) {
        PostponedEffect effect = getPostponedEffect(op, false);
        bool writes =
            effect.reference &&
            !getReferenceRoot(effect.reference).getDefiningOp<SimRefAllocOp>();
        if (auto call = dyn_cast<SimDPICallOp>(op))
          writes = !call.getIsPure();
        return writes || effect.scheduled || !effect.action.empty()
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

SmallVector<SimFuncOp> postponedRoots(SimDesignOp design) {
  SmallVector<SimFuncOp> roots;
  bool samples = false;
  for (auto function : design.getOps<SimFuncOp>()) {
    if (function.isExternal())
      continue;
    // Active code can also query monitor.current. Only the callback
    // evaluates the monitor arguments at the end of the slot (21.2.3).
    if (function.getHomeRegion() == EventRegion::Postponed ||
        has<metadata::CovergroupStrobeSampleEvaluator>(function) ||
        has<metadata::PersistentMonitor>(function))
      roots.push_back(function);
    samples |= has<metadata::CovergroupBlockEventSampleEvaluator>(function);
  }
  if (!samples || roots.empty())
    return roots;

  // Registration can happen in a different process. Even a sample can
  // trigger another block event. Match both the block and its boundary.
  SymbolTable symbols(design);
  DenseMap<std::pair<uint64_t, unsigned>, SmallVector<SimFuncOp>> observers;
  design.walk([&](SimCovergroupBlockEventRegisterOp op) {
    auto binding = op.getSampler().getDefiningOp<SimObserverBindOp>();
    auto sampler = symbols.lookup<SimFuncOp>(binding.getEvaluator());
    for (auto [id, kind] :
         llvm::zip_equal(op.getTargetIds(), op.getEventKinds()))
      observers[{id, kind}].push_back(sampler);
  });
  DesignOrigins origins(design);
  DenseSet<Operation *> seen;
  for (size_t i = 0; i < roots.size(); ++i) {
    EvaluationStorageAnalysis graph(roots[i], origins);
    for (auto &[fn, calls] : graph.getCallers())
      fn->walk([&](SimCovergroupBlockEventFireOp fire) {
        auto key =
            std::make_pair(fire.getTargetId(), unsigned(fire.getEventKind()));
        for (SimFuncOp sample : observers.lookup(key))
          if (seen.insert(sample).second)
            roots.push_back(sample);
      });
  }
  return roots;
}

} // namespace talos::analysis
