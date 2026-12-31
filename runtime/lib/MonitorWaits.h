//===- MonitorWaits.h - What the $monitor tasks wait for --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_MONITORWAITS_H
#define TALOS_RUNTIME_LIB_MONITORWAITS_H

#include "talos/Runtime/Runtime.h"

#include <cstdint>
#include <vector>

struct talos_rt_context;
struct MonitorWaiter;
struct ScheduledDesignTask;
struct ScheduledProcess;

enum class MonitorWaitKind {
  // The waiter is no monitor.
  None,
  // The end of each time slot compares the state that the arguments read. The
  // monitor subscribes to nothing.
  Watched,
  // The monitor has to subscribe to what its arguments read. A change makes it
  // due (SignalWaitLatch::monitorChange) and does not wake it.
  Subscribed,
};

// The process `logical` begins to wait on `wait`, which also watches the
// objects in `extras`.
MonitorWaitKind talos_rt_begin_monitor_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    const talos_rt_execution_descriptor_v1 *execution, uint64_t logical,
    const std::vector<std::vector<uint64_t>> &extras);
// The monitor `logical` waits no longer. Returns whether it had subscribed.
bool talos_rt_end_monitor_wait_unlocked(talos_rt_context *context,
                                        uint64_t logical);
// The record of a monitor, or null.
MonitorWaiter *talos_rt_monitor_waiter_unlocked(talos_rt_context *context,
                                                uint64_t logical);
// Whether the end of this time slot has something to do for a monitor.
bool talos_rt_monitor_due_unlocked(talos_rt_context *context);
// The monitor flag changed.
void talos_rt_update_slot_watches_unlocked(talos_rt_context *context);
// The image that holds the state may have changed.
void talos_rt_refresh_slot_watches_unlocked(talos_rt_context *context);

// Evaluates argument `index` of the waiting monitor `process`. `reads`, null if
// the argument can read no object, gets those that it read. The wait then
// watches them.
bool talos_rt_evaluate_monitor_argument_unlocked(
    talos_rt_context *context, const ScheduledProcess &process, uint32_t index,
    std::vector<uint64_t> &value, std::vector<uint64_t> &unknown,
    std::vector<uint64_t> *reads);
bool talos_rt_evaluate_monitor_argument_unlocked(
    talos_rt_context *context, const ScheduledDesignTask &process,
    uint32_t index, std::vector<uint64_t> &value,
    std::vector<uint64_t> &unknown, std::vector<uint64_t> *reads);

#endif // TALOS_RUNTIME_LIB_MONITORWAITS_H
