//===- SlotConvergence.h - Time slots that do not end -----------*- C++ -*-===//
//
// Processes that wake each other without a delay keep a simulation in one time
// slot forever (IEEE 1800-2023 4.5: time advances only once every region of the
// slot is empty). A process that runs more than --converge-limit times in one
// slot ends the simulation with an error. It is a limit and no proof. The
// default, 10,000,000 runs, ends a small design after some seconds and leaves
// room for a testbench that does much work without a delay.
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
// Settling. Two blocks such as `always_comb begin x = 0; if (c) x = y; end` and
// the same with x and y exchanged can wake each other forever: each one wakes
// the other with a value that it takes back before it ends. The order in which
// active events run is free, and a process may be suspended anywhere (4.7), so
// this order is legal, but so are orders that end. In a long slot the runtime
// takes one that does: it leaves out a run that would change nothing. That is
// the order in which the process reaches its wait only after the values that
// woke it have come and gone (9.4.2).
//
// What a run reads need not be known. The compiler marks the wait of a
// combinational process (TALOS_RT_WAIT_STATE_ONLY) if the run from there to the
// next wait does the same each time that it begins with the same state, and
// changes nothing but variables and nets that hold bits. The runtime keeps a
// copy of these. As long as nothing but runs from marked waits takes place and
// the state is that of the copy before each of them, a process at a marked wait
// whose last run began with this state sleeps on. Everything else ends the
// look: a run from any other wait, also from an explicit @(...); an NBA region
// and any other step of the scheduler; and a hidden change
// (talos_rt_context::hiddenChanges). A loop that brings new values to each run
// still reaches the limit, and so does one with a member that has no mark.
//
// The generated coordinator does not tell the runtime of each run. If its
// rounds run nothing but processes at marked waits and leave the state as it
// is, it leaves the rest of the time slot to the runtime.
//
// The first look comes after some steps, more for a large state, and each later
// one twice as far into the slot. A look first compares the state only before
// and after a number of runs, and follows each run only if it is the same. So
// all looks together cost a small part of the slot.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_SLOTCONVERGENCE_H
#define TALOS_RUNTIME_LIB_SLOTCONVERGENCE_H

#include "RuntimeInternal.h"

// Set --converge-limit; 0 counts nothing.
void talos_rt_set_converge_limit_unlocked(talos_rt_context *context,
                                          uint64_t limit);

// The second stage of the functions below. `asleep` is set if the process goes
// back to its wait instead of running.
__attribute__((cold)) talos_rt_status talos_rt_count_process_run_unlocked(
    talos_rt_context *context, ScheduledProcess &process);
__attribute__((cold)) talos_rt_status talos_rt_note_process_run_unlocked(
    talos_rt_context *context, ScheduledProcess &process, bool &asleep);
__attribute__((cold)) talos_rt_status talos_rt_note_design_task_run_unlocked(
    talos_rt_context *context, ScheduledDesignTask &task, bool &asleep);
__attribute__((cold)) talos_rt_status talos_rt_count_callback_run_unlocked(
    talos_rt_context *context, const char *reason);
// The runtime is about to call the generated coordinator.
__attribute__((cold)) talos_rt_status
talos_rt_count_coordinator_run_unlocked(talos_rt_context *context);
// Generated code called the runtime for the run of one process, which is over.
// True if the runtime has to run the rest of the slot.
__attribute__((cold)) bool
talos_rt_takes_slot_unlocked(talos_rt_context *context);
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

// The scheduler enters the current time slot and counts its steps from here.
// Generated code can have begun the slot: the steps since then stay counted.
inline void restartSlotSteps(talos_rt_context *context) {
  if (SlotRuns *runs = context->slotRuns.get();
      runs && runs->generation && runs->time == context->schedulerTime)
      [[unlikely]]
    runs->firstStep -= context->schedulerSlotProgress;
  context->schedulerSlotProgress = 0;
  context->schedulerSlotWatch = talos_rt_context::kSlotWatchStart;
}

// The time slot is long enough to count the runs of each process.
inline bool countsSlotRuns(const talos_rt_context *context) {
  return __builtin_expect(
      context->schedulerSlotProgress >= context->schedulerSlotWatch, 0);
}

// `process` is about to run, or to evaluate the condition of its wait. If
// `asleep` is set it does neither: its wake is over, and it sleeps on.
inline talos_rt_status noteProcessRunUnlocked(talos_rt_context *context,
                                              ScheduledProcess &process,
                                              bool &asleep) {
  return countsSlotRuns(context)
             ? talos_rt_note_process_run_unlocked(context, process, asleep)
             : TALOS_RT_OK;
}

// The process has been woken for nothing: it waits on for the next change.
void talos_rt_sleep_on_unlocked(talos_rt_context *context,
                                ScheduledProcess &process);
void talos_rt_sleep_on_unlocked(talos_rt_context *context,
                                ScheduledDesignTask &task);

// The kind, position and scope of the running process, or nothing if it is not
// known.
std::string
talos_rt_describe_running_process_unlocked(const talos_rt_context *context);

// Print what kept the slot from ending, after TALOS_RT_NOT_CONVERGED.
void talos_rt_report_not_converged_unlocked(talos_rt_context *context);

#endif
