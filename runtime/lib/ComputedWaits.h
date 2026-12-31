//===- ComputedWaits.h - Computed wait clause semantics ---------*- C++ -*-===//
//
// What a computed wait's clause observes when its observers are evaluated,
// shared by the native and bytecode waiters, and the evaluations a waiting
// process owes for clauses whose observers may control processes.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_COMPUTEDWAITS_H
#define TALOS_RUNTIME_LIB_COMPUTEDWAITS_H

#include "MonitorWaits.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "talos/Runtime/Runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace talos::runtime {

// IEEE 1800-2023 4.5, 9.4.3: a waiting process evaluates its event expression
// when it runs. A publication does not evaluate the condition of a wait
// statement that writes nothing (testsConditionWhenRun) or an observer that may
// control a process (TALOS_RT_OBSERVER_CONTROLS_PROCESSES); it records in the
// clause the evaluation the waiter owes and wakes the waiter to make it. The
// waiter thus compares the expression's value when it runs with the value it
// last saw: a change undone before then is no edge, and an iff condition is
// read then (4.7 leaves the order of Active events open). These bits of a
// clause's flags are runtime state: generated code stores them zero.
inline constexpr uint32_t kComputedClauseOwesPrimary = UINT32_C(1) << 31;
// The publication the owed primary evaluation follows triggered an event the
// clause names (an EVENT_PRIMARY clause, 15.5.2).
inline constexpr uint32_t kComputedClauseOwesEvent = UINT32_C(1) << 30;
// The primary occurred; its iff condition is owed (9.4.2.3).
inline constexpr uint32_t kComputedClauseOwesCondition = UINT32_C(1) << 29;
inline constexpr uint32_t kComputedClauseOwed = kComputedClauseOwesPrimary |
                                                kComputedClauseOwesEvent |
                                                kComputedClauseOwesCondition;
// IEEE 1800-2023 9.4.2: a write of the waiter's own clause evaluation, made
// while the waiter was not waiting, reached this clause. The waiter reads the
// clause again as its previous value before it waits on, unless it evaluates
// the clause anyway.
inline constexpr uint32_t kComputedClauseStale = UINT32_C(1) << 28;
// The dependency kind of the end-of-slot evaluation of the monitors that are
// due (MonitorWaits.cpp). It reaches MonitorWaiter::dueArguments.
inline constexpr uint32_t kPostponedEvaluation = UINT32_MAX;
inline constexpr uint32_t kComputedClauseRuntimeState =
    kComputedClauseOwed | kComputedClauseStale;

// What evaluating the owed clauses of a computed wait decided.
enum class ComputedWaitRetest {
  // A clause occurred, or none was owed: the waiter resumes.
  Resume,
  // No clause occurred: the waiter keeps waiting at the same event control.
  Wait,
  // An owed evaluation killed the waiter or an ancestor of it (9.7).
  Killed,
  // An owed evaluation disabled a block the waiter waits in (9.6.2): it no
  // longer waits there, and runs, if at all, where the disable left it.
  Moved,
};

// IEEE 1800-2023 9.4.2: a computed waiter is not waiting while one of its
// clauses is being evaluated, so the writes of that evaluation do not resume
// it. They mark its other clauses stale (kComputedClauseStale). Whether
// `logicalProcess` is evaluating a clause, and that clause.
inline bool isEvaluatingComputedWait(const talos_rt_context *context,
                                     uint64_t logicalProcess) {
  for (const EvaluatingComputedWait &entry : context->evaluatingComputedWaits)
    if (entry.logicalProcess == logicalProcess)
      return true;
  return false;
}
inline bool isEvaluatingComputedClause(const talos_rt_context *context,
                                       uint64_t logicalProcess,
                                       uint32_t clause) {
  for (const EvaluatingComputedWait &entry : context->evaluatingComputedWaits)
    if (entry.logicalProcess == logicalProcess && entry.clause == clause)
      return true;
  return false;
}

