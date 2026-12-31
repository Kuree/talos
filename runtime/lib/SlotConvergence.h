//===- SlotConvergence.h - A limit for one time slot ------------*- C++ -*-===//
//
// Processes that wake each other without a delay keep a simulation in one time
// slot forever (IEEE 1800-2023 4.5: time advances only once every region of the
// slot is empty). A process that runs more than --converge-limit times in one
// slot ends the simulation with an error. It is a limit and no proof.
//
// Independent processes never share a count, whatever tasks they call. Those
// that one statement makes again and again do, since each runs only a few times
// (SlotRuns::Spawned). VPI callbacks are counted for their reason.
//
// Counting has two stages, so that a slot costs nothing extra while it is
// short. The scheduler counts its steps in schedulerSlotProgress anyway. From
// schedulerSlotWatch steps on, each run is also counted for its process. A slot
// with very many processes gets there without any repetition, so the number of
// steps alone never ends a simulation. A small limit is therefore approximate:
// a slot always gets its first million steps, and native code and bytecode do
// not take the same steps. Rounds of the generated coordinator are sampled,
// each sample for about a thousandth of the limit, until a process has 99% of
// it. From there each round is counted, so an error never rests on samples
// alone.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_SLOTCONVERGENCE_H
#define TALOS_RUNTIME_LIB_SLOTCONVERGENCE_H

#include "RuntimeInternal.h"

// Set --converge-limit; 0 counts nothing.
void talos_rt_set_converge_limit_unlocked(talos_rt_context *context,
                                          uint64_t limit);

// The second stage of the functions below.
__attribute__((cold)) talos_rt_status talos_rt_count_process_run_unlocked(
    talos_rt_context *context, ScheduledProcess &process);
__attribute__((cold)) talos_rt_status talos_rt_count_design_task_run_unlocked(
    talos_rt_context *context, ScheduledDesignTask &task);
__attribute__((cold)) talos_rt_status talos_rt_count_callback_run_unlocked(
    talos_rt_context *context, const char *reason);
// The runtime is about to call the generated coordinator.
__attribute__((cold)) talos_rt_status
talos_rt_count_coordinator_run_unlocked(talos_rt_context *context);
// The running process makes a process with the body `descriptor`, or `function`
// of the design's bytecode. `process` is the new one's.
__attribute__((cold)) talos_rt_status talos_rt_note_spawn_unlocked(
    talos_rt_context *context, const talos_rt_process_descriptor_v1 *descriptor,
    uint32_t function, ProcessSlotRuns &process);
// A value-change callback is about to run. One that writes its own variable
// runs again before the scheduler takes a step, so these count their own steps.
talos_rt_status talos_rt_count_value_change_unlocked(talos_rt_context *context);
// A change makes a waiter evaluate an expression that writes. The write can
// make other waiters evaluate theirs before the scheduler takes a step, so
// these count their own steps too. `process` is the waiter's.
talos_rt_status talos_rt_count_evaluation_unlocked(talos_rt_context *context,
                                                   ProcessSlotRuns &process);

// The time slot is long enough to count the runs of each process.
inline bool countsSlotRuns(const talos_rt_context *context) {
  return __builtin_expect(
      context->schedulerSlotProgress >= context->schedulerSlotWatch, 0);
}

// `process` is about to run, or to evaluate the condition of its wait.
inline talos_rt_status noteProcessRunUnlocked(talos_rt_context *context,
                                              ScheduledProcess &process) {
  return countsSlotRuns(context)
             ? talos_rt_count_process_run_unlocked(context, process)
             : TALOS_RT_OK;
}

// The kind, position and scope of the running process, or nothing if it is not
// known.
std::string
talos_rt_describe_running_process_unlocked(const talos_rt_context *context);

// Print what kept the slot from ending, after TALOS_RT_NOT_CONVERGED.
void talos_rt_report_not_converged_unlocked(talos_rt_context *context);

#endif
