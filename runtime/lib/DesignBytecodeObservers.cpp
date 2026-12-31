//===- DesignBytecodeObservers.cpp - Computed observer scheduling --------===//

#include "ComputedWaits.h"
#include "DesignBytecodeNets.h"
#include "MonitorWaits.h"
#include "ProcessObservers.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SlotConvergence.h"
#include "VPIValueChange.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <new>
#include <vector>

ScheduledDesignTask *findDesignTask(talos_rt_context *context, uint64_t id) {
  if (context->activeDesignTask && context->activeDesignTask->id == id)
    return context->activeDesignTask;
  if (auto indexed = context->scheduledDesignTaskIndices.find(id);
      indexed != context->scheduledDesignTaskIndices.end() &&
      indexed->second < context->scheduledDesignTasks.size()) {
    ScheduledDesignTask &task = context->scheduledDesignTasks[indexed->second];
    if (task.id == id)
      return &task;
  }
  for (ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (task.id == id)
      return &task;
  return nullptr;
}

namespace {

using namespace talos::designbytecode;
using namespace talos::process;
using namespace talos::runtime;

constexpr uint32_t kMaximumObserverDepth = 256;

} // namespace

talos_rt_computed_wait_record_v1 *
currentComputedWait(ScheduledDesignTask &task) {
  if (task.terminated || !task.started ||
      task.suspendKind != TALOS_RT_SUSPEND_OBSERVER ||
      task.waitSize < sizeof(talos_rt_computed_wait_record_v1) ||
      task.waitOffset > task.scratchOffset ||
      task.waitSize > task.scratchOffset - task.waitOffset)
    return nullptr;
  auto *wait = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
      task.frame.data() + task.waitOffset);
  return wait->version == TALOS_RT_VERSION &&
                 wait->kind == TALOS_RT_SUSPEND_OBSERVER &&
                 wait->total_size <= task.waitSize
             ? wait
             : nullptr;
}