// Marks a clause of a computed waiter as being evaluated while it lives.
class EvaluatingComputedClause {
public:
  EvaluatingComputedClause(talos_rt_context *context, uint64_t logicalProcess,
                           uint32_t clause)
      : context(context) {
    TALOS_RT_TRY {
      context->evaluatingComputedWaits.push_back({logicalProcess, clause});
      entered = true;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    }
  }
  EvaluatingComputedClause(const EvaluatingComputedClause &) = delete;
  EvaluatingComputedClause &
  operator=(const EvaluatingComputedClause &) = delete;
  ~EvaluatingComputedClause() {
    if (entered)
      context->evaluatingComputedWaits.pop_back();
  }
  explicit operator bool() const { return entered; }

private:
  talos_rt_context *context;
  bool entered = false;
};

// Holds the changes that an observer makes back from the other computed waiters
// until it is done. Their observers can write the same static variables, as two
// calls of one function do, and must not run in the middle of it: which value
// it then read would depend on how it was compiled. They run while the waiter
// still counts as being evaluated (EvaluatingComputedClause).
class ObserverPublications {
public:
  explicit ObserverPublications(talos_rt_context *context)
      : context(context), outerRunning(context->observerRunning) {
    outer.swap(context->observerPublications);
    context->observerRunning = true;
  }
  ObserverPublications(const ObserverPublications &) = delete;
  ObserverPublications &operator=(const ObserverPublications &) = delete;
  ~ObserverPublications() {
    if (!delivered)
      leave();
  }
  // The observer is done: its changes reach the other waiters.
  bool deliver() {
    const std::vector<ObserverPublication> made = leave();
    // These evaluations nest in this one: a long chain of them is refused.
    ++context->observerDepth;
    bool evaluated = true;
    for (size_t index = 0; evaluated && index != made.size(); ++index)
      evaluated = talos_rt_evaluate_computed_waiters_unlocked(
          context, made[index].kind, made[index].handle, made[index].width);
    --context->observerDepth;
    return evaluated;
  }

private:
  std::vector<ObserverPublication> leave() {
    delivered = true;
    context->observerRunning = outerRunning;
    outer.swap(context->observerPublications);
    return std::move(outer);
  }
  talos_rt_context *context;
  std::vector<ObserverPublication> outer;
  bool outerRunning;
  bool delivered = false;
};

inline bool
observerControlsProcesses(const talos_rt_execution_descriptor_v1 *execution,
                          uint64_t codeUnitID) {
  const talos_rt_observer_descriptor_v1 *descriptor =
      talos::process::findObserverDescriptor(execution, codeUnitID);
  return descriptor &&
         (descriptor->flags & TALOS_RT_OBSERVER_CONTROLS_PROCESSES) != 0;
}

inline talos_rt_computed_clause_v1 *
computedWaitClauses(talos_rt_computed_wait_record_v1 &wait) {
  return talos::process::computedWaitSpan<talos_rt_computed_clause_v1>(
      &wait, wait.clauses_offset, wait.clause_count);
}

// Whether the waiter ends the attempts of a concurrent assertion that a disable
// or abort condition interrupts (IEEE 1800-2023 16.12, 16.12.14).
inline bool
computedWaitCancelsAttempts(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  return clauses && wait.clause_count &&
         (clauses[0].flags & TALOS_RT_COMPUTED_CLAUSE_LEVEL_TRUE) != 0;
}

// Whether the change being published is a nonblocking update that the waiter,
// logical process `logical`, made to managed storage and that does not wake it.
inline bool ignoresOwnUpdate(const talos_rt_context &context,
                             const talos_rt_computed_wait_record_v1 &wait,
                             uint64_t logical) {
  return context.updatingLogicalProcessToken == logical &&
         (wait.flags & TALOS_RT_COMPUTED_WAIT_SUPPRESS_OWN_UPDATES) != 0;
}

// Whether the waiter owes the evaluation of a clause.
inline bool computedWaitOwesEvaluation(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  for (uint32_t index = 0; clauses && index != wait.clause_count; ++index)
    if (clauses[index].flags & kComputedClauseOwed)
      return true;
  return false;
}

