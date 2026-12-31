//===- PostponedChanges.cpp - Changes that $strobe can't make ------------===//
//
// An evaluation in the Postponed region changes nothing of the design (IEEE
// 1800-2023 4.4.2.9). The compiler refuses each write of a variable. Whether an
// object behind a handle belongs to the design shows only at run time: an
// evaluation can change the objects that it makes itself.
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
    // SimulationDialect.cpp).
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

talos_rt_status
talos_rt_check_postponed_object(talos_rt_context *context,
                                const talos_rt_object_v1 *object,
                                const char *effect) {
  if (!object)
    return TALOS_RT_OK;
  ContextMutexLock lock(context);
  if (context->postponedObjectsTime == context->schedulerTime &&
      context->postponedObjects.count(talos_rt_managed_object_identity(object)))
    return TALOS_RT_OK;
  return talos_rt_refuse_postponed(context, effect);
}
