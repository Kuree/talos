//===- MonitorWaits.h - What the $monitor tasks wait for --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_MONITORWAITS_H
#define TALOS_RUNTIME_LIB_MONITORWAITS_H

#include "talos/Runtime/Runtime.h"

#include <cstdint>
#include <vector>

struct talos_rt_context;
struct SignalWaitLatch;
struct MonitorWaiter;

enum class MonitorWaitKind {
  // The waiter is no monitor.
  None,
  // The end of each time slot compares the state that the arguments read. The
  // monitor subscribes to nothing.
  Watched,
  // The monitor has to subscribe to what its arguments read. A change marks
  // arguments due (SignalWaitLatch::dueArguments) and does not wake it.
  Subscribed,
};

// The process `logical` begins to wait on `wait`.
MonitorWaitKind talos_rt_begin_monitor_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    const talos_rt_execution_descriptor_v1 *execution, uint64_t logical);
// The monitor `logical` waits no longer. Returns whether it had subscribed.
bool talos_rt_end_monitor_wait_unlocked(talos_rt_context *context,
                                        uint64_t logical);
// A signal that the subscribed monitor `token` reads changed.
void talos_rt_note_monitor_change_unlocked(talos_rt_context *context,
                                           SignalWaitLatch &latch,
                                           uint64_t token, bool designWaiter,
                                           uint64_t stableID,
                                           uint64_t bitWidth);
// The last sample, including the managed reads of each argument.
MonitorWaiter *talos_rt_monitor_waiter_unlocked(talos_rt_context *context,
                                                uint64_t logical);
// Whether the end of this time slot has something to do for a monitor.
bool talos_rt_monitor_due_unlocked(talos_rt_context *context);
// The monitor flag changed.
void talos_rt_update_slot_watches_unlocked(talos_rt_context *context);
// The image that holds the state may have changed.
void talos_rt_refresh_slot_watches_unlocked(talos_rt_context *context);

// Evaluate the arguments of the waiting monitors `tokens` and wake those with a
// value that differs from the one displayed last.
bool talos_rt_evaluate_postponed_processes_unlocked(
    talos_rt_context *context, const std::vector<uint64_t> &tokens);
bool talos_rt_evaluate_postponed_design_tasks_unlocked(
    talos_rt_context *context, const std::vector<uint64_t> &tokens);

#endif // TALOS_RUNTIME_LIB_MONITORWAITS_H
