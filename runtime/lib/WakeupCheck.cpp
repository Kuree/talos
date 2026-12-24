//===- WakeupCheck.cpp - Every wait has one deliverer, and it delivers ----===//
//
// A process that waits for a signal is woken either by generated fanout or by
// a runtime subscription, never by both and never by neither. Under
// --debug-check-wakeups the runtime verifies this at the end of every time
// slot that it drains, and compares the watched value with the one the process
// went to sleep on: a waiter that still sleeps although the value changed
// (IEEE 1800-2023 9.4.2) lost its wake-up. The simulation then stops with an
// error.
//
// Generated code can rerun a process of its plan without telling the runtime,
// so the comparison covers only processes outside the plan. It compares bits:
// a change that is none for its type (-0.0 to 0.0, another string of equal
// contents) and one that a VPI write asked not to propagate (38.35) are
// reported as well.
//
//===----------------------------------------------------------------------===//

#include "WakeupCheck.h"
#include "ProcessShared.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"

#include <cinttypes>
#include <cstdio>

using talos::process::currentWait;
using talos::process::waitEntries;

namespace {

using WatchedBit = WakeupCheck::Bit;

/// Whether a wait is a plain change or edge wait: no condition decides the
/// wake-up, and an update of the process itself wakes it like any other.
bool comparable(const talos_rt_wait_record_v1 *wait) {
  return wait && (wait->flags & ~TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) == 0;
}

/// The bits a wait entry watches; none for an entry without a packed signal.
std::vector<WatchedBit> readEntry(const talos_rt_context *context,
                                  const talos_rt_wait_entry_v1 &entry) {
  std::vector<WatchedBit> bits;
  if (entry.stable_id == UINT64_MAX ||
      entry.reserved == TALOS_RT_WAIT_WIDTH_MANAGED)
    return bits;
  // An edge of a vector is an edge of its least significant bit (9.4.2).
  uint32_t width = entry.edge == TALOS_RT_WAIT_EDGE_CHANGE ? entry.reserved : 1;
  bits.resize(width);
  for (uint32_t bit = 0; bit != width; ++bit)
    if (!talos_rt_read_signal_bit_unlocked(context, entry.stable_id, bit,
                                           bits[bit].first, bits[bit].second))
      return {};
  return bits;
}

/// Whether going from `before` to `after` needs an event of kind `edge`,
/// whatever values came in between (9.4.2, Table 9-2).
bool impliesEvent(talos_rt_wait_edge_kind edge,
                  const std::vector<WatchedBit> &before,
                  const std::vector<WatchedBit> &after) {
  if (before.size() != after.size() || before.empty() || before == after)
    return false;
  if (edge == TALOS_RT_WAIT_EDGE_CHANGE || edge == TALOS_RT_WAIT_EDGE_BOTH)
    return true;
  auto level = [](WatchedBit bit) {
    return bit.second ? 1 : bit.first ? 2 : 0;
  };
  int from = level(before[0]), to = level(after[0]);
  return edge == TALOS_RT_WAIT_EDGE_POSEDGE   ? to > from
         : edge == TALOS_RT_WAIT_EDGE_NEGEDGE ? to < from
                                              : false;
}

} // namespace

void talos_rt_note_sleep_unlocked(talos_rt_context *context, uint64_t logical,
                                  uint32_t suspendKind,
                                  const talos_rt_wait_record_v1 *wait) {
  auto &asleep = context->wakeupCheck->asleep;
  if ((suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       suspendKind != TALOS_RT_SUSPEND_EDGE) ||
      !comparable(wait)) {
    asleep.erase(logical);
    return;
  }
  std::vector<std::vector<WatchedBit>> values;
  for (uint32_t index = 0; index != wait->count; ++index)
    values.push_back(readEntry(context, waitEntries(wait)[index]));
  asleep[logical] = std::move(values);
}

bool talos_rt_check_wakeups_unlocked(talos_rt_context *context) {
  bool sound = true;
  auto fail = [&](uint64_t logical, const char *what) {
    sound = false;
    std::fprintf(stderr,
                 "talos: internal error: at time %" PRIu64 " process %" PRIu64
                 "%s %s\n",
                 context->schedulerTime, logical & ~kNativeLogicalProcessTag,
                 logical & kNativeLogicalProcessTag ? "" : " (bytecode)", what);
  };
  auto check = [&](const auto &scheduled, uint64_t logical,
                   const talos_rt_wait_record_v1 *wait,
                   const ScheduledProcess *process) {
    if (!scheduled.started || scheduled.explicitlySuspended ||
        (scheduled.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
         scheduled.suspendKind != TALOS_RT_SUSPEND_EDGE) ||
        !wait || signalWaitWoken(scheduled))
      return;
    bool design = !(logical & kNativeLogicalProcessTag);
    bool planned = process && process->aotActorSlot != UINT32_MAX;
    bool generated =
        process && talos_rt_generated_wait_unlocked(context, *process);
    bool restorable =
        process && talos_rt_restores_wait_unlocked(context, *process);
    bool subscribed = !scheduled.signalSubscriptions.empty() ||
                      talos_rt_conditional_waiter_registered(
                          context, logical & ~kNativeLogicalProcessTag, design);
    if (subscribed && generated)
      return fail(logical, "has two deliverers for one wait");
    // A null virtual interface or handle selects nothing to wait for.
    bool watches = false;
    for (uint32_t index = 0; index != wait->count; ++index)
      watches |= waitEntries(wait)[index].stable_id != UINT64_MAX;
    if (!subscribed && !generated && !restorable && watches)
      return fail(logical, "waits for a signal that nobody reports to it");
    auto found = context->wakeupCheck->asleep.find(logical);
    if (generated || planned || !comparable(wait) ||
        found == context->wakeupCheck->asleep.end() ||
        found->second.size() != wait->count)
      return;
    for (uint32_t index = 0; index != wait->count; ++index)
      if (impliesEvent(waitEntries(wait)[index].edge, found->second[index],
                       readEntry(context, waitEntries(wait)[index])))
        return fail(logical, "sleeps through a change it waits for");
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance)
      check(process, kNativeLogicalProcessTag | process.token,
            currentWait(process), &process);
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated)
      check(task, task.id, designTaskWait(task), nullptr);
  if (!sound)
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return sound;
}

extern "C" talos_rt_status
talos_rt_v1_context_check_wakeups(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    context->wakeupCheck.reset(new WakeupCheck);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}