// IEEE 1800-2023 9.4.2.1, 14.10: whether a clocking block event the waiter
// waits for is to come in the Observed region of this time step. The waiter is
// queued to resume after it, and another clause may still occur before.
inline bool
computedWaitAwaitsBlockEvent(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  for (uint32_t index = 0; clauses && index != wait.clause_count; ++index)
    if (clauses[index].flags & TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT_PENDING)
      return true;
  return false;
}

// Whether a clause of the wait names a clocking block (IEEE 1800-2023 14.10).
inline bool computedWaitNamesBlock(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  for (uint32_t index = 0; clauses && index != wait.clause_count; ++index)
    if (clauses[index].flags & TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT)
      return true;
  return false;
}

// A clause occurred: the waiter resumes and owes no other evaluation.
inline void forgetOwedEvaluations(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  for (uint32_t index = 0; clauses && index != wait.clause_count; ++index)
    clauses[index].flags &= ~kComputedClauseOwed;
}

inline uint64_t getLogicalProcess(const ScheduledProcess &process) {
  return TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token;
}
inline uint64_t getLogicalProcess(const ScheduledDesignTask &task) {
  return task.id;
}
inline void addPollCandidate(talos_rt_context *context,
                             const ScheduledProcess &process) {
  context->nativePollCandidates.insert(process.token);
}
inline void addPollCandidate(talos_rt_context *context,
                             const ScheduledDesignTask &task) {
  context->designPollCandidates.insert(task.id);
}
inline void removePollCandidate(talos_rt_context *context,
                                const ScheduledProcess &process) {
  context->nativePollCandidates.erase(process.token);
}
inline void removePollCandidate(talos_rt_context *context,
                                const ScheduledDesignTask &task) {
  context->designPollCandidates.erase(task.id);
}