namespace {

// With `outKilled`, an evaluation that kills the waiter or an ancestor of it
// (9.7) sets it and returns false, leaving the scheduler status alone.
bool evaluateBoundObserver(talos_rt_context *context, uint64_t taskID,
                           uint64_t codeUnitID,
                           const talos_rt_computed_capture_v1 *captures,
                           uint32_t captureCount, uint64_t *value,
                           uint64_t *unknown, uint32_t limbCapacity,
                           bool *outKilled = nullptr,
                           std::vector<uint64_t> *managedReads = nullptr) {
  ScheduledDesignTask *task = findDesignTask(context, taskID);
  if (!task || (!captures && captureCount != 0) || !value || !unknown)
    return false;
  const talos_rt_observer_descriptor_v1 *descriptor =
      findObserverDescriptor(context->execution, codeUnitID);
  if (!descriptor || descriptor->capture_count != captureCount ||
      descriptor->bytecode_function == TALOS_RT_OBSERVER_NO_BYTECODE)
    return false;
  if (context->observerDepth >= kMaximumObserverDepth) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  uint32_t limbs =
      static_cast<uint32_t>((uint64_t{descriptor->result_width} + 63) / 64);
  if (limbs == 0 || limbs > limbCapacity)
    return false;
  std::fill(value, value + limbs, 0);
  std::fill(unknown, unknown + limbs, 0);

  constexpr uint32_t kInlineCaptures = 4;
  std::array<talos_rt_computed_capture_v1, kInlineCaptures> inlineCaptures{};
  std::vector<talos_rt_computed_capture_v1> spilledCaptures;
  talos_rt_computed_capture_v1 *copiedCaptures = inlineCaptures.data();
  if (captureCount > kInlineCaptures) {
    spilledCaptures.resize(captureCount);
    copiedCaptures = spilledCaptures.data();
  }
  std::copy(captures, captures + captureCount, copiedCaptures);

  std::array<uint64_t, kInlineCaptures> inlineRetainedCaptures{};
  std::vector<uint64_t> spilledRetainedCaptures;
  uint64_t *retainedCaptures = inlineRetainedCaptures.data();
  if (captureCount > kInlineCaptures) {
    spilledRetainedCaptures.resize(captureCount);
    retainedCaptures = spilledRetainedCaptures.data();
  }
  uint32_t retainedCaptureCount = 0;
  talos_rt_status status = TALOS_RT_OK;
  for (uint32_t index = 0; index != captureCount; ++index) {
    uint32_t kind = descriptor->capture_abi[index].kind;
    uint64_t retained = 0;
    if (kind == TALOS_RT_OBSERVER_CAPTURE_STORAGE)
      retained = copiedCaptures[index].stable_id;
    else if (kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF &&
             copiedCaptures[index].payload1 == 0)
      retained = copiedCaptures[index].payload0;
    else
      continue;
    status = talos_rt_v1_native_state_retain(context, retained);
    if (status != TALOS_RT_OK)
      break;
    retainedCaptures[retainedCaptureCount++] = retained;
  }
  if (status != TALOS_RT_OK) {
    while (retainedCaptureCount != 0)
      (void)talos_rt_v1_native_state_release(
          context, retainedCaptures[--retainedCaptureCount], 0);
    context->schedulerStatus = status;
    return false;
  }

  talos_rt_process_instance_v1 *producer = context->activeNativeProcess;
  uint64_t producerToken = context->activeLogicalProcessToken;
  uint64_t producerParent = context->activeLogicalProcessParent;
  uint64_t producerTask = context->activeDesignTaskID;
  bool producerWaitOrderFailed = context->activeWaitOrderFailed;
  bool producerExecuting = context->designTaskExecuting;
  std::vector<uint64_t> producerControls = std::move(context->activeControls);
  std::vector<uint64_t> waiterControls = task->controls;
  // A disable may move the waiter out of its wait, rewriting its controls
  // (9.6.2); its evaluation's controls then no longer describe it.
  uint32_t waitKind = task->suspendKind;
  uint64_t waitOffset = task->waitOffset;
  context->activeNativeProcess = nullptr;
  context->activeLogicalProcessToken = taskID;
  context->activeLogicalProcessParent = task->parent;
  context->activeDesignTaskID = taskID;
  context->activeWaitOrderFailed = false;
  context->designTaskExecuting = true;
  context->activeControls = std::move(waiterControls);
  ++context->observerDepth;
  size_t producerControlBase = context->observerControlBase;
  uint32_t producerControlBaseDepth = context->observerControlBaseDepth;
  context->observerControlBase = context->activeControls.size();
  context->observerControlBaseDepth = context->observerDepth;
  std::vector<uint64_t> *producerManagedReads = context->observerManagedReads;
  context->observerManagedReads = managedReads;
  ObserverPublications publications(context);
  {
    ContextCallbackUnlock unlock(context);
    status = talos_rt_execute_design_observer(
        *context->execution, context, descriptor->bytecode_function,
        copiedCaptures, captureCount, value, unknown, limbs);
  }
  --context->observerDepth;
  context->observerControlBase = producerControlBase;
  context->observerControlBaseDepth = producerControlBaseDepth;
  context->observerManagedReads = producerManagedReads;
  waiterControls = std::move(context->activeControls);
  if (ScheduledDesignTask *updated = findDesignTask(context, taskID);
      updated && !updated->terminated && updated->suspendKind == waitKind &&
      updated->waitOffset == waitOffset)
    updated->controls = std::move(waiterControls);
  context->activeControls = std::move(producerControls);
  context->activeNativeProcess = producer;
  context->activeLogicalProcessToken = producerToken;
  context->activeLogicalProcessParent = producerParent;
  context->activeDesignTaskID = producerTask;
  context->activeWaitOrderFailed = producerWaitOrderFailed;
  context->designTaskExecuting = producerExecuting;
  while (retainedCaptureCount != 0) {
    talos_rt_status releaseStatus = talos_rt_v1_native_state_release(
        context, retainedCaptures[--retainedCaptureCount], 0);
    if (status == TALOS_RT_OK && releaseStatus != TALOS_RT_OK)
      status = releaseStatus;
  }
  if (!publications.deliver())
    return false;
  if (status == TALOS_RT_PROCESS_KILLED_CURRENT && outKilled) {
    *outKilled = true;
    return false;
  }
  if (status != TALOS_RT_OK) {
    context->schedulerStatus = status;
    return false;
  }
  if (descriptor->result_width % 64 != 0) {
    uint64_t mask = (uint64_t{1} << (descriptor->result_width % 64)) - 1;
    value[limbs - 1] &= mask;
    unknown[limbs - 1] &= mask;
  }
  if ((descriptor->flags & TALOS_RT_OBSERVER_FOUR_STATE) == 0)
    std::fill(unknown, unknown + limbs, 0);
  return true;
}

bool evaluateObserver(talos_rt_context *context, uint64_t taskID,
                      uint32_t observerIndex, std::vector<uint64_t> &value,
                      std::vector<uint64_t> &unknown, bool *outKilled = nullptr,
                      MonitorWaiter::Sample *sample = nullptr) {
  ScheduledDesignTask *task = findDesignTask(context, taskID);
  talos_rt_computed_wait_record_v1 *wait =
      task ? currentComputedWait(*task) : nullptr;
  if (!task || !wait || observerIndex >= wait->observer_count)
    return false;
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      wait, wait->observers_offset, wait->observer_count);
  auto *captures = computedWaitSpan<talos_rt_computed_capture_v1>(
      wait, wait->captures_offset, wait->capture_count);
  if (!observers || !captures)
    return false;
  talos_rt_computed_observer_v1 binding = observers[observerIndex];
  if (binding.capture_begin > wait->capture_count ||
      binding.capture_count > wait->capture_count - binding.capture_begin)
    return false;
  const talos_rt_observer_descriptor_v1 *descriptor =
      findObserverDescriptor(context->execution, binding.code_unit_id);
  if (!descriptor)
    return false;
  // Not in a run of the waiter itself, which its caller has counted.
  if (!outKilled && (descriptor->flags & TALOS_RT_OBSERVER_READS_ONLY) == 0 &&
      talos_rt_count_evaluation_unlocked(context, task->slotRuns) !=
          TALOS_RT_OK)
    return false;
  uint32_t limbs =
      static_cast<uint32_t>((uint64_t{descriptor->result_width} + 63) / 64);
  value.assign(limbs, 0);
  unknown.assign(limbs, 0);
  // A monitor keeps the reads with the value it will display. Even
  // an empty list matters when it stopped reading an object.
  std::vector<uint64_t> localReads;
  auto &reads = sample ? sample->reads : localReads;
  if (!evaluateBoundObserver(context, taskID, binding.code_unit_id,
                             captures + binding.capture_begin,
                             binding.capture_count, value.data(),
                             unknown.data(), limbs, outKilled, &reads))
    return false;
  if (reads.empty() && !sample && !hasArgumentRefCaptures(*descriptor))
    return true;
  // The evaluation may have ended the waiter or moved it out of this wait.
  ScheduledDesignTask *waiter = findDesignTask(context, taskID);
  if (!waiter || currentComputedWait(*waiter) != wait)
    return true;
  if (!appendArgumentRefReads(context, *descriptor,
                              captures + binding.capture_begin,
                              binding.capture_count, reads))
    return false;
  if (reads.empty() && !sample)
    return true;
  return rearmManagedObserverDependencies(context, *wait, observerIndex, reads,
                                          waiter->computedExtraReads, nullptr);
}

