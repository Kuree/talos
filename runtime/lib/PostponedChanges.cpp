//===- PostponedChanges.cpp - Changes that $strobe can't make ------------===//
//
// An evaluation in the Postponed region changes nothing of the design (IEEE
// 1800-2023 4.4.2.9). The compiler refuses each write of a variable, and of a
// property unless the evaluation made the object. Whether a built-in object
// behind a handle belongs to the design shows only at run time.
//
//===----------------------------------------------------------------------===//

#include "SlotConvergence.h"

#include "ProcessContext.h"

talos_rt_status talos_rt_refuse_postponed(talos_rt_context *context,
                                          const char *effect) {
  ContextMutexLock lock(context);
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  TALOS_RT_TRY {
    std::string message = talos_rt_describe_running_process_unlocked(context);
    if (!message.empty())
      message += ": ";
    // The words of the compiler's error (PostponedChanges in
    // PostponedChangeAnalysis.cpp).
    message += std::string("this ") + effect +
               ", which is not allowed in the Postponed region";
    setLastErrorUnlocked(context, std::move(message));
  }
  TALOS_RT_CATCH_ALL {}
  return TALOS_RT_INVALID_LIFECYCLE;
}

void talos_rt_note_postponed_object(talos_rt_context *context,
                                    const talos_rt_object_v1 *object) {
  ContextMutexLock lock(context);
  if (context->postponedObjectsTime != context->schedulerTime) {
    context->postponedObjects.clear();
    context->postponedObjectsTime = context->schedulerTime;
  }
  context->postponedObjects.insert(talos_rt_managed_object_identity(object));
}

bool talos_rt_made_postponed(talos_rt_context *context,
                             const talos_rt_object_v1 *object) {
  ContextMutexLock lock(context);
  return object && context->postponedObjectsTime == context->schedulerTime &&
         context->postponedObjects.count(
             talos_rt_managed_object_identity(object)) != 0;
}

talos_rt_status
talos_rt_check_postponed_object(talos_rt_context *context,
                                const talos_rt_object_v1 *object,
                                const char *effect) {
  return !object || talos_rt_made_postponed(context, object)
             ? TALOS_RT_OK
             : talos_rt_refuse_postponed(context, effect);
}
