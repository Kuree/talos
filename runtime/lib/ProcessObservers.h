//===- ProcessObservers.h - Native computed observers ----------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_PROCESSOBSERVERS_H
#define TALOS_RUNTIME_LIB_PROCESSOBSERVERS_H

#include "ComputedWaits.h"
#include "talos/Runtime/Runtime.h"

#include <cstdint>

struct ScheduledDesignTask;
struct ScheduledProcess;
struct talos_rt_context;

ScheduledDesignTask *findDesignTask(talos_rt_context *context, uint64_t id);
ScheduledProcess *findScheduledProcess(talos_rt_context *context,
                                       uint64_t token);
// The process `token` names while it has an instance, else null. Unlike
// findScheduledProcess, it finds a terminated token without a scan.
ScheduledProcess *findLiveScheduledProcess(talos_rt_context *context,
                                           uint64_t token);
ScheduledProcess *
findScheduledProcessByInstance(talos_rt_context *context,
                               talos_rt_process_instance_v1 *instance);
void updateScheduledProcessInstance(talos_rt_context *context,
                                    ScheduledProcess &process,
                                    talos_rt_process_instance_v1 *instance);
talos_rt_computed_wait_record_v1 *computedWait(ScheduledProcess &process);
talos_rt_computed_wait_record_v1 *
currentComputedWait(ScheduledDesignTask &task);
bool talos_rt_evaluate_native_clock_condition_unlocked(
    talos_rt_context *context, uint64_t processToken, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t &value, uint64_t &unknown);
// IEEE 1800-2023 4.5, 9.4.3: makes, as the waiting process `token` about to
// run, the evaluations its computed wait owes (ComputedWaits.h).
talos_rt_status talos_rt_retest_native_computed_wait_unlocked(
    talos_rt_context *context, uint64_t token,
    talos::runtime::ComputedWaitRetest &result);
bool talos_rt_evaluate_native_bound_observer_unlocked(
    talos_rt_context *context, uint64_t processToken, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCapacity);
bool talos_rt_wake_direct_native_computed_waiter_unlocked(
    talos_rt_context *context, uint64_t processToken, SignalWaitLatch &latch);
bool talos_rt_wake_direct_design_computed_waiter_unlocked(
    talos_rt_context *context, uint64_t taskID, SignalWaitLatch &latch);

#endif // TALOS_RUNTIME_LIB_PROCESSOBSERVERS_H