// IEEE 1800-2023 9.4.2: before the waiter `taskID` waits on, it reads the
// clauses its own evaluations made stale as their previous values, with no
// occurrence. Marks these reads make are dropped. `satisfied` reports whether
// the condition of a wait statement among them is true, `killed` whether a read
// killed the waiter.
bool resampleStaleClauses(talos_rt_context *context, uint64_t taskID,
                          bool *satisfied = nullptr, bool *killed = nullptr) {
  std::vector<uint64_t> value, unknown;
  ScheduledDesignTask *task = findDesignTask(context, taskID);
  talos_rt_computed_wait_record_v1 *wait =
      task ? currentComputedWait(*task) : nullptr;
  for (uint32_t clauseIndex = 0; wait && clauseIndex != wait->clause_count;
       ++clauseIndex) {
    talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait);
    auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
        wait, wait->observers_offset, wait->observer_count);
    if (!clauses || !observers)
      return false;
    if (!(clauses[clauseIndex].flags & kComputedClauseStale))
      continue;
    clauses[clauseIndex].flags &= ~kComputedClauseStale;
    talos_rt_computed_clause_v1 clause = clauses[clauseIndex];
    talos_rt_computed_observer_v1 primary = observers[clause.primary_observer];
    EvaluatingComputedClause mark(context, taskID, clauseIndex);
    if (!mark || !evaluateObserver(context, taskID, clause.primary_observer,
                                   value, unknown, killed))
      return killed && *killed;
    task = findDesignTask(context, taskID);
    wait = task ? currentComputedWait(*task) : nullptr;
    if (!wait)
      return true;
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(context->execution, primary.code_unit_id);
    if (!descriptor)
      return false;
    (void)computedClauseOccurs(*descriptor, *wait, primary, clause, value,
                               unknown, /*eventTriggered=*/false,
                               /*postponed=*/false);
    if (satisfied && (clause.flags & TALOS_RT_COMPUTED_CLAUSE_CONDITION) != 0 &&
        computedConditionHolds(value, unknown))
      *satisfied = true;
  }
  if (talos_rt_computed_clause_v1 *clauses =
          wait ? computedWaitClauses(*wait) : nullptr)
    for (uint32_t index = 0; index != wait->clause_count; ++index)
      clauses[index].flags &= ~kComputedClauseStale;
  return true;
}