// Has the scheduler run `waiter` in the region that it is queued in. Selecting
// a waiter takes it from the candidates, so one that waits on after it ran for
// an evaluation needs this as well.
template <typename Waiter>
inline void wakeWaiter(talos_rt_context *context, Waiter &waiter) {
  waiter.signalTriggered = true;
  context->prioritySignalPending |= waiter.prioritySignal;
  TALOS_RT_TRY { addPollCandidate(context, waiter); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
}

// Queues `waiter` to resume at the end of the Observed region of this time step
// if its wait says so, and else after it.
template <typename Waiter>
inline void deferToBlockEvent(talos_rt_context *context, Waiter &waiter) {
  const uint64_t logical = getLogicalProcess(waiter);
  talos_rt_note_block_event_waiter_unlocked(context, logical);
  wakeWaiter(context, waiter);
  if (waiter.observedResumption == ObservedResumption::End ||
      (waiter.postObserved() &&
       waiter.queuedRegion == TALOS_RT_REGION_OBSERVED))
    return;
  context->postObservedResumptions.push_back(logical);
  waiter.queuedRegion = TALOS_RT_REGION_OBSERVED;
  waiter.observedResumption = ObservedResumption::Post;
}

// Another clause occurred before the Observed region: `waiter` resumes in its
// home region.
template <typename Waiter> inline void resumeBeforeBlockEvent(Waiter &waiter) {
  waiter.queuedRegion = waiter.homeRegion;
  waiter.observedResumption = ObservedResumption::Ordinary;
}

// Whether `waiter`, which waits on `wait`, is queued to resume at a clocking
// block event, before which another clause may still occur.
template <typename Waiter>
inline bool isQueuedForBlockEvent(const Waiter &waiter,
                                  talos_rt_computed_wait_record_v1 &wait) {
  return waiter.postObserved() && computedWaitAwaitsBlockEvent(wait);
}

// Whether `waiter` has been woken to resume from `wait`, not only to make the
// evaluations that it owes or at a block event to come. Nothing that happens
// before it runs changes that. The clocking events that it waits for are still
// noted, as a resume() after a suspend() begins the wait again (9.7).
template <typename Waiter>
inline bool isWokenToResume(const Waiter &waiter,
                            talos_rt_computed_wait_record_v1 &wait) {
  return waiter.signalTriggered && !isQueuedForBlockEvent(waiter, wait) &&
         !computedWaitOwesEvaluation(wait);
}

// Who evaluates the clauses of a waiter: a change that reaches it while it
// waits, or the waiter itself, which was woken for that and then waits on
// (waitOn) unless a clause resumes it.
enum class ClauseEvaluator { Change, Waiter };

// IEEE 1800-2023 9.4.2, 9.4.2.1, 14.10: clause `index` of `wait`, on which
// `waiter` waits, has occurred, and its iff condition holds. Returns whether
// the waiter resumes (resumeFromWait). The clocking event of a clocking block
// clause does not resume it yet: the block event is to come in the Observed
// region, and another clause may occur before. The clause remembers it, also
// for a suspended waiter, which resumes there if resume() is called before
// then. A waiter that is suspended or woken already misses (`misses`) what else
// occurs.
template <typename Waiter>
inline bool clauseOccurred(talos_rt_context *context, Waiter &waiter,
                           talos_rt_computed_wait_record_v1 &wait,
                           uint32_t index, bool misses,
                           ClauseEvaluator evaluator) {
  talos_rt_computed_clause_v1 &clause = computedWaitClauses(wait)[index];
  if (clause.flags & TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT) {
    clause.flags |= TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT_PENDING;
    if (evaluator == ClauseEvaluator::Waiter || waiter.explicitlySuspended ||
        (waiter.signalTriggered && !waiter.postObserved()))
      talos_rt_note_block_event_waiter_unlocked(context,
                                                getLogicalProcess(waiter));
    else
      deferToBlockEvent(context, waiter);
    return false;
  }
  return !misses;
}

// `waiter` resumes from `wait`: it makes none of the evaluations that it owed,
// and does not wait for a block event that is to come.
template <typename Waiter>
inline void resumeFromWait(talos_rt_context *context, Waiter &waiter,
                           talos_rt_computed_wait_record_v1 &wait) {
  if (context->saif)
    talos_rt_saif_wake_unlocked(context, getLogicalProcess(waiter));
  if (isQueuedForBlockEvent(waiter, wait))
    resumeBeforeBlockEvent(waiter);
  if (context->waitersEvaluateObservers)
    forgetOwedEvaluations(wait);
}

// Wakes `waiter`, which waits on `wait`, for the evaluations that it owes (4.5:
// the update schedules its evaluation event). It makes them before a block
// event that it is queued for, as a clause may occur.
template <typename Waiter>
inline void wakeToEvaluate(talos_rt_context *context, Waiter &waiter,
                           talos_rt_computed_wait_record_v1 &wait) {
  const bool queued = isQueuedForBlockEvent(waiter, wait);
  if (waiter.signalTriggered && !queued)
    return;
  if (queued)
    resumeBeforeBlockEvent(waiter);
  wakeWaiter(context, waiter);
}

// `waiter`, which no clause of `wait` has resumed, waits on: for changes, for
// the evaluations that it still owes, or for a block event to come.
template <typename Waiter>
inline void waitOn(talos_rt_context *context, Waiter &waiter,
                   talos_rt_computed_wait_record_v1 &wait) {
  waiter.signalTriggered = false;
  if (waiter.signalLatch) {
    waiter.signalLatch->triggered = false;
    waiter.signalLatch->affected = false;
    waiter.signalLatch->armed = true;
  }
  if (computedWaitOwesEvaluation(wait))
    wakeToEvaluate(context, waiter, wait);
  else if (computedWaitAwaitsBlockEvent(wait))
    deferToBlockEvent(context, waiter);
  else
    removePollCandidate(context, waiter);
}

inline void forgetPendingBlockEvents(talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  for (uint32_t index = 0; clauses && index != wait.clause_count; ++index)
    clauses[index].flags &= ~TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT_PENDING;
}

// resume() resensitizes `waiter`, logical process `logical`, which waits on
// `wait` (IEEE 1800-2023 9.7). Returns whether a clocking block event that is
// still to come in this time step resumes it (14.10), and forgets one that has
// occurred.
template <typename Waiter>
inline bool keepBlockEventAhead(talos_rt_context *context, Waiter &waiter,
                                uint64_t logical,
                                talos_rt_computed_wait_record_v1 &wait) {
  // A wake of a wait that is at or after Observed as a whole is dropped once
  // that region has passed.
  if (!computedWaitNamesBlock(wait))
    return waiter.observedResumption != ObservedResumption::Ordinary &&
           waiter.signalTriggered;
  if (waiter.postObserved()) {
    resumeBeforeBlockEvent(waiter);
    context->postObservedMayRepeat = true;
  }
  if (computedWaitAwaitsBlockEvent(wait) &&
      talos_rt_block_event_ahead_unlocked(context, logical))
    return true;
  forgetPendingBlockEvents(wait);
  return false;
}

// Whether `clause` is the condition of a wait statement that the waiter tests
// when it runs (IEEE 1800-2023 9.4.3). An evaluation that writes is not
// repeated: two waiters whose conditions write what the other one's reads
// would wake each other for ever.
inline bool
testsConditionWhenRun(const talos_rt_execution_descriptor_v1 *execution,
                      const talos_rt_computed_clause_v1 &clause,
                      const talos_rt_computed_observer_v1 &observer) {
  if ((clause.flags & TALOS_RT_COMPUTED_CLAUSE_CONDITION) == 0)
    return false;
  const talos_rt_observer_descriptor_v1 *descriptor =
      talos::process::findObserverDescriptor(execution, observer.code_unit_id);
  return descriptor && (descriptor->flags & TALOS_RT_OBSERVER_READS_ONLY) != 0;
}

// The same for a wait, which has one clause in a wait statement.
inline bool
testsConditionWhenRun(const talos_rt_execution_descriptor_v1 *execution,
                      talos_rt_computed_wait_record_v1 &wait) {
  talos_rt_computed_clause_v1 *clauses = computedWaitClauses(wait);
  auto *observers =
      talos::process::computedWaitSpan<talos_rt_computed_observer_v1>(
          &wait, wait.observers_offset, wait.observer_count);
  return clauses && observers && wait.clause_count == 1 &&
         clauses[0].primary_observer < wait.observer_count &&
         testsConditionWhenRun(execution, clauses[0],
                               observers[clauses[0].primary_observer]);
}

// Reuse the two planes across evaluations in either tier. A nested
// evaluation has its own buffers while the outer one holds the context's.
struct ObserverScratch {
  talos_rt_context *context;
  bool nested = context->observerScratchInUse;
  std::vector<uint64_t> localValue, localUnknown;
  std::vector<uint64_t> &value =
      nested ? localValue : context->observerValueScratch;
  std::vector<uint64_t> &unknown =
      nested ? localUnknown : context->observerUnknownScratch;
  explicit ObserverScratch(talos_rt_context *context) : context(context) {
    context->observerScratchInUse = true;
  }
  ~ObserverScratch() { context->observerScratchInUse = nested; }
};

// IEEE 1800-2023 9.4.2: whether the new value of `clause`'s primary observer
// is an occurrence of the clause, given that the publication triggered an
// event the clause names when `eventTriggered`. Records the value as the
// clause's previous one. A write evaluation reports every NaN written; the
// postponed pass, run once per slot, compares a NaN with the previous slot's
// bits (else the same NaN would report again in every slot).
inline bool computedClauseOccurs(const talos_rt_observer_descriptor_v1 &primary,
                                 talos_rt_computed_wait_record_v1 &wait,
                                 const talos_rt_computed_observer_v1 &binding,
                                 const talos_rt_computed_clause_v1 &clause,
                                 const std::vector<uint64_t> &value,
                                 const std::vector<uint64_t> &unknown,
                                 bool eventTriggered, bool postponed) {
  uint32_t limbs =
      static_cast<uint32_t>((uint64_t{primary.result_width} + 63) / 64);
  auto *previousValue = reinterpret_cast<uint64_t *>(
      reinterpret_cast<uint8_t *>(&wait) + binding.previous_offset);
  auto *previousUnknown = previousValue + limbs;
  bool changed = false;
  auto realChanged = [&](auto previous, auto current, uint64_t bitsMask) {
    if (postponed && std::isnan(previous) && std::isnan(current))
      return ((previousValue[0] ^ value[0]) & bitsMask) != 0;
    return previous != current || (!postponed && std::isnan(current));
  };
  if ((primary.flags & TALOS_RT_OBSERVER_REAL32) != 0) {
    float previous = 0.0f;
    float current = 0.0f;
    std::memcpy(&previous, previousValue, sizeof(previous));
    std::memcpy(&current, value.data(), sizeof(current));
    changed = realChanged(previous, current, UINT64_C(0xffffffff));
  } else if ((primary.flags & TALOS_RT_OBSERVER_REAL64) != 0) {
    double previous = 0.0;
    double current = 0.0;
    std::memcpy(&previous, previousValue, sizeof(previous));
    std::memcpy(&current, value.data(), sizeof(current));
    changed = realChanged(previous, current, ~UINT64_C(0));
  } else {
    for (uint32_t limb = 0; limb != limbs; ++limb)
      changed |= previousValue[limb] != value[limb] ||
                 previousUnknown[limb] != unknown[limb];
  }
  uint32_t observedEdges = transitionEdges(
      (previousValue[0] & 1) != 0, (previousUnknown[0] & 1) != 0,
      (value[0] & 1) != 0, (unknown[0] & 1) != 0);
  for (uint32_t limb = 0; limb != limbs; ++limb) {
    previousValue[limb] = value[limb];
    previousUnknown[limb] = unknown[limb];
  }
  bool levelTrue = (clause.flags & TALOS_RT_COMPUTED_CLAUSE_LEVEL_TRUE) != 0 &&
                   !value.empty() && (value[0] & 1) != 0 &&
                   (unknown.empty() || (unknown[0] & 1) == 0);
  return (eventTriggered &&
          (clause.flags & TALOS_RT_COMPUTED_CLAUSE_EVENT_PRIMARY) != 0) ||
         levelTrue ||
         (clause.edge == TALOS_RT_WAIT_EDGE_CHANGE
              ? changed
              : signalEdgeMatches(clause.edge, observedEdges));
}

// IEEE 1800-2023 9.4.2.3: an iff condition holds when it is true.
inline bool computedConditionHolds(const std::vector<uint64_t> &value,
                                   const std::vector<uint64_t> &unknown) {
  return !value.empty() && (value[0] & 1) != 0 &&
         (unknown.empty() || (unknown[0] & 1) == 0);
}

// IEEE 1800-2023 9.4.2, 9.4.3: an expression that reads an element or the
// size of a dynamic array, queue, or associative array, or a class property,
// depends on the object the variable holds when it is evaluated. Points the
// managed dependencies of observer `observerIndex` of `wait` at the tokens
// its evaluation read, `reads`, and lists a native waiter, `indexed`, under
// exactly the values the wait then watches. Each token keeps a dependency
// that already names it; the others take those whose token the evaluation
// did not read, and a dependency left over watches nothing. The tokens
// beyond the dependencies, which the subroutines the expression calls read,
// go to `extras[observerIndex]`. An observer with no managed dependency, such
// as an iff guard, ignores its reads.
using ComputedWaitExtraReads = std::vector<std::vector<uint64_t>>;

inline bool
watchesManagedValues(const talos_rt_computed_observer_v1 &binding,
                     const talos_rt_computed_dependency_v1 *dependencies) {
  const auto *first = dependencies + binding.dependency_begin;
  return std::any_of(first, first + binding.dependency_count,
                     [](const talos_rt_computed_dependency_v1 &dependency) {
                       return dependency.kind ==
                              TALOS_RT_OBSERVER_DEPENDENCY_MANAGED;
                     });
}

bool rearmManagedObserverDependencies(talos_rt_context *context,
                                      talos_rt_computed_wait_record_v1 &wait,
                                      uint32_t observerIndex,
                                      std::vector<uint64_t> &reads,
                                      ComputedWaitExtraReads &extras,
                                      ScheduledProcess *indexed);

// IEEE 1800-2023 13.5.2: an observer reads its ref arguments' actuals, so
// each evaluation's `reads` keep watching the managed values they name,
// however the observer reads through them. Appends those of the `captures`
// of an observer of `descriptor`.
bool appendArgumentRefReads(talos_rt_context *context,
                            const talos_rt_observer_descriptor_v1 &descriptor,
                            const talos_rt_computed_capture_v1 *captures,
                            uint32_t captureCount,
                            std::vector<uint64_t> &reads);

/// Whether an observer of `descriptor` captures a ref argument.
inline bool
hasArgumentRefCaptures(const talos_rt_observer_descriptor_v1 &descriptor) {
  for (uint32_t index = 0; index != descriptor.capture_count; ++index)
    if (descriptor.capture_abi[index].kind ==
        TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF)
      return true;
  return false;
}

// IEEE 1800-2023 9.4.2: a process evaluates the expressions of a computed
// wait before it makes it, and the subroutines they call report what they read
// (TALOS_RT_OBSERVER_READS_BEGIN). Points the managed dependencies of each of
// the new `wait`'s observers that has any at those reads too, and empties the
// waiter's `extras` from its previous wait first.
bool armComputedWaitReads(talos_rt_context *context,
                          talos_rt_computed_wait_record_v1 &wait,
                          ComputedWaitExtraReads &extras,
                          ScheduledProcess *indexed, uint64_t logical);

// Whether the computed wait watches `token` for observer `observerIndex`
// beyond the dependencies of its record. Each list is sorted.
inline bool watchesExtraRead(const ComputedWaitExtraReads &extras,
                             uint32_t observerIndex, uint64_t token) {
  return observerIndex < extras.size() &&
         std::binary_search(extras[observerIndex].begin(),
                            extras[observerIndex].end(), token);
}

// The event or managed object `handle` changed, which `process`, a waiting
// monitor, depends on. The end of the time slot evaluates the arguments that
// read it.
template <typename Process>
inline void markDueArguments(talos_rt_context *context, Process &process,
                             const talos_rt_computed_wait_record_v1 *wait,
                             uint32_t kind, uint64_t handle) {
  SignalWaitLatch *latch = process.signalLatch.get();
  if (!latch || !latch->dueArguments || !wait)
    return;
  const auto *observers =
      talos::process::computedWaitSpan<talos_rt_computed_observer_v1>(
          wait, wait->observers_offset, wait->observer_count);
  const auto *dependencies =
      talos::process::computedWaitSpan<talos_rt_computed_dependency_v1>(
          wait, wait->dependencies_offset, wait->dependency_count);
  if (!observers || !dependencies)
    return;
  for (uint32_t index = 0; index != wait->observer_count; ++index) {
    const auto *first = dependencies + observers[index].dependency_begin;
    if ((kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
         watchesExtraRead(process.computedExtraReads, index, handle)) ||
        std::any_of(first, first + observers[index].dependency_count,
                    [&](const talos_rt_computed_dependency_v1 &dependency) {
                      return dependency.kind == kind &&
                             dependency.stable_id == handle;
                    })) {
      latch->dueArguments->set(index);
      latch->dueArguments->objects.set(index);
    }
  }
  if (latch->dueArguments->any())
    context->slotWatches.pending |= kMonitorPendingDue;
}

// `scheduled` begins the computed wait `wait` in a time step in which the
// clocking event of a clocking block clause has occurred, and the block event
// is still to come.
template <typename Scheduled>
void awaitBlockEventFromBegin(talos_rt_context *context, Scheduled &scheduled,
                              talos_rt_computed_wait_record_v1 &wait) {
  if (computedWaitAwaitsBlockEvent(wait))
    deferToBlockEvent(context, scheduled);
}

} // namespace talos::runtime

#endif // TALOS_RUNTIME_LIB_COMPUTEDWAITS_H
