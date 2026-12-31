//===- PostponedChanges.cpp - Changes that $strobe can't make ------------===//
//
// Only the running evaluation may change the objects it makes (4.4.2.9).
//
//===----------------------------------------------------------------------===//

#include "SlotConvergence.h"

#include "ProcessContext.h"

extern "C" talos_rt_status
talos_rt_v1_check_postponed(talos_rt_context *context,
                            talos_rt_object_v1 *owner, uint64_t payload,
                            uint32_t managed, const char *message) {
  // A null reference on a control-flow edge denotes an unselected
  // array owner. An unconditional design effect has payload zero.
  if (!talos_rt_runs_postponed(context) ||
      (!managed && payload == UINT64_MAX) ||
      !talos_rt_refers_to_design(context, owner, payload, managed))
    return TALOS_RT_OK;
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
  ContextMutexLock lock(context);
  if (auto *frame = context->readFrame)
    frame->made().heap.insert(talos_rt_managed_object_identity(object));
}

bool talos_rt_made_postponed(talos_rt_context *context,
                             const talos_rt_object_v1 *object) {
  ContextMutexLock lock(context);
  auto *frame = context->readFrame;
  return object && frame && frame->objects &&
         frame->objects->heap.count(talos_rt_managed_object_identity(object));
}

talos_rt_status
talos_rt_check_postponed_object(talos_rt_context *context,
                                const talos_rt_object_v1 *object,
                                const char *effect) {
  return !object || talos_rt_made_postponed(context, object)
             ? TALOS_RT_OK
             : talos_rt_refuse_postponed(context, effect);
}