// Whether `task` was woken only to make the evaluations its computed wait
// owes: it still waits, and a publication may still resume it.
bool owesComputedEvaluation(talos_rt_context *context,
                            ScheduledDesignTask &task) {
  if (!context->waitersEvaluateObservers)
    return false;
  talos_rt_computed_wait_record_v1 *wait = currentComputedWait(task);
  return wait && computedWaitOwesEvaluation(*wait);
}

// Whether a publication may still change when woken `task` resumes.
bool stillObserves(talos_rt_context *context, ScheduledDesignTask &task) {
  if (owesComputedEvaluation(context, task))
    return true;
  // The clocking event of a clocking block clause may still occur.
  talos_rt_computed_wait_record_v1 *wait = currentComputedWait(task);
  return wait && computedWaitNamesBlock(*wait);
}

} // namespace

void talos_rt_carry_cancellers_to_finals_unlocked(
    talos_rt_context *context) noexcept {
  for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
    if (!task.prioritySignal || !task.signalTriggered || task.phase != 0)
      continue;
    talos_rt_computed_wait_record_v1 *wait = currentComputedWait(task);
    if (!wait || !computedWaitCancelsAttempts(*wait))
      continue;
    task.phase = 1;
    task.urgent = true;
  }
}

bool talos_rt_evaluate_design_clock_condition_unlocked(
    talos_rt_context *context, uint64_t taskID, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t &value, uint64_t &unknown) {
  uint64_t values = 0;
  uint64_t unknowns = 0;
  if (!evaluateBoundObserver(context, taskID, codeUnitID, captures,
                             captureCount, &values, &unknowns, 1))
    return false;
  value = values & 1;
  unknown = unknowns & 1;
  return true;
}

bool talos_rt_evaluate_design_bound_observer_unlocked(
    talos_rt_context *context, uint64_t taskID, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCapacity) {
  return evaluateBoundObserver(context, taskID, codeUnitID, captures,
                               captureCount, value, unknown, limbCapacity);
}

bool talos_rt_resensitize_design_computed_wait_unlocked(
    talos_rt_context *context, uint64_t taskID) {
  ScheduledDesignTask *task = findDesignTask(context, taskID);
  talos_rt_computed_wait_record_v1 *wait =
      task ? currentComputedWait(*task) : nullptr;
  if (!wait)
    return true;
  bool blockEventAhead = keepBlockEventAhead(context, *task, taskID, *wait);
  task->signalTriggered = false;
  if (task->signalLatch) {
    task->signalLatch->triggered = false;
    task->signalLatch->affected = false;
    task->signalLatch->armed = true;
  }
  forgetOwedEvaluations(*wait);
  // It tests the condition of its wait statement when it runs (9.4.3, 9.7).
  if (testsConditionWhenRun(context->execution, *wait)) {
    computedWaitClauses(*wait)[0].flags |= kComputedClauseOwesPrimary;
    task->signalTriggered = true;
    context->prioritySignalPending |= task->prioritySignal;
    return true;
  }
  if (talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait))
    for (uint32_t index = 0; index != wait->clause_count; ++index)
      clauses[index].flags |= kComputedClauseStale;
  bool satisfied = false, killed = false;
  if (!resampleStaleClauses(context, taskID, &satisfied, &killed))
    return false;
  if (killed)
    return true;
  task = findDesignTask(context, taskID);
  if (task && currentComputedWait(*task) == wait) {
    if (satisfied) {
      resumeFromWait(context, *task, *wait);
      wakeWaiter(context, *task);
      return true;
    }
    if (!blockEventAhead)
      return true;
    if (computedWaitNamesBlock(*wait))
      deferToBlockEvent(context, *task);
    else
      wakeWaiter(context, *task);
    if (context->saif)
      talos_rt_saif_wake_unlocked(context, getLogicalProcess(*task));
  }
  return true;
}

