//===- BytecodeSuspensionEncoding.cpp - Suspension instruction selection -===//

#include "BytecodeEncoder.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

using namespace mlir;

namespace talos::bytecode {

static uint32_t directSignalWaitFlags(Operation *operation) {
  bool suppressActiveSelf =
      ::talos::schedule::has<schedule::metadata::topLevelWildcardWait>(
          operation) ||
      ::talos::schedule::has<schedule::metadata::proceduralEventWait>(
          operation);
  uint32_t flags = suppressActiveSelf ? TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF
                                      : TALOS_RT_WAIT_FLAGS_NONE;
  if (::talos::schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(
          operation))
    flags |= TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES;
  if (::talos::schedule::has<::talos::schedule::Field::ConditionWait>(
          operation))
    flags |= TALOS_RT_WAIT_CONDITION;
  return flags;
}

std::optional<LogicalResult>
Encoder::encodeSuspensionOperation(FunctionPlan &plan, Operation *operation) {
  if (isa<sim::SimObserverBindOp>(operation))
    return success();
  if (auto boundary = dyn_cast<sim::SimControlBoundaryOp>(operation)) {
    if (!plan.frame)
      return boundary.emitOpError("control boundary has no canonical frame");
    const ProcessSuspension *suspension = plan.frame->getSuspension(boundary);
    if (!suspension)
      return boundary.emitOpError("control boundary is missing frame analysis");
    ArrayRef<ProcessFrameValue> slots =
        plan.frame->getContinuationLayout(suspension->continuationID);
    if (slots.size() != boundary.getResumeOperands().size())
      return boundary.emitOpError("resume continuation frame arity mismatch");
    for (auto [value, slot] :
         llvm::zip_equal(boundary.getResumeOperands(), slots)) {
      uint64_t transferSize =
          slot.storageSize * (slot.hasSecondaryStorage() ? 2 : 1);
      if (transferSize > UINT32_MAX)
        return boundary.emitOpError(
            "canonical frame transfer exceeds the bytecode ABI limit");
      emitFrameTransfer(plan, StoreFrame, value, slot.valueOffset,
                        static_cast<uint32_t>(transferSize),
                        slot.isFourState() ? slot.unknownOffset : UINT64_MAX);
    }
    if (failed(emitIntrinsic(plan, kIntrinsicControlBoundary,
                             {boundary.getActivation()}, {},
                             suspension->continuationID)))
      return failure();
    auto mapping =
        addMap(plan, boundary.getBody()->getArguments(), plan, ValueRange{});
    uint64_t jump = emit({Jump, 0, 0, static_cast<uint32_t>(mapping.first),
                          static_cast<uint32_t>(mapping.second)});
    plan.branches.push_back({jump, boundary.getBody()});
    return success();
  }
  if (auto control = dyn_cast<sim::SimProcessControlOp>(operation)) {
    if (!plan.frame) {
      if (control.getKind() == sim::ProcessControlKind::Suspend)
        return control.emitOpError(
            "callable process suspend requires CPS frame lowering");
      if (!control.getContinuationOperands().empty())
        return control.emitOpError(
            "callable process control cannot carry continuation operands");
      auto continuation =
          plan.callableControlContinuations.find(control.getContinuation());
      if (continuation == plan.callableControlContinuations.end()) {
        if (plan.callableControlContinuations.size() == UINT32_MAX)
          return control.emitOpError(
              "callable continuation space is exhausted");
        continuation =
            plan.callableControlContinuations
                .try_emplace(control.getContinuation(),
                             plan.callableControlContinuations.size() + 1)
                .first;
      }
      emit({ProcessControl, static_cast<uint16_t>(control.getKind()), 0,
            reg(plan, control.getProcess()), 0, 0, 0, continuation->second});
      return success();
    }
    const ProcessSuspension *suspension = plan.frame->getSuspension(control);
    if (!suspension)
      return control.emitOpError("process control is missing frame analysis");
    ArrayRef<ProcessFrameValue> slots =
        plan.frame->getContinuationLayout(suspension->continuationID);
    if (slots.size() != control.getContinuationOperands().size())
      return control.emitOpError("continuation frame arity mismatch");
    for (auto [value, slot] :
         llvm::zip_equal(control.getContinuationOperands(), slots)) {
      uint64_t transferSize =
          slot.storageSize * (slot.hasSecondaryStorage() ? 2 : 1);
      if (transferSize > UINT32_MAX)
        return control.emitOpError(
            "canonical frame transfer exceeds the bytecode ABI limit");
      emitFrameTransfer(plan, StoreFrame, value, slot.valueOffset,
                        static_cast<uint32_t>(transferSize),
                        slot.isFourState() ? slot.unknownOffset : UINT64_MAX);
    }
    emit({ProcessControl, static_cast<uint16_t>(control.getKind()), 0,
          reg(plan, control.getProcess()), 0, 0, 0,
          suspension->continuationID});
    return success();
  }
  if (auto suspend = dyn_cast<sim::SimSuspendDelayOp>(operation))
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_DELAY,
                      TALOS_RT_WAIT_FLAGS_NONE, {}, {}, suspend.getDelay());
  if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_CHANGE;
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_CHANGE, directSignalWaitFlags(suspend.getOperation()),
        ArrayRef<uint32_t>(&edge, 1), {suspend.getWatched()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendLevelOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_CHANGE;
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(),
                      TALOS_RT_SUSPEND_CHANGE, TALOS_RT_WAIT_LEVEL_TRUE,
                      ArrayRef<uint32_t>(&edge, 1), {suspend.getWatched()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendEdgeOp>(operation)) {
    uint32_t edge = static_cast<uint32_t>(suspend.getEdge());
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_EDGE,
                      directSignalWaitFlags(suspend.getOperation()),
                      ArrayRef<uint32_t>(&edge, 1), {suspend.getWatched()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendEdgeIffOp>(operation)) {
    SmallVector<uint32_t> edges{static_cast<uint32_t>(suspend.getEdge()),
                                TALOS_RT_WAIT_EDGE_NONE};
    SmallVector<Value> watched{suspend.getWatched(), suspend.getCondition()};
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_EDGE,
                      TALOS_RT_WAIT_EDGE_IFF |
                          directSignalWaitFlags(suspend.getOperation()),
                      edges, watched);
  }
  if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(operation)) {
    SmallVector<uint32_t> edges;
    for (int32_t edge : suspend.getEdges())
      edges.push_back(static_cast<uint32_t>(edge));
    SmallVector<Value> watched(suspend.getWatched());
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_EDGE,
                      directSignalWaitFlags(suspend.getOperation()), edges,
                      watched);
  }
  if (auto suspend = dyn_cast<sim::SimSuspendClockSetOp>(operation)) {
    SmallVector<uint32_t> edges;
    for (int32_t edge : suspend.getEdges())
      edges.push_back(static_cast<uint32_t>(edge));
    SmallVector<Value> watched(suspend.getPrimaries());
    llvm::append_range(watched, suspend.getConditions());
    auto predicates =
        suspend->getAttrOfType<DenseI32ArrayAttr>("condition_predicates");
    bool hasObserverCondition = false;
    for (auto [index, condition] : llvm::enumerate(suspend.getConditions())) {
      uint32_t predicate = predicates ? predicates[index] : 0;
      bool observer = isa<sim::ObserverType>(condition.getType());
      hasObserverCondition |= observer;
      edges.push_back(
          observer ? TALOS_RT_WAIT_CONDITION_OBSERVER + predicate
                   : (predicates ? TALOS_RT_WAIT_CONDITION_PREDICATE + predicate
                                 : TALOS_RT_WAIT_EDGE_NONE));
    }
    uint64_t conditionMask = 0;
    for (auto [index, condition] :
         llvm::enumerate(suspend.getConditionIndices()))
      if (condition >= 0)
        conditionMask |= uint64_t{1} << index;
    uint32_t flags = TALOS_RT_WAIT_CLOCK_OCCURRENCE;
    if (suspend->hasAttr("slot_final"))
      flags |= TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL;
    if (hasObserverCondition)
      flags |= TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS;
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_EDGE,
                      flags, edges, watched, Value{},
                      suspend.getOccurrenceSite(), conditionMask);
  }
  if (auto suspend = dyn_cast<sim::SimSuspendEventOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_NONE;
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_EVENT,
        ::talos::schedule::has<::talos::schedule::Field::ConditionWait>(
            operation)
            ? TALOS_RT_WAIT_CONDITION
            : TALOS_RT_WAIT_FLAGS_NONE,
        ArrayRef<uint32_t>(&edge, 1), {suspend.getEvent()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendEventOrderOp>(operation)) {
    SmallVector<uint32_t> edges(suspend.getEvents().size(),
                                TALOS_RT_WAIT_EDGE_NONE);
    SmallVector<Value> events(suspend.getEvents());
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_EVENT_ORDER, TALOS_RT_WAIT_FLAGS_NONE, edges, events);
  }
  if (auto suspend = dyn_cast<sim::SimSuspendMailboxOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_NONE;
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_MAILBOX, static_cast<uint32_t>(suspend.getKind()),
        ArrayRef<uint32_t>(&edge, 1), {suspend.getMailbox()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendSemaphoreOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_NONE;
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(),
                      TALOS_RT_SUSPEND_SEMAPHORE, TALOS_RT_WAIT_FLAGS_NONE,
                      ArrayRef<uint32_t>(&edge, 1), {suspend.getSemaphore()},
                      suspend.getKeys());
  }
  if (auto suspend = dyn_cast<sim::SimSuspendForeverOp>(operation))
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_FOREVER, TALOS_RT_WAIT_FLAGS_NONE, {}, {});
  if (auto suspend = dyn_cast<sim::SimSuspendAwaitOp>(operation)) {
    uint32_t edge = TALOS_RT_WAIT_EDGE_NONE;
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_AWAIT,
                      TALOS_RT_WAIT_FLAGS_NONE, ArrayRef<uint32_t>(&edge, 1),
                      {suspend.getProcess()});
  }
  if (auto suspend = dyn_cast<sim::SimSuspendJoinOp>(operation)) {
    SmallVector<uint32_t> edges(suspend.getProcesses().size(),
                                TALOS_RT_WAIT_EDGE_NONE);
    SmallVector<Value> processes(suspend.getProcesses());
    return encodeWait(plan, suspend.getOperation(),
                      suspend.getContinuationOperands(), TALOS_RT_SUSPEND_JOIN,
                      static_cast<talos_rt_wait_flags>(suspend.getKind()),
                      edges, processes);
  }
  if (auto suspend = dyn_cast<sim::SimSuspendChildrenOp>(operation))
    return encodeWait(
        plan, suspend.getOperation(), suspend.getContinuationOperands(),
        TALOS_RT_SUSPEND_CHILDREN, TALOS_RT_WAIT_FLAGS_NONE, {}, {});
  if (auto suspend = dyn_cast<sim::SimSuspendObserveOp>(operation))
    return encodeObserverWait(plan, suspend);
  return std::nullopt;
}

} // namespace talos::bytecode
