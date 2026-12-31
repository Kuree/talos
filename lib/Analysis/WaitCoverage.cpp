//===- WaitCoverage.cpp - What a repeating wait may leave out -------------===//

#include "talos/Analysis/WaitCoverage.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

using namespace mlir;
namespace talos::analysis {

std::optional<ChangeWait> getChangeWait(sim::SimFuncOp function) {
  Operation *wait = nullptr;
  bool single = true;
  function.walk([&](Operation *op) {
    if (!sim::isSuspensionOp(op))
      return;
    single &= !wait;
    wait = op;
  });
  if (!wait || !single || schedule::has<schedule::Field::ConditionWait>(wait))
    return std::nullopt;
  auto inActive = [](sim::EventRegionAttr region) {
    return !region || region.getValue() == sim::EventRegion::Active;
  };
  if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait)) {
    if (inActive(change.getResumeRegionAttr()))
      return ChangeWait{wait, {change.getWatched()}};
  } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait)) {
    if (inActive(any.getResumeRegionAttr()) &&
        llvm::all_of(any.getEdges(), [](int32_t edge) {
          return edge == static_cast<int32_t>(sim::EdgeKind::Change);
        }))
      return ChangeWait{wait, SmallVector<Value>(any.getWatched())};
  }
  return std::nullopt;
}

std::optional<Range> getHandleRange(const HandleFacts &facts, Value handle) {
  auto found = facts.find(handle);
  if (found == facts.end() || !found->second.descriptor || !found->second.width)
    return std::nullopt;
  auto root = ActivationMemoryAnalysis::getRoot(found->second.resource,
                                                *found->second.descriptor);
  if (!root)
    return std::nullopt;
  return Range{*root, found->second.low, found->second.width};
}

bool coversReads(const HandleFacts &facts, ValueRange watched, Ranges reads) {
  Ranges covered;
  for (Value handle : watched)
    // A watched selection covers only the element that its index names now.
    if (auto range = getHandleRange(facts, handle);
        range && !facts.find(handle)->second.dynamic)
      covered.push_back(*range);
  normalize(covered);
  normalize(reads);
  return subtract(reads, covered).empty();
}

bool carriesState(const ChangeWait &wait) {
  return wait.op->getSuccessor(0)->getNumArguments() != 0;
}
} // namespace talos::analysis