talos_rt_status talos_rt_retest_design_computed_wait_unlocked(
    talos_rt_context *context, uint64_t taskID, ComputedWaitRetest &result) {
  result = ComputedWaitRetest::Resume;
  ScheduledDesignTask *task = findDesignTask(context, taskID);
  talos_rt_computed_wait_record_v1 *wait =
      task ? currentComputedWait(*task) : nullptr;
  if (!wait || !computedWaitOwesEvaluation(*wait))
    return TALOS_RT_OK;
  result = ComputedWaitRetest::Wait;
  // A clocking block event that it waits for, if the Observed region has
  // passed: a program evaluates after that.
  const bool blockEventOccurred =
      computedWaitAwaitsBlockEvent(*wait) &&
      !talos_rt_block_event_ahead_unlocked(context, taskID);
  // Take the evaluations it owes out of the record.
  std::vector<uint32_t> owedEvaluations(wait->clause_count);
  if (talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait))
    for (uint32_t index = 0; index != wait->clause_count; ++index) {
      owedEvaluations[index] = clauses[index].flags & kComputedClauseOwed;
      clauses[index].flags &= ~kComputedClauseOwed;
    }
  const bool postponed = task->homeRegion == TALOS_RT_REGION_POSTPONED;
  // It runs as itself: in its program and regions (24.7, 4.4.2.6).
  struct ActiveScope {
    talos_rt_context *context;
    uint64_t programOwner;
    uint32_t homeRegion, execRegion;
    ~ActiveScope() {
      context->activeProgramOwner = programOwner;
      context->activeHomeRegion = homeRegion;
      context->activeExecRegion = execRegion;
    }
  } activeScope{context, context->activeProgramOwner, context->activeHomeRegion,
                context->activeExecRegion};
  context->activeProgramOwner = task->programOwner;
  context->activeHomeRegion = task->homeRegion;
  context->activeExecRegion = task->queuedRegion;
  std::vector<uint64_t> value, unknown;
  const uint64_t staleMarks = context->computedStaleMarks;
  // Evaluates one owed observer of `clauseIndex` as the waiter; false when it
  // ended or moved the waiter, killed it (a kill need not return its status:
  // $exit kills every process of the program and goes on), or failed.
  bool killed = false, failed = false;
  auto evaluate = [&](uint32_t clauseIndex, uint32_t observer) {
    EvaluatingComputedClause mark(context, taskID, clauseIndex);
    if (!mark ||
        !evaluateObserver(context, taskID, observer, value, unknown, &killed)) {
      failed = !killed;
      return false;
    }
    task = findDesignTask(context, taskID);
    wait = task ? currentComputedWait(*task) : nullptr;
    killed = context->killedDesignTasks.count(taskID) != 0;
    return wait && !killed;
  };
  for (uint32_t clauseIndex = 0; clauseIndex != wait->clause_count;
       ++clauseIndex) {
    talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait);
    auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
        wait, wait->observers_offset, wait->observer_count);
    if (!clauses || !observers)
      return TALOS_RT_INVALID_FRAME;
    talos_rt_computed_clause_v1 clause = clauses[clauseIndex];
    uint32_t owed = owedEvaluations[clauseIndex];
    if (!owed)
      continue;
    bool occurrence = true;
    if (owed & kComputedClauseOwesPrimary) {
      if (!evaluate(clauseIndex, clause.primary_observer))
        break;
      const talos_rt_computed_observer_v1 &primary =
          observers[clause.primary_observer];
      const talos_rt_observer_descriptor_v1 *descriptor =
          findObserverDescriptor(context->execution, primary.code_unit_id);
      if (!descriptor)
        return TALOS_RT_INVALID_FRAME;
      occurrence = computedClauseOccurs(
          *descriptor, *wait, primary, clause, value, unknown,
          (owed & kComputedClauseOwesEvent) != 0, /*postponed=*/postponed);
      if (testsConditionWhenRun(context->execution, clause, primary))
        occurrence = computedConditionHolds(value, unknown);
      if (context->computedStaleMarks != staleMarks)
        computedWaitClauses(*wait)[clauseIndex].flags &= ~kComputedClauseStale;
    }
    if (occurrence &&
        clause.condition_observer != TALOS_RT_OBSERVER_CONDITION_NONE) {
      if (!evaluate(clauseIndex, clause.condition_observer))
        break;
      occurrence = computedConditionHolds(value, unknown);
    }
    if (occurrence &&
        clauseOccurred(context, *task, *wait, clauseIndex,
                       /*misses=*/false, ClauseEvaluator::Waiter)) {
      result = ComputedWaitRetest::Resume;
      break;
    }
  }
  if (!failed && !killed && blockEventOccurred)
    result = ComputedWaitRetest::Resume;
  if (failed)
    return context->schedulerStatus != TALOS_RT_OK ? context->schedulerStatus
                                                   : TALOS_RT_INVALID_FRAME;
  // A kill that preserved the running waiter ends it through the dispatch,
  // also after a disable moved it; a disable that ended or only moved it left
  // it to the scheduler (9.6.2, 9.7).
  task = findDesignTask(context, taskID);
  if (task && !task->terminated &&
      (killed || context->killedDesignTasks.count(taskID) != 0)) {
    result = ComputedWaitRetest::Killed;
    return TALOS_RT_OK;
  }
  wait = task ? currentComputedWait(*task) : nullptr;
  if (!wait) {
    result = ComputedWaitRetest::Moved;
    return TALOS_RT_OK;
  }
  if (result == ComputedWaitRetest::Resume) {
    resumeFromWait(context, *task, *wait);
    return TALOS_RT_OK;
  }
  // It waits again at the same event control, for writes after its own.
  if (context->computedStaleMarks != staleMarks) {
    if (!resampleStaleClauses(context, taskID))
      return context->schedulerStatus != TALOS_RT_OK ? context->schedulerStatus
                                                     : TALOS_RT_INVALID_FRAME;
    task = findDesignTask(context, taskID);
    if (!task || !currentComputedWait(*task)) {
      result = ComputedWaitRetest::Moved;
      return TALOS_RT_OK;
    }
  }
  waitOn(context, *task, *currentComputedWait(*task));
  return context->schedulerStatus;
}

