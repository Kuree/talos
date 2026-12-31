//===- PostponedChanges.cpp - Changes that $strobe can't make ------------===//
//
// Only the running evaluation may change the objects it makes (4.4.2.9).
//
//===----------------------------------------------------------------------===//

#include "SlotConvergence.h"

#include "ProcessContext.h"

void ManagedReadFrame::spillPostponed() {
  auto overflow = std::make_unique<PostponedOverflow>();
  auto &heap = context->postponedHeapObjects;
  overflow->heap.insert(heap.begin() + basePostponedHeap, heap.end());
  auto &groups = context->postponedCovergroups;
  overflow->groups.insert(groups.begin() + basePostponedGroups, groups.end());
  heap.resize(basePostponedHeap);
  groups.resize(basePostponedGroups);
  postponedOverflow = overflow.release();
}

void ManagedReadFrame::releasePostponed() noexcept {
  context->postponedHeapObjects.resize(basePostponedHeap);
  context->postponedCovergroups.resize(basePostponedGroups);
  if (postponedOverflow) [[unlikely]] {
    delete postponedOverflow;
    postponedOverflow = nullptr;
  }
}

extern "C" talos_rt_status
talos_rt_v1_check_postponed(talos_rt_context *context,
                            talos_rt_object_v1 *owner, uint64_t payload,
                            uint32_t managed, const char *message) {
  // A null reference on a control-flow edge denotes an unselected
  // array owner. An unconditional design effect has payload zero.
  if (!talos_rt_runs_postponed(context))
    return TALOS_RT_OK;
  if (managed == 1) {
    if (talos_rt_made_postponed(context, owner))
      return TALOS_RT_OK;
  } else if ((!managed && payload == UINT64_MAX) ||
             !talos_rt_refers_to_design(context, owner, payload, managed)) {
    return TALOS_RT_OK;
  }
  ContextMutexLock lock(context);
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  TALOS_RT_TRY { setLastErrorUnlocked(context, message); }
  TALOS_RT_CATCH_ALL {}
  return context->schedulerStatus;
}

talos_rt_status talos_rt_refuse_postponed(talos_rt_context *context,
                                          const char *effect) {
  ContextMutexLock lock(context);
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  TALOS_RT_TRY {
    std::string message = talos_rt_describe_running_process_unlocked(context);
    if (!message.empty())
      message += ": ";
    message += "Postponed evaluation ";
    message += effect;
    setLastErrorUnlocked(context, std::move(message));
  }
  TALOS_RT_CATCH_ALL {}
  return TALOS_RT_INVALID_LIFECYCLE;
}

void talos_rt_note_postponed_object(talos_rt_context *context,
                                    const talos_rt_object_v1 *object) {
  if (!object || !context)
    return;
  if (auto *frame = context->readFrame)
    if (uint64_t id = talos_rt_managed_object_identity(object))
      frame->notePostponedHeap(id);
}

bool talos_rt_made_postponed(talos_rt_context *context,
                             const talos_rt_object_v1 *object) {
  auto *frame = context ? context->readFrame : nullptr;
  return object && frame &&
         frame->hasPostponedHeap(talos_rt_managed_object_identity(object));
}

talos_rt_status
talos_rt_check_postponed_object(talos_rt_context *context,
                                const talos_rt_object_v1 *object,
                                const char *effect) {
  return !object || talos_rt_made_postponed(context, object)
             ? TALOS_RT_OK
             : talos_rt_refuse_postponed(context, effect);
}
