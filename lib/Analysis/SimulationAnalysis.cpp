//===- SimulationAnalysis.cpp - Shared simulation optimization facts -----===//

#include "talos/Analysis/SimulationAnalysis.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <limits>

using namespace mlir;

namespace talos::analysis {
bool containsFourStateLogic(Type type) {
  AttrTypeWalker walker;
  // A member's declared default belongs to its initializer, not to the
  // storage representation of its type (such as a 4-state key inside a map
  // default).
  walker.addWalk([](sim::FrozenConstantAttr) { return WalkResult::skip(); });
  walker.addWalk([](Type nested) {
    if (sim::isManagedHandleType(nested))
      return WalkResult::skip();
    return isa<sim::LogicType>(nested) ? WalkResult::interrupt()
                                       : WalkResult::advance();
  });
  return walker.walk<WalkOrder::PreOrder>(type).wasInterrupted();
}

uint64_t getSimulationOperationCost(Operation &operation) {
  if (sim::has<sim::metadata::Rematerialized>(&operation) &&
      operation.hasTrait<OpTrait::ConstantLike>())
    return 0;
  if (isa<sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimNetReadOp,
          sim::SimContinuousUpdateOp, sim::SimDriverDriveOp,
          sim::SimDriverDriveInertialOp, sim::SimRefStoreProceduralPathOp,
          sim::SimDriverDriveInertialStrengthPairOp, sim::SimMosDriveDelayedOp,
          sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp,
          sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
          sim::SimManagedNBAEnqueueMaskedOp, sim::SimReferencePathNBAEnqueueOp>(
          operation))
    return 3;
  if (isa<sim::SimCallOp>(operation))
    return 5;
  if (isa<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
          sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
          sim::SimSuspendClockSetOp, sim::SimSuspendEventOp,
          sim::SimSuspendEventOrderOp, sim::SimSuspendMailboxOp,
          sim::SimSuspendSemaphoreOp, sim::SimSuspendForeverOp,
          sim::SimSuspendAwaitOp, sim::SimSuspendJoinOp>(operation))
    return 1;
  return operation.hasTrait<OpTrait::IsTerminator>() ? 0 : 1;
}

uint64_t getSimulationOperationCost(Operation *operation) {
  uint64_t cost = 0;
  operation->walk([&](Operation *nested) {
    if (nested != operation)
      cost += getSimulationOperationCost(*nested);
  });
  return cost;
}

uint64_t getSimulationRegionCost(Region &region) {
  uint64_t cost = 0;
  region.walk([&](Operation *operation) {
    cost += getSimulationOperationCost(*operation);
  });
  return cost;
}

NBAMergeSafety::NBAMergeSafety(sim::SimDesignOp design) {
  auto observed =
      design
          ? ::talos::schedule::get<schedule::metadata::nbaTransientObservable>(
                design)
          : DenseI64ArrayAttr{};
  schedule::ComputeGraphAttr graph =
      design ? schedule::getComputeGraph(design) : schedule::ComputeGraphAttr{};
  if (!observed || !graph)
    return;
  known = true;
  if (auto roots = schedule::get<schedule::Field::NbaPrivateInfluence>(design))
    for (int64_t descriptor : roots.asArrayRef())
      privateInfluence.insert(static_cast<uint64_t>(descriptor));
  for (int64_t descriptor : observed.asArrayRef())
    observable.insert(static_cast<uint64_t>(descriptor));
  if (auto watched =
          ::talos::schedule::get<schedule::metadata::nbaChangeWatched>(design))
    for (int64_t descriptor : watched.asArrayRef())
      changeWatched.insert(static_cast<uint64_t>(descriptor));
  if (auto ordered =
          ::talos::schedule::get<schedule::metadata::nbaPerRootOrdered>(design))
    for (int64_t descriptor : ordered.asArrayRef())
      perRootOrdered.insert(static_cast<uint64_t>(descriptor));
  if (auto exempt =
          ::talos::schedule::get<schedule::metadata::nbaMergeExempt>(design))
    for (int64_t descriptor : exempt.asArrayRef())
      mergeExempt.insert(static_cast<uint64_t>(descriptor));
  for (Attribute node : graph.getNodes()) {
    auto commit = dyn_cast<schedule::ComputeNBACommitAttr>(node);
    if (!commit)
      continue;
    schedule::ComputeEffectAttr effect = commit.getEffect();
    if (effect.getResource() == schedule::ComputeResourceKind::Storage &&
        effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
        !effect.getDynamic())
      commitStorage.try_emplace(commit.getId(), effect.getDescriptor());
  }
}

bool hasFrozenSchedule(sim::SimDesignOp design) {
  if (design.getComputeGraphAttr())
    return true;
  AttrTypeWalker walker;
  walker.addWalk([](Attribute attribute) {
    return isa<schedule::ComputeGraphAttr, schedule::ComputeEffectAttr,
               schedule::FragmentABIAttr, schedule::ContinuationSiteAttr,
               schedule::TimingSiteAttr, schedule::NBASiteAttr,
               schedule::EventSiteAttr, native::FrameAttr,
               native::FrameInputsAttr, native::FrameCheckpointAttr>(attribute)
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  // Replay checkpoints belong to the module; inspecting its attributes does
  // not require visiting sibling designs or their executable bodies.
  for (Operation *parent = design->getParentOp(); parent;
       parent = parent->getParentOp())
    if (isa<ModuleOp>(parent) &&
        walker.walk(parent->getAttrDictionary()).wasInterrupted())
      return true;
  return design
      .walk([&](Operation *op) {
        if (auto function = dyn_cast<sim::SimFuncOp>(op))
          if (function.getEffectSummaryAttr() || function.getFragmentAbiAttr())
            return WalkResult::interrupt();
        if (schedule::has<schedule::Field::ComputeKernels>(op) ||
            schedule::has<schedule::Field::StaticBodyFusion>(op) ||
            schedule::has<schedule::Field::StaticFusion>(op))
          return WalkResult::interrupt();
        return walker.walk(op->getAttrDictionary());
      })
      .wasInterrupted();
}

} // namespace talos::analysis