static bool evaluateDesignComputedWaiters(talos_rt_context *context,
                                          uint32_t dependencyKind,
                                          uint64_t publishedHandle,
                                          uint64_t publishedWidth,
                                          const std::vector<uint64_t> *due) {
  if (!context || context->schedulerStatus != TALOS_RT_OK)
    return context != nullptr;
  if (!context->execution)
    return true;
  // Signal publications have already collected their affected observers.
  // An empty queue also contains no VPI fence marker, so there is no work.
  if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL &&
      context->pendingDesignComputedWaiters.empty())
    return true;

  const bool postponed = dependencyKind == kPostponedEvaluation;
  std::vector<uint64_t> taskIDs;
  if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
    taskIDs.swap(context->pendingDesignComputedWaiters);
  else if (!postponed) {
    for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated || !task.started ||
          task.suspendKind != TALOS_RT_SUSPEND_OBSERVER ||
          (task.signalTriggered && !stillObserves(context, task)))
        continue;
      // Mark a waiting monitor in place. Only a waiter that can run
      // during this publication needs a stable ID in the work list.
      if (task.postponedObserverWait &&
          context->evaluatingComputedWaits.empty()) {
        auto *wait = currentComputedWait(task);
        if (wait && (dependencyKind != TALOS_RT_OBSERVER_DEPENDENCY_MANAGED ||
                     !ignoresOwnUpdate(*context, *wait, task.id)))
          markDueArguments(context, task, wait, dependencyKind,
                           publishedHandle);
      } else {
        taskIDs.push_back(task.id);
      }
    }
  }
  bool valueChangesPending = false;
  const bool deferring = context->waitersEvaluateObservers;
  for (uint64_t taskID : postponed ? *due : taskIDs) {
    // Zero is an observer-fence marker, never a design task. VPI captures
    // during the subscription walk; clients run only after every native and
    // design expression observer has sampled this publication.
    if (!taskID) {
      valueChangesPending = true;
      continue;
    }
    ScheduledDesignTask *task = findDesignTask(context, taskID);
    talos_rt_computed_wait_record_v1 *wait =
        task ? currentComputedWait(*task) : nullptr;
    // A waiter evaluating one of its clauses is not waiting (ComputedWaits.h).
    const bool evaluating = !context->evaluatingComputedWaits.empty() &&
                            isEvaluatingComputedWait(context, taskID);
    if (!task || !wait ||
        (!evaluating && task->signalTriggered &&
         !stillObserves(context, *task)) ||
        (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
         (ignoresOwnUpdate(*context, *wait, taskID) ||
          (talos_rt_publishes_strobed_coverage(*context, publishedHandle) &&
           task->homeRegion != TALOS_RT_REGION_POSTPONED))))
      continue;
    auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
        wait, wait->observers_offset, wait->observer_count);
    auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
        wait, wait->dependencies_offset, wait->dependency_count);
    auto *clauses = computedWaitSpan<talos_rt_computed_clause_v1>(
        wait, wait->clauses_offset, wait->clause_count);
    if (!observers || !dependencies || !clauses)
      return false;
    auto *sample =
        postponed ? talos_rt_monitor_waiter_unlocked(context, taskID) : nullptr;
    auto primaryAffected = [&](uint32_t observerIndex) {
      const talos_rt_computed_observer_v1 &primary = observers[observerIndex];
      // Also what the subroutines its expression calls read (9.4.2).
      if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
          watchesExtraRead(task->computedExtraReads, observerIndex,
                           publishedHandle))
        return true;
      if (postponed)
        return sample && sample->dueArguments.test(observerIndex);
      for (uint32_t dependencyIndex = 0;
           dependencyIndex != primary.dependency_count; ++dependencyIndex) {
        const talos_rt_computed_dependency_v1 &dependency =
            dependencies[primary.dependency_begin + dependencyIndex];
        if (dependency.kind != dependencyKind)
          continue;
        if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT ||
                    dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED
                ? dependency.stable_id == publishedHandle
                : rangesOverlap(dependency.stable_id, dependency.width,
                                publishedHandle, publishedWidth))
          return true;
      }
      return false;
    };
    if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL) {
      bool affected = false;
      for (uint32_t clauseIndex = 0; clauseIndex != wait->clause_count;
           ++clauseIndex) {
        if (primaryAffected(clauses[clauseIndex].primary_observer)) {
          affected = true;
          break;
        }
      }
      if (!affected) {
        TALOS_RT_TRY {
          context->pendingDesignComputedWaiters.push_back(taskID);
        }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
          return false;
        }
        continue;
      }
      if (task->signalLatch)
        task->signalLatch->affected = false;
    }
    // IEEE 1800-2023 4.5, 9.4.3: the waiter evaluates a condition of a wait
    // statement that writes nothing (testsConditionWhenRun), and an observer
    // that may control a process, when it runs. Record the evaluation it owes.
    auto deferred = [&](uint32_t clauseIndex, uint32_t observer) {
      return deferring &&
             (testsConditionWhenRun(context->execution, clauses[clauseIndex],
                                    observers[observer]) ||
              observerControlsProcesses(context->execution,
                                        observers[observer].code_unit_id));
    };
    // IEEE 1800-2023 9.4.2: the write comes from an evaluation of the
    // waiter's own clause. It is no occurrence; the other clauses it reaches
    // are read again before the waiter waits on (kComputedClauseStale).
    if (evaluating) {
      if (task->signalLatch)
        task->signalLatch->affected = false;
      for (uint32_t clauseIndex = 0; clauseIndex != wait->clause_count;
           ++clauseIndex)
        if (primaryAffected(clauses[clauseIndex].primary_observer) &&
            !deferred(clauseIndex, clauses[clauseIndex].primary_observer) &&
            !isEvaluatingComputedClause(context, taskID, clauseIndex)) {
          clauses[clauseIndex].flags |= kComputedClauseStale;
          ++context->computedStaleMarks;
        }
      continue;
    }
    // IEEE 1800-2023 4.4.2.9, 21.2.3: the end of the time slot evaluates the
    // arguments of a monitor that read what changed (MonitorWaits.cpp).
    if (!postponed && task->postponedObserverWait) {
      SignalWaitLatch *latch = task->signalLatch.get();
      for (uint32_t index = 0;
           latch && latch->dueArguments && index != wait->clause_count; ++index)
        if (primaryAffected(clauses[index].primary_observer)) {
          const uint32_t argument = clauses[index].primary_observer;
          latch->dueArguments->set(argument);
          if (dependencyKind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
            latch->dueArguments->objects.set(argument);
          context->slotWatches.pending |= kMonitorPendingDue;
        }
      continue;
    }
    const uint64_t staleMarks = context->computedStaleMarks;
    bool resumed = false;
    bool owes = false;
    const bool onlyNotesBlockEvents =
        task->explicitlySuspended || isWokenToResume(*task, *wait);
    const bool missesOccurrences =
        onlyNotesBlockEvents && computedWaitNamesBlock(*wait);
    auto owe = [&](uint32_t clauseIndex, uint32_t evaluation) {
      if (talos_rt_computed_clause_v1 *current = computedWaitClauses(*wait))
        current[clauseIndex].flags |= evaluation;
      owes = true;
    };
    // A woken waiter may owe evaluations and wait for more publications.
    auto stopped = [&] {
      task = findDesignTask(context, taskID);
      wait = task ? currentComputedWait(*task) : nullptr;
      return !task || task->terminated || !wait ||
             (task->signalTriggered && !stillObserves(context, *task));
    };
    for (uint32_t clauseIndex = 0; clauseIndex != wait->clause_count;
         ++clauseIndex) {
      talos_rt_computed_clause_v1 clause = clauses[clauseIndex];
      talos_rt_computed_observer_v1 primary =
          observers[clause.primary_observer];
      if (!primaryAffected(clause.primary_observer))
        continue;
      // Nothing that happens before a woken waiter runs changes that it
      // resumes. suspend() desensitizes a waiter to its event expression and
      // wait condition, which resume() evaluates (IEEE 1800-2023 9.7).
      if (onlyNotesBlockEvents &&
          (clause.flags & TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT) == 0)
        continue;
      bool eventTriggered =
          dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT;
      if (deferred(clauseIndex, clause.primary_observer)) {
        owe(clauseIndex, kComputedClauseOwesPrimary |
                             (eventTriggered ? kComputedClauseOwesEvent : 0));
        continue;
      }

      ObserverScratch scratch(context);
      auto &value = scratch.value;
      auto &unknown = scratch.unknown;
      auto *argument =
          sample ? &sample->samples[clause.primary_observer] : nullptr;
      EvaluatingComputedClause mark(context, taskID, clauseIndex);
      if (!mark ||
          !evaluateObserver(
              context, taskID, clause.primary_observer, value, unknown, nullptr,
              argument && watchesManagedValues(primary, dependencies)
                  ? argument
                  : nullptr))
        return false;
      if (stopped())
        break;
      const talos_rt_observer_descriptor_v1 *descriptor =
          findObserverDescriptor(context->execution, primary.code_unit_id);
      if (!descriptor)
        return false;
      if (argument) {
        argument->word = value.front();
        argument->ready = true;
      }
      bool occurrence =
          computedClauseOccurs(*descriptor, *wait, primary, clause, value,
                               unknown, eventTriggered, postponed);
      // It holds a value read after the writes that made it stale.
      if (context->computedStaleMarks != staleMarks)
        computedWaitClauses(*wait)[clauseIndex].flags &= ~kComputedClauseStale;
      if (!occurrence)
        continue;
      if (clause.condition_observer != TALOS_RT_OBSERVER_CONDITION_NONE) {
        if (deferred(clauseIndex, clause.condition_observer)) {
          owe(clauseIndex, kComputedClauseOwesCondition);
          continue;
        }
        if (!evaluateObserver(context, taskID, clause.condition_observer, value,
                              unknown))
          return false;
        if (stopped())
          break;
        occurrence = computedConditionHolds(value, unknown);
      }
      if (occurrence &&
          clauseOccurred(context, *task, *wait, clauseIndex, missesOccurrences,
                         ClauseEvaluator::Change)) {
        resumeFromWait(context, *task, *wait);
        wakeWaiter(context, *task);
        owes = false;
        resumed = true;
        break;
      }
    }
    if (owes && !missesOccurrences)
      if (ScheduledDesignTask *updated = findDesignTask(context, taskID);
          updated && !updated->terminated)
        if (talos_rt_computed_wait_record_v1 *record =
                currentComputedWait(*updated)) {
          wakeToEvaluate(context, *updated, *record);
        }
    if (!resumed && context->computedStaleMarks != staleMarks &&
        !resampleStaleClauses(context, taskID))
      return false;
  }
  if (valueChangesPending) {
    // Preserve the marker vector's allocation across publications, including
    // callback-induced writes that append a new marker during delivery.
    if (context->pendingDesignComputedWaiters.empty()) {
      taskIDs.clear();
      taskIDs.swap(context->pendingDesignComputedWaiters);
    }
    if (!talos_rt_vpi_deliver_changes_unlocked(context))
      return false;
  }
  return context->schedulerStatus == TALOS_RT_OK;
}

bool talos_rt_evaluate_design_observers_unlocked(talos_rt_context *context,
                                                 uint32_t dependencyKind,
                                                 uint64_t publishedHandle,
                                                 uint64_t publishedWidth) {
  return evaluateDesignComputedWaiters(context, dependencyKind, publishedHandle,
                                       publishedWidth, nullptr);
}

bool talos_rt_evaluate_postponed_design_tasks_unlocked(
    talos_rt_context *context, const std::vector<uint64_t> &tokens) {
  return evaluateDesignComputedWaiters(context, kPostponedEvaluation, 0, 0,
                                       &tokens);
}
