//===- SimulationAnalysis.cpp - Shared simulation optimization facts -----===//

#include "talos/Analysis/SimulationAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"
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

SmallVector<ConsumedBitRange> collectConsumedBitRanges(Value loadedValue,
                                                       uint64_t baseLow,
                                                       uint64_t fullWidth) {
  auto isTwoStateType = [](Type type) {
    Type scalar = sim::getPackedScalarType(type);
    return scalar && !isa<sim::LogicType>(scalar);
  };
  auto packedWidthOf = [](Type type) -> std::optional<uint64_t> {
    if (auto w = sim::getPackedWidth(type))
      return *w;
    return sim::getProvenanceSpan(type);
  };
  DenseMap<Value, SmallVector<ConsumedBitRange>> memo;
  llvm::SmallDenseSet<Value, 16> active;
  std::function<SmallVector<ConsumedBitRange>(Value, uint64_t)> collect =
      [&](Value value, uint64_t width) -> SmallVector<ConsumedBitRange> {
    if (width == 0)
      return {};
    if (auto it = memo.find(value); it != memo.end())
      return it->second;
    bool twoState = isTwoStateType(value.getType());
    if (!active.insert(value).second)
      return {{0, width, twoState}};
    SmallVector<ConsumedBitRange> result;
    auto addClamped = [&](uint64_t low, uint64_t span, bool isTwoState) {
      if (span == 0 || low >= width)
        return;
      uint64_t clamped = std::min(span, width - low);
      result.push_back({low, clamped, isTwoState || twoState});
    };
    for (Operation *user : value.getUsers()) {
      if (auto toBits = dyn_cast<sim::SimLogicToBitsOp>(user)) {
        auto sub = collect(toBits.getResult(), width);
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, /*isTwoState=*/true);
      } else if (isa<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp>(
                     user)) {
        auto sub = collect(user->getResult(0), width);
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, u.twoStateOnly);
      } else if (auto extract = dyn_cast<sim::SimLogicExtractOp>(user)) {
        auto subW = packedWidthOf(extract.getType());
        int64_t lowBit = extract.getLowBit();
        if (!subW || lowBit < 0 || static_cast<uint64_t>(lowBit) >= width) {
          addClamped(0, width, false);
          continue;
        }
        auto sub = collect(extract.getResult(), *subW);
        for (const ConsumedBitRange &u : sub)
          if (u.low <= width - static_cast<uint64_t>(lowBit))
            addClamped(static_cast<uint64_t>(lowBit) + u.low, u.width,
                       u.twoStateOnly);
      } else if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(user)) {
        auto elem = sim::getAggregateProvenanceSubelement(
            extract.getInput().getType(), unsigned(extract.getIndex()));
        auto subW = packedWidthOf(extract.getType());
        if (!elem || !subW || elem->first >= width) {
          addClamped(0, width, false);
          continue;
        }
        auto sub = collect(extract.getResult(), *subW);
        for (const ConsumedBitRange &u : sub)
          if (u.low <= width - elem->first)
            addClamped(elem->first + u.low, u.width, u.twoStateOnly);
      } else if (auto trunc = dyn_cast<arith::TruncIOp>(user)) {
        uint64_t subW = trunc.getType().getIntOrFloatBitWidth();
        auto sub = collect(trunc.getResult(), std::min(subW, width));
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, /*isTwoState=*/true);
      } else if (auto shrui = dyn_cast<arith::ShRUIOp>(user)) {
        APInt shiftAmt;
        if (shrui.getLhs() == value &&
            matchPattern(shrui.getRhs(), m_ConstantInt(&shiftAmt)) &&
            shiftAmt.ult(width)) {
          uint64_t shift = shiftAmt.getZExtValue();
          auto sub = collect(shrui.getResult(), width);
          for (const ConsumedBitRange &u : sub)
            if (u.low <= width - shift)
              addClamped(shift + u.low, u.width, /*isTwoState=*/true);
        } else {
          addClamped(0, width, false);
        }
      } else {
        addClamped(0, width, false);
      }
    }
    active.erase(value);
    memo[value] = result;
    return result;
  };
  auto relative = collect(loadedValue, fullWidth);
  SmallVector<ConsumedBitRange> shifted;
  shifted.reserve(relative.size());
  for (const ConsumedBitRange &u : relative)
    shifted.push_back({baseLow + u.low, u.width, u.twoStateOnly});
  return shifted;
}

Value stripReferenceViews(Value value) {
  while (auto view = value.getDefiningOp<ViewLikeOpInterface>())
    value = view.getViewSource();
  return value;
}

Operation *getLocalAllocation(Value reference, bool includeArgumentViews) {
  while (Operation *definition = reference.getDefiningOp()) {
    if (isa<sim::SimRefAllocOp>(definition))
      return definition;
    if (isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
            sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(definition)) {
      reference = definition->getOperand(0);
      continue;
    }
    if (includeArgumentViews &&
        isa<sim::SimArgumentRefFromRefOp, sim::SimArgumentRefRetypeOp>(
            definition)) {
      reference = definition->getOperand(0);
      continue;
    }
    return nullptr;
  }
  return nullptr;
}

bool isLocalAllocationReference(Value reference, bool includeArgumentViews) {
  return getLocalAllocation(reference, includeArgumentViews) != nullptr;
}

llvm::SetVector<Value> collectReferenceSources(Value value,
                                               bool stripRefProjections) {
  llvm::SetVector<Value> values, sources;
  values.insert(value);
  for (size_t index = 0; index != values.size(); ++index) {
    Value current = values[index];
    if (Operation *definition = current.getDefiningOp()) {
      if (stripRefProjections &&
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
      if (!branch)
        return {};
      SuccessorOperands operands =
          branch.getSuccessorOperands(predecessor.getSuccessorIndex());
      if (argument.getArgNumber() >= operands.size())
        return {};
      Value incoming = operands[argument.getArgNumber()];
      if (!incoming)
        return {};
      values.insert(incoming);
    }
  }
  return sources;
}

} // namespace talos::analysis
