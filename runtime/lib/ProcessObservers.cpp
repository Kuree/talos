//===- ProcessObservers.cpp - Native computed observers -----------------===//

#include "ProcessObservers.h"
#include "ComputedWaits.h"
#include "MonitorWaits.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "SlotConvergence.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <new>
#include <utility>
#include <vector>

using namespace talos::process;
using namespace talos::runtime;

namespace {

constexpr uint32_t kMaximumObserverDepth = 256;
} // namespace

talos_rt_computed_wait_record_v1 *computedWait(ScheduledProcess &process) {
  if (process.suspendKind != TALOS_RT_SUSPEND_OBSERVER || !process.instance ||
      !process.instance->frame ||
      process.waitSize < sizeof(talos_rt_computed_wait_record_v1) ||
      process.waitOffset > process.instance->frame_size ||
      process.waitSize > process.instance->frame_size - process.waitOffset)
    return nullptr;
  auto *wait = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
      static_cast<uint8_t *>(process.instance->frame) + process.waitOffset);
  return wait->version == TALOS_RT_VERSION &&
                 wait->kind == TALOS_RT_SUSPEND_OBSERVER &&
                 wait->total_size <= process.waitSize
             ? wait
             : nullptr;
}

namespace {

// With `outKilled`, an evaluation that kills the waiter or an ancestor of it
// (9.7) sets it and returns false, leaving the scheduler status alone.
bool evaluateNativeBoundObserver(
    talos_rt_context *context, uint64_t processToken, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCapacity,
    bool *outKilled = nullptr, std::vector<uint64_t> *managedReads = nullptr) {
  if (!context || (!captures && captureCount != 0) || !value || !unknown)
    return false;
  ScheduledProcess *process = findScheduledProcess(context, processToken);
  if (!process || !process->instance || !process->instance->descriptor)
    return false;
  const talos_rt_observer_descriptor_v1 *descriptor = findObserverDescriptor(
      process->instance->descriptor->execution, codeUnitID);
  if (!descriptor || descriptor->capture_count != captureCount)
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
  talos_rt_process_instance_v1 *waiter = process->instance;
  if (waiter->observer_pin_count == UINT32_MAX) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  ++waiter->observer_pin_count;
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
    --waiter->observer_pin_count;
    context->schedulerStatus = status;
    return false;
  }

  talos_rt_process_instance_v1 *producer = context->activeNativeProcess;
  uint64_t producerToken = context->activeLogicalProcessToken;
  uint64_t producerParent = context->activeLogicalProcessParent;
  uint64_t producerDesignTask = context->activeDesignTaskID;
  bool producerWaitOrderFailed = context->activeWaitOrderFailed;
  bool producerDesignExecuting = context->designTaskExecuting;
  std::vector<uint64_t> producerControls = std::move(context->activeControls);
  std::vector<uint64_t> waiterControls = process->controls;
  // A disable may move the waiter out of its wait, rewriting its controls
  // (9.6.2); its evaluation's controls then no longer describe it.
  uint32_t waitKind = process->suspendKind;
  uint64_t waitOffset = process->waitOffset;
  context->activeNativeProcess = waiter;
  context->activeLogicalProcessToken =
      TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | processToken;
  context->activeLogicalProcessParent = process->parent;
  context->activeDesignTaskID = 0;
  context->activeWaitOrderFailed = false;
  context->designTaskExecuting = false;
  context->activeControls = std::move(waiterControls);
  ++context->observerDepth;
  size_t producerControlBase = context->observerControlBase;
  uint32_t producerControlBaseDepth = context->observerControlBaseDepth;
  context->observerControlBase = context->activeControls.size();
  context->observerControlBaseDepth = context->observerDepth;
  std::vector<uint64_t> *producerManagedReads = context->observerManagedReads;
  context->observerManagedReads = managedReads;
  if (context->nativeStateSpecializationFast)
    *context->nativeStateSpecializationFast = 0;
  ObserverPublications publications(context);
  {
    ContextCallbackUnlock unlock(context);
    TALOS_RT_TRY {
      if ((waiter->tier == TALOS_RT_TIER_BYTECODE ||
           !descriptor->native_evaluator) &&
          descriptor->bytecode_function != TALOS_RT_OBSERVER_NO_BYTECODE) {
        status = talos_rt_execute_design_observer(
            *waiter->descriptor->execution, context,
            descriptor->bytecode_function, copiedCaptures, captureCount, value,
            unknown, limbs);
      } else if (descriptor->native_evaluator) {
        // The scheduler may evaluate between activations, where no lane is
        // current for the managed values that the expression creates.
        ManagedExecutionScope managedExecution(context);
        status = managedExecution.getStatus();
        if (status == TALOS_RT_OK) {
          NativeWriterScope writer(context, NativeWriter::Open);
          status = descriptor->native_evaluator(
              context, reinterpret_cast<const uint64_t *>(copiedCaptures),
              captureCount, value, unknown, limbs);
        }
      } else {
        status = TALOS_RT_TIER_UNAVAILABLE;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  }
  --context->observerDepth;
  context->observerControlBase = producerControlBase;
  context->observerControlBaseDepth = producerControlBaseDepth;
  context->observerManagedReads = producerManagedReads;
  if (context->nativeStateSpecializationFast)
    refreshNativeStaticSpecializationFastUnlocked(context);
  waiterControls = std::move(context->activeControls);
  if (ScheduledProcess *updated = findScheduledProcess(context, processToken);
      updated && updated->instance == waiter &&
      updated->suspendKind == waitKind && updated->waitOffset == waitOffset)
    updated->controls = std::move(waiterControls);
  context->activeControls = std::move(producerControls);
  context->activeNativeProcess = producer;
  context->activeLogicalProcessToken = producerToken;
  context->activeLogicalProcessParent = producerParent;
  context->activeDesignTaskID = producerDesignTask;
  context->activeWaitOrderFailed = producerWaitOrderFailed;
  context->designTaskExecuting = producerDesignExecuting;
  while (retainedCaptureCount != 0) {
    talos_rt_status releaseStatus = talos_rt_v1_native_state_release(
        context, retainedCaptures[--retainedCaptureCount], 0);
    if (status == TALOS_RT_OK && releaseStatus != TALOS_RT_OK)
      status = releaseStatus;
  }
  --waiter->observer_pin_count;
  if (waiter->observer_pin_count == 0 &&
      waiter->observer_destroy_pending != 0) {
    talos_rt_status destroyStatus =
        talos_rt_v1_process_instance_destroy(waiter);
    if (status == TALOS_RT_OK && destroyStatus != TALOS_RT_OK)
      status = destroyStatus;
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

bool evaluateNativeObserver(talos_rt_context *context, uint64_t processToken,
                            talos_rt_computed_wait_record_v1 *wait,
                            uint32_t observerIndex,
                            std::vector<uint64_t> &value,
                            std::vector<uint64_t> &unknown,
                            bool *outKilled = nullptr,
                            MonitorWaiter::Sample *sample = nullptr) {
  if (!context || !wait || observerIndex >= wait->observer_count)
    return false;
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      wait, wait->observers_offset, wait->observer_count);
  auto *captures = computedWaitSpan<talos_rt_computed_capture_v1>(
      wait, wait->captures_offset, wait->capture_count);
  if (!observers || !captures)
    return false;
  const talos_rt_computed_observer_v1 &binding = observers[observerIndex];
  if (binding.capture_begin > wait->capture_count ||
      binding.capture_count > wait->capture_count - binding.capture_begin)
    return false;
  ScheduledProcess *process = findScheduledProcess(context, processToken);
  const talos_rt_observer_descriptor_v1 *descriptor =
      process && process->instance && process->instance->descriptor
          ? findObserverDescriptor(process->instance->descriptor->execution,
                                   binding.code_unit_id)
          : nullptr;
  if (!descriptor)
    return false;
  // Not in a run of the waiter itself, which its caller has counted.
  if (!outKilled && (descriptor->flags & TALOS_RT_OBSERVER_READS_ONLY) == 0 &&
      talos_rt_count_evaluation_unlocked(context, process->slotRuns) !=
          TALOS_RT_OK)
    return false;
  uint32_t limbs =
      static_cast<uint32_t>((uint64_t{descriptor->result_width} + 63) / 64);
  value.assign(limbs, 0);
  unknown.assign(limbs, 0);
  talos_rt_process_instance_v1 *instance = process->instance;
  // A monitor keeps the reads with the value it will display. Even
  // an empty list matters when it stopped reading an object.
  std::vector<uint64_t> localReads;
  auto &reads = sample ? sample->reads : localReads;
  if (!evaluateNativeBoundObserver(context, processToken, binding.code_unit_id,
                                   captures + binding.capture_begin,
                                   binding.capture_count, value.data(),
                                   unknown.data(), limbs, outKilled, &reads))
    return false;
  if (reads.empty() && !sample && !hasArgumentRefCaptures(*descriptor))
    return true;
  // The evaluation may have ended the waiter or moved it out of this wait.
  ScheduledProcess *waiter = findScheduledProcess(context, processToken);
  if (!waiter || waiter->instance != instance || computedWait(*waiter) != wait)
    return true;
  if (!appendArgumentRefReads(context, *descriptor,
                              captures + binding.capture_begin,
                              binding.capture_count, reads))
    return false;
  if (reads.empty() && !sample)
    return true;
  return rearmManagedObserverDependencies(context, *wait, observerIndex, reads,
                                          waiter->computedExtraReads, waiter);
}

// Whether `process` was woken only to make the evaluations its computed wait
// owes: it still waits, and a publication may still resume it.
bool owesComputedEvaluation(talos_rt_context *context,
                            ScheduledProcess &process) {
  if (!context->waitersEvaluateObservers)
    return false;
  talos_rt_computed_wait_record_v1 *wait = computedWait(process);
  return wait && computedWaitOwesEvaluation(*wait);
}

// Whether a publication may still change when woken `process` resumes.
bool stillObserves(talos_rt_context *context, ScheduledProcess &process) {
  if (owesComputedEvaluation(context, process))
    return true;
  // The clocking event of a clocking block clause may still occur.
  talos_rt_computed_wait_record_v1 *wait = computedWait(process);
  return wait && computedWaitNamesBlock(*wait);
}

// IEEE 1800-2023 9.4.2: before the waiter `token` waits on, it reads the
// clauses its own evaluations made stale as their previous values, with no
// occurrence. Marks these reads make are dropped. `satisfied` reports whether
// the condition of a wait statement among them is true, `killed` whether a read
// killed the waiter.
bool resampleStaleClauses(talos_rt_context *context, uint64_t token,
                          bool *satisfied = nullptr, bool *killed = nullptr) {
  const uint64_t logical = TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | token;
  std::vector<uint64_t> value, unknown;
  ScheduledProcess *process = findScheduledProcess(context, token);
  talos_rt_computed_wait_record_v1 *wait =
      process && process->instance ? computedWait(*process) : nullptr;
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
    EvaluatingComputedClause mark(context, logical, clauseIndex);
    if (!mark ||
        !evaluateNativeObserver(context, token, wait, clause.primary_observer,
                                value, unknown, killed))
      return killed && *killed;
    process = findScheduledProcess(context, token);
    wait = process && process->instance ? computedWait(*process) : nullptr;
    if (!wait)
      return true;
    const talos_rt_observer_descriptor_v1 *descriptor = findObserverDescriptor(
        process->instance->descriptor->execution, primary.code_unit_id);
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

// The waiter an index entry names, or null once the entry is stale.
ScheduledProcess *
indexedObserverWaiter(talos_rt_context *context,
                      const std::pair<uint64_t, uint64_t> &entry) {
  ScheduledProcess *process = findLiveScheduledProcess(context, entry.first);
  return process && process->observerIndexSerial == entry.second ? process
                                                                 : nullptr;
}

void sweepNativeObserverWaiters(talos_rt_context *context) {
  auto &index = context->nativeObserverWaiters;
  size_t entries = 0;
  for (auto *lists : {&index.events, &index.managed})
    for (auto list = lists->begin(); list != lists->end();) {
      auto &waiters = list->second;
      waiters.erase(std::remove_if(waiters.begin(), waiters.end(),
                                   [&](const auto &entry) {
                                     return !indexedObserverWaiter(context,
                                                                   entry);
                                   }),
                    waiters.end());
      entries += waiters.size();
      list = waiters.empty() ? lists->erase(list) : std::next(list);
    }
  index.entries = entries;
  index.sweepAt = std::max<size_t>(1024, 2 * entries);
}

bool evaluateNativeComputedWaiters(talos_rt_context *context,
                                   uint32_t dependencyKind,
                                   uint64_t publishedHandle,
                                   uint64_t publishedWidth,
                                   const std::vector<uint64_t> *due = nullptr) {
  if (!context)
    return false;
  if (context->schedulerStatus != TALOS_RT_OK)
    return true;
  std::vector<uint64_t> tokens;
  const bool postponed = dependencyKind == kPostponedEvaluation;
  auto waiting = [&](ScheduledProcess &process) {
    return process.instance && process.started &&
           process.suspendKind == TALOS_RT_SUSPEND_OBSERVER &&
           (!process.signalTriggered || stillObserves(context, process));
  };
  auto &index = context->nativeObserverWaiters;
  auto *indexed =
      dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT     ? &index.events
      : dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED ? &index.managed
                                                               : nullptr;
  if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
    tokens.swap(context->pendingNativeComputedWaiters);
  else if (indexed) {
    // Only the waiters listed under the handle can depend on it; a waiter
    // evaluating its own clause is visited regardless, as a scan of every
    // process would. Visit them in token order, the order of
    // scheduledProcesses, dropping stale entries.
    for (const EvaluatingComputedWait &entry : context->evaluatingComputedWaits)
      if (entry.logicalProcess & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG)
        if (ScheduledProcess *process = findLiveScheduledProcess(
                context,
                entry.logicalProcess & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
            process && waiting(*process))
          tokens.push_back(process->token);
    if (auto found = indexed->find(publishedHandle); found != indexed->end()) {
      auto &waiters = found->second;
      size_t kept = 0;
      for (const auto &entry : waiters) {
        ScheduledProcess *process = indexedObserverWaiter(context, entry);
        if (!process)
          continue;
        waiters[kept++] = entry;
        if (!waiting(*process))
          continue;
        // IEEE 1800-2023 4.4.2.9, 21.2.3: the end of the time slot evaluates
        // the arguments of a monitor that read what changed (MonitorWaits.cpp).
        if (process->postponedObserverWait &&
            context->evaluatingComputedWaits.empty())
          markDueArguments(context, *process, computedWait(*process),
                           dependencyKind, publishedHandle);
        else
          tokens.push_back(entry.first);
      }
      index.entries -= waiters.size() - kept;
      waiters.resize(kept);
      if (kept == 0)
        indexed->erase(found);
    }
    if (tokens.empty())
      return true;
    std::sort(tokens.begin(), tokens.end());
    tokens.erase(std::unique(tokens.begin(), tokens.end()), tokens.end());
  } else if (!postponed) {
    tokens.reserve(context->scheduledProcesses.size());
    for (ScheduledProcess &process : context->scheduledProcesses)
      if (waiting(process))
        tokens.push_back(process.token);
  }

  const std::vector<uint64_t> &tokenList = postponed ? *due : tokens;
  const bool deferring = context->waitersEvaluateObservers;
  // Every signal publication calls this; most find nothing to evaluate.
  if (tokenList.empty())
    return true;
  ObserverScratch scratch(context);
  auto &value = scratch.value;
  auto &unknown = scratch.unknown;
  for (size_t tokenIndex = 0; tokenIndex < tokenList.size(); ++tokenIndex) {
    uint64_t token = tokenList[tokenIndex];
    ScheduledProcess *process = findScheduledProcess(context, token);
    const uint64_t logical = TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | token;
    // A waiter evaluating one of its clauses is not waiting (ComputedWaits.h).
    const bool evaluating = !context->evaluatingComputedWaits.empty() &&
                            isEvaluatingComputedWait(context, logical);
    // Nor is a process running its body, also while another process's
    // observer runs within it: it left the event control it resumed from
    // (IEEE 1800-2023 9.4.2, 9.4.3), whose record its frame may no longer
    // hold, until it suspends again.
    if (!process ||
        (process->instance &&
         process->instance->lifecycle == TALOS_RT_PROCESS_EXECUTING) ||
        (!evaluating && process->signalTriggered &&
         !stillObserves(context, *process)))
      continue;
    talos_rt_computed_wait_record_v1 *wait = computedWait(*process);
    if (!wait ||
        (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
         (ignoresOwnUpdate(*context, *wait, logical) ||
          (talos_rt_publishes_strobed_coverage(*context, publishedHandle) &&
           process->homeRegion != TALOS_RT_REGION_POSTPONED))))
      continue;
    auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
        wait, wait->observers_offset, wait->observer_count);
    auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
        wait, wait->dependencies_offset, wait->dependency_count);
    auto *clauses = computedWaitSpan<talos_rt_computed_clause_v1>(
        wait, wait->clauses_offset, wait->clause_count);
    if (!observers || !dependencies || !clauses)
      return false;
    auto *sample = postponed
                       ? talos_rt_monitor_waiter_unlocked(context, logical)
                       : nullptr;
    auto primaryAffected = [&](uint32_t observerIndex) {
      const talos_rt_computed_observer_v1 &primary = observers[observerIndex];
      // Also what the subroutines its expression calls read (9.4.2).
      if (dependencyKind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
          watchesExtraRead(process->computedExtraReads, observerIndex,
                           publishedHandle))
        return true;
      if (dependencyKind == kPostponedEvaluation)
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
        TALOS_RT_TRY { context->pendingNativeComputedWaiters.push_back(token); }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
          return false;
        }
        continue;
      }
      if (process->signalLatch)
        process->signalLatch->affected = false;
    }
    // IEEE 1800-2023 4.5, 9.4.3: the waiter evaluates a condition of a wait
    // statement that writes nothing (testsConditionWhenRun), and an observer
    // that may control a process, when it runs. Record the evaluation it owes.
    auto deferred = [&](uint32_t clauseIndex, uint32_t observer) {
      return deferring && (testsConditionWhenRun(
                               process->instance->descriptor->execution,
                               clauses[clauseIndex], observers[observer]) ||
                           observerControlsProcesses(
                               process->instance->descriptor->execution,
                               observers[observer].code_unit_id));
    };
    // IEEE 1800-2023 9.4.2: the write comes from an evaluation of the
    // waiter's own clause. It is no occurrence; the other clauses it reaches
    // are read again before the waiter waits on (kComputedClauseStale).
    if (evaluating) {
      if (process->signalLatch)
        process->signalLatch->affected = false;
      for (uint32_t clauseIndex = 0; clauseIndex != wait->clause_count;
           ++clauseIndex)
        if (primaryAffected(clauses[clauseIndex].primary_observer) &&
            !deferred(clauseIndex, clauses[clauseIndex].primary_observer) &&
            !isEvaluatingComputedClause(context, logical, clauseIndex)) {
          clauses[clauseIndex].flags |= kComputedClauseStale;
          ++context->computedStaleMarks;
        }
      continue;
    }
    // IEEE 1800-2023 4.4.2.9, 21.2.3: the end of the time slot evaluates the
    // arguments of a monitor that read what changed (MonitorWaits.cpp).
    if (!postponed && process->postponedObserverWait) {
      SignalWaitLatch *latch = process->signalLatch.get();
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
        process->explicitlySuspended || isWokenToResume(*process, *wait);
    const bool missesOccurrences =
        onlyNotesBlockEvents && computedWaitNamesBlock(*wait);
    auto owe = [&](uint32_t clauseIndex, uint32_t evaluation) {
      if (talos_rt_computed_clause_v1 *current = computedWaitClauses(*wait))
        current[clauseIndex].flags |= evaluation;
      owes = true;
    };
    // A woken waiter may owe evaluations and wait for more publications.
    auto stopped = [&] {
      process = findScheduledProcess(context, token);
      wait = process ? computedWait(*process) : nullptr;
      return !process || !process->instance || !wait ||
             (process->signalTriggered && !stillObserves(context, *process));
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
      auto *argument =
          sample ? &sample->samples[clause.primary_observer] : nullptr;
      EvaluatingComputedClause mark(context, logical, clauseIndex);
      if (!mark || !evaluateNativeObserver(
                       context, token, wait, clause.primary_observer, value,
                       unknown, nullptr,
                       argument && watchesManagedValues(primary, dependencies)
                           ? argument
                           : nullptr))
        return false;
      if (stopped())
        break;
      const talos_rt_observer_descriptor_v1 *descriptor =
          findObserverDescriptor(process->instance->descriptor->execution,
                                 primary.code_unit_id);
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
        if (!evaluateNativeObserver(context, token, wait,
                                    clause.condition_observer, value, unknown))
          return false;
        if (stopped())
          break;
        occurrence = computedConditionHolds(value, unknown);
      }
      if (occurrence &&
          clauseOccurred(context, *process, *wait, clauseIndex,
                         missesOccurrences, ClauseEvaluator::Change)) {
        resumeFromWait(context, *process, *wait);
        wakeWaiter(context, *process);
        owes = false;
        resumed = true;
        break;
      }
    }
    if (owes && !missesOccurrences)
      if (ScheduledProcess *updated = findScheduledProcess(context, token);
          updated && updated->instance)
        if (talos_rt_computed_wait_record_v1 *record = computedWait(*updated)) {
          wakeToEvaluate(context, *updated, *record);
        }
    if (!resumed && context->computedStaleMarks != staleMarks &&
        !resampleStaleClauses(context, token))
      return false;
  }
  return context->schedulerStatus == TALOS_RT_OK;
}

} // namespace

bool talos::runtime::armComputedWaitReads(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    ComputedWaitExtraReads &extras, ScheduledProcess *indexed,
    uint64_t logical) {
  extras.clear();
  if (!context->armingManaged)
    return true;
  context->armingManaged = false;
  std::vector<uint64_t> armed;
  armed.swap(context->armingManagedReads);
  const auto *sample = talos_rt_monitor_waiter_unlocked(context, logical);
  if (sample && sample->sampledAt != context->schedulerTime)
    sample = nullptr;
  if (armed.empty() && !sample)
    return true;
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      &wait, wait.observers_offset, wait.observer_count);
  auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  if (!observers || !dependencies) {
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
    return false;
  }
  TALOS_RT_TRY {
    auto first = armed.begin();
    for (uint32_t observerIndex = 0; observerIndex != wait.observer_count;
         ++observerIndex) {
      const talos_rt_computed_observer_v1 &binding = observers[observerIndex];
      if (binding.dependency_begin > wait.dependency_count ||
          binding.dependency_count >
              wait.dependency_count - binding.dependency_begin) {
        context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
        return false;
      }
      // What the observer's own expression read stays watched.
      std::vector<uint64_t> reads;
      bool managed = false;
      for (uint32_t index = 0; index != binding.dependency_count; ++index) {
        const talos_rt_computed_dependency_v1 &dependency =
            dependencies[binding.dependency_begin + index];
        if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_MANAGED)
          continue;
        managed = true;
        if (dependency.stable_id != 0)
          reads.push_back(dependency.stable_id);
      }
      if (!managed)
        continue;
      // The display evaluates only the arguments the comparison did not
      // reach. A value taken from that comparison brings its reads with it.
      if (sample && observerIndex < sample->samples.size()) {
        const auto &kept = sample->samples[observerIndex].reads;
        reads.insert(reads.end(), kept.begin(), kept.end());
      }
      auto last = std::find(first, armed.end(), TALOS_RT_OBSERVER_READS_BEGIN);
      reads.insert(reads.end(), first, last);
      if (last != armed.end())
        first = std::next(last);
      if (!rearmManagedObserverDependencies(context, wait, observerIndex, reads,
                                            extras, indexed))
        return false;
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

bool talos::runtime::rearmManagedObserverDependencies(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    uint32_t observerIndex, std::vector<uint64_t> &reads,
    ComputedWaitExtraReads &extras, ScheduledProcess *indexed) {
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      &wait, wait.observers_offset, wait.observer_count);
  auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  if (!observers || !dependencies || observerIndex >= wait.observer_count)
    return false;
  const talos_rt_computed_observer_v1 &binding = observers[observerIndex];
  if (binding.dependency_begin > wait.dependency_count ||
      binding.dependency_count >
          wait.dependency_count - binding.dependency_begin)
    return false;
  // A condition evaluated only when its primary event occurs, as an iff guard
  // is, watches no managed value: what it reads cannot wake the waiter.
  if (!watchesManagedValues(binding, dependencies))
    return true;
  if (reads.size() > 1) {
    std::sort(reads.begin(), reads.end());
    reads.erase(std::unique(reads.begin(), reads.end()), reads.end());
  }
  // A null container or object has no token to watch.
  if (!reads.empty() && reads.front() == 0)
    reads.erase(reads.begin());
  // An evaluation usually reads the values that the waiter watches already. A
  // long list, which this would compare in quadratic time, takes the way below.
  if (binding.dependency_count <= 8 &&
      (observerIndex >= extras.size() || extras[observerIndex].empty())) {
    size_t watched = 0;
    bool same = true;
    for (uint32_t index = 0; same && index != binding.dependency_count;
         ++index) {
      const talos_rt_computed_dependency_v1 &dependency =
          dependencies[binding.dependency_begin + index];
      if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_MANAGED ||
          dependency.stable_id == 0)
        continue;
      // Each value has one dependency, in any order.
      same = std::binary_search(reads.begin(), reads.end(),
                                dependency.stable_id) &&
             std::none_of(dependencies + binding.dependency_begin,
                          dependencies + binding.dependency_begin + index,
                          [&](const talos_rt_computed_dependency_v1 &other) {
                            return other.kind == dependency.kind &&
                                   other.stable_id == dependency.stable_id;
                          });
      ++watched;
    }
    if (same && watched == reads.size())
      return true;
  }
  std::vector<bool> kept(reads.size(), false);
  std::vector<talos_rt_computed_dependency_v1 *> unused;
  TALOS_RT_TRY {
    for (uint32_t index = 0; index != binding.dependency_count; ++index) {
      talos_rt_computed_dependency_v1 &dependency =
          dependencies[binding.dependency_begin + index];
      if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_MANAGED)
        continue;
      auto read =
          std::lower_bound(reads.begin(), reads.end(), dependency.stable_id);
      size_t position = static_cast<size_t>(read - reads.begin());
      if (read != reads.end() && *read == dependency.stable_id &&
          !kept[position])
        kept[position] = true;
      else
        unused.push_back(&dependency);
    }
    // The managed values the whole wait watches, sorted and without zero.
    auto watched = [&] {
      std::vector<uint64_t> tokens;
      for (uint32_t index = 0; index != wait.dependency_count; ++index)
        if (dependencies[index].kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
            dependencies[index].stable_id != 0)
          tokens.push_back(dependencies[index].stable_id);
      for (const std::vector<uint64_t> &more : extras)
        tokens.insert(tokens.end(), more.begin(), more.end());
      std::sort(tokens.begin(), tokens.end());
      tokens.erase(std::unique(tokens.begin(), tokens.end()), tokens.end());
      return tokens;
    };
    std::vector<uint64_t> before;
    if (indexed)
      before = watched();
    if (extras.size() < wait.observer_count)
      extras.resize(wait.observer_count);
    std::vector<uint64_t> &more = extras[observerIndex];
    more.clear();
    for (size_t position = 0; position != reads.size(); ++position) {
      if (kept[position])
        continue;
      // The subroutines an expression calls may read any number of values
      // (IEEE 1800-2023 9.4.2); those beyond its dependencies are kept here,
      // sorted as `reads` is.
      if (unused.empty()) {
        more.push_back(reads[position]);
        continue;
      }
      unused.back()->stable_id = reads[position];
      unused.pop_back();
    }
    // A slot no read claimed watches nothing until an evaluation reads more.
    for (talos_rt_computed_dependency_v1 *dependency : unused)
      dependency->stable_id = 0;
    if (!indexed)
      return true;
    // List the waiter under exactly the values it watches now, so that a
    // variable moving between objects does not grow the index.
    std::vector<uint64_t> after = watched();
    std::vector<uint64_t> dropped;
    std::vector<uint64_t> added;
    std::set_difference(before.begin(), before.end(), after.begin(),
                        after.end(), std::back_inserter(dropped));
    std::set_difference(after.begin(), after.end(), before.begin(),
                        before.end(), std::back_inserter(added));
    auto &index = context->nativeObserverWaiters;
    for (uint64_t token : dropped) {
      auto found = index.managed.find(token);
      if (found == index.managed.end())
        continue;
      auto &waiters = found->second;
      size_t listed = waiters.size();
      waiters.erase(
          std::remove(waiters.begin(), waiters.end(),
                      std::pair<uint64_t, uint64_t>{
                          indexed->token, indexed->observerIndexSerial}),
          waiters.end());
      index.entries -= listed - waiters.size();
      if (waiters.empty())
        index.managed.erase(found);
    }
    if (!added.empty() && indexed->observerIndexSerial == 0) {
      if (index.nextSerial == 0) {
        context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
        return false;
      }
      indexed->observerIndexSerial = index.nextSerial++;
    }
    for (uint64_t token : added) {
      index.managed[token].emplace_back(indexed->token,
                                        indexed->observerIndexSerial);
      ++index.entries;
    }
    if (index.entries >= index.sweepAt)
      sweepNativeObserverWaiters(context);
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

extern "C" uint64_t talos_rt_v1_event_watch(talos_rt_context *context,
                                            uint64_t event) {
  // The null event never triggers.
  if (!context || event == UINT64_MAX)
    return 0;
  ContextMutexLock lock(context);
  TALOS_RT_TRY {
    auto &token = context->eventWatchTokens[event];
    if (token == 0 && context->nextManagedWatchToken != 0 &&
        context->nextManagedWatchToken < kClassWatchGroupBit) {
      uint64_t assigned = context->nextManagedWatchToken;
      context->eventWatchTokenEvents[assigned] = event;
      token = assigned;
      ++context->nextManagedWatchToken;
    }
    return token;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return 0;
}

extern "C" uint64_t talos_rt_v1_process_watch(talos_rt_context *context,
                                              uint64_t logicalProcess) {
  if (!context || logicalProcess == 0)
    return 0;
  ContextMutexLock lock(context);
  TALOS_RT_TRY {
    auto [watch, inserted] =
        context->processStateWatches.try_emplace(logicalProcess);
    if (!inserted)
      return watch->second.token;
    if (context->nextManagedWatchToken == 0 ||
        context->nextManagedWatchToken >= kClassWatchGroupBit) {
      context->processStateWatches.erase(watch);
      return 0;
    }
    watch->second.token = context->nextManagedWatchToken++;
    talos_rt_process_state state = TALOS_RT_PROCESS_FINISHED;
    if (talos_rt_v1_process_status(context, logicalProcess, &state) ==
        TALOS_RT_OK)
      watch->second.state = state;
    return watch->second.token;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return 0;
}

extern "C" uint64_t talos_rt_v1_coverage_watch(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextMutexLock lock(context);
  if (context->coverageWatchToken == 0 && context->nextManagedWatchToken != 0 &&
      context->nextManagedWatchToken < kClassWatchGroupBit)
    context->coverageWatchToken = context->nextManagedWatchToken++;
  return context->coverageWatchToken;
}

talos_rt_status talos_rt_publish_coverage(talos_rt_context *context,
                                          talos_rt_status status) {
  if (status != TALOS_RT_OK || !context || !context->coverageWatchToken)
    return status;
  ContextMutexLock lock(context);
  uint64_t token = context->coverageWatchToken;
  if (talos_rt_publishes_strobed_coverage(*context, token)) {
    context->coverageStep = context->schedulerTime;
    context->preponedSlotHooks |= kCoverageSlotHook;
    return talos_rt_evaluate_computed_waiters_unlocked(
               context, TALOS_RT_OBSERVER_DEPENDENCY_MANAGED, token, 1)
               ? status
               : context->schedulerStatus;
  }
  if (!talos_rt_notify_managed_waiters_unlocked(context, token) ||
      !talos_rt_notify_observer_managed_unlocked(context, token))
    return context->schedulerStatus;
  return status;
}

bool talos_rt_publish_process_states_unlocked(talos_rt_context *context) {
  std::vector<uint64_t> changed;
  TALOS_RT_TRY {
    for (auto watch = context->processStateWatches.begin();
         watch != context->processStateWatches.end();) {
      talos_rt_process_state state = TALOS_RT_PROCESS_FINISHED;
      if (talos_rt_v1_process_status(context, watch->first, &state) !=
          TALOS_RT_OK) {
        ++watch;
        continue;
      }
      if (state != watch->second.state) {
        watch->second.state = state;
        changed.push_back(watch->second.token);
      }
      // A process that has ended keeps its status (IEEE 1800-2023 9.7).
      if (state == TALOS_RT_PROCESS_FINISHED ||
          state == TALOS_RT_PROCESS_KILLED)
        watch = context->processStateWatches.erase(watch);
      else
        ++watch;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return true;
  }
  // Evaluating a waiter can watch another process.
  for (uint64_t token : changed)
    if (!talos_rt_notify_managed_waiters_unlocked(context, token) ||
        !talos_rt_notify_observer_managed_unlocked(context, token))
      return false;
  return true;
}

extern "C" void talos_rt_v1_observer_managed_read(talos_rt_context *context,
                                                  uint64_t token) {
  if (!context)
    return;
  ContextMutexLock lock(context);
  std::vector<uint64_t> *reads = context->observerManagedReads;
  if (!reads) {
    // The process evaluates the expressions of a computed wait before it
    // makes it; that wait watches what their subroutines read.
    // A monitor starts a group for each argument with managed reads.
    // Other computed waits share the reads of their whole expression.
    if (token == TALOS_RT_OBSERVER_READS_BEGIN &&
        (!context->armingManaged || !talos_rt_v1_monitor_current(context))) {
      context->armingManagedReads.clear();
      context->armingManaged = true;
      return;
    }
    if (!context->armingManaged)
      return;
    reads = &context->armingManagedReads;
  } else if (token == TALOS_RT_OBSERVER_READS_BEGIN) {
    return;
  }
  TALOS_RT_TRY { reads->push_back(token); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

bool talos_rt_evaluate_native_clock_condition_unlocked(
    talos_rt_context *context, uint64_t processToken, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t &value, uint64_t &unknown) {
  uint64_t values = 0;
  uint64_t unknowns = 0;
  if (!evaluateNativeBoundObserver(context, processToken, codeUnitID, captures,
                                   captureCount, &values, &unknowns, 1))
    return false;
  value = values & 1;
  unknown = unknowns & 1;
  return true;
}

bool talos_rt_evaluate_native_bound_observer_unlocked(
    talos_rt_context *context, uint64_t processToken, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCapacity) {
  return evaluateNativeBoundObserver(context, processToken, codeUnitID,
                                     captures, captureCount, value, unknown,
                                     limbCapacity);
}

bool talos_rt_resensitize_native_computed_wait_unlocked(
    talos_rt_context *context, uint64_t token) {
  ScheduledProcess *process = findScheduledProcess(context, token);
  talos_rt_computed_wait_record_v1 *wait =
      process && process->instance ? computedWait(*process) : nullptr;
  if (!wait)
    return true;
  bool blockEventAhead = keepBlockEventAhead(
      context, *process, TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | token, *wait);
  process->signalTriggered = false;
  if (process->signalLatch) {
    process->signalLatch->triggered = false;
    process->signalLatch->affected = false;
    process->signalLatch->armed = true;
  }
  forgetOwedEvaluations(*wait);
  // It tests the condition of its wait statement when it runs (9.4.3, 9.7).
  if (testsConditionWhenRun(process->instance->descriptor->execution, *wait)) {
    computedWaitClauses(*wait)[0].flags |= kComputedClauseOwesPrimary;
    process->signalTriggered = true;
    context->prioritySignalPending |= process->prioritySignal;
    return true;
  }
  if (talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait))
    for (uint32_t index = 0; index != wait->clause_count; ++index)
      clauses[index].flags |= kComputedClauseStale;
  bool satisfied = false, killed = false;
  if (!resampleStaleClauses(context, token, &satisfied, &killed))
    return false;
  if (killed)
    return true;
  process = findScheduledProcess(context, token);
  if (process && process->instance && computedWait(*process) == wait) {
    if (satisfied) {
      resumeFromWait(context, *process, *wait);
      wakeWaiter(context, *process);
      return true;
    }
    if (!blockEventAhead)
      return true;
    if (computedWaitNamesBlock(*wait))
      deferToBlockEvent(context, *process);
    else
      wakeWaiter(context, *process);
    if (context->saif)
      talos_rt_saif_wake_unlocked(context, getLogicalProcess(*process));
  }
  return true;
}

talos_rt_status talos_rt_retest_native_computed_wait_unlocked(
    talos_rt_context *context, uint64_t token, ComputedWaitRetest &result) {
  result = ComputedWaitRetest::Resume;
  ScheduledProcess *process = findScheduledProcess(context, token);
  talos_rt_computed_wait_record_v1 *wait =
      process ? computedWait(*process) : nullptr;
  if (!wait || !computedWaitOwesEvaluation(*wait))
    return TALOS_RT_OK;
  result = ComputedWaitRetest::Wait;
  const uint64_t logical = TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | token;
  // A clocking block event that it waits for, if the Observed region has
  // passed: a program evaluates after that.
  const bool blockEventOccurred =
      computedWaitAwaitsBlockEvent(*wait) &&
      !talos_rt_block_event_ahead_unlocked(context, logical);
  // Take the evaluations it owes out of the record.
  std::vector<uint32_t> owedEvaluations(wait->clause_count);
  if (talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait))
    for (uint32_t index = 0; index != wait->clause_count; ++index) {
      owedEvaluations[index] = clauses[index].flags & kComputedClauseOwed;
      clauses[index].flags &= ~kComputedClauseOwed;
    }
  const bool postponed = process->homeRegion == TALOS_RT_REGION_POSTPONED;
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
  context->activeProgramOwner = process->programOwner;
  context->activeHomeRegion = process->homeRegion;
  context->activeExecRegion = process->queuedRegion;
  std::vector<uint64_t> value, unknown;
  const uint64_t staleMarks = context->computedStaleMarks;
  // Evaluates one owed observer of `clauseIndex` as the waiter; false when it
  // ended or moved the waiter, killed it (a kill need not return its status),
  // or failed.
  bool killed = false, failed = false;
  auto evaluate = [&](uint32_t clauseIndex, uint32_t observer) {
    EvaluatingComputedClause mark(context, logical, clauseIndex);
    if (!mark || !evaluateNativeObserver(context, token, wait, observer, value,
                                         unknown, &killed)) {
      failed = !killed;
      return false;
    }
    process = findScheduledProcess(context, token);
    wait = process && process->instance ? computedWait(*process) : nullptr;
    killed = context->killedNativeProcesses.count(token) != 0;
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
          findObserverDescriptor(process->instance->descriptor->execution,
                                 primary.code_unit_id);
      if (!descriptor)
        return TALOS_RT_INVALID_FRAME;
      occurrence = computedClauseOccurs(
          *descriptor, *wait, primary, clause, value, unknown,
          (owed & kComputedClauseOwesEvent) != 0, /*postponed=*/postponed);
      if (testsConditionWhenRun(process->instance->descriptor->execution,
                                clause, primary))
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
        clauseOccurred(context, *process, *wait, clauseIndex,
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
  process = findScheduledProcess(context, token);
  if (process && process->instance &&
      (killed || context->killedNativeProcesses.count(token) != 0)) {
    result = ComputedWaitRetest::Killed;
    return TALOS_RT_OK;
  }
  wait = process && process->instance ? computedWait(*process) : nullptr;
  if (!wait) {
    result = ComputedWaitRetest::Moved;
    return TALOS_RT_OK;
  }
  if (result == ComputedWaitRetest::Resume) {
    resumeFromWait(context, *process, *wait);
    return TALOS_RT_OK;
  }
  // It waits again at the same event control, for writes after its own.
  if (context->computedStaleMarks != staleMarks) {
    if (!resampleStaleClauses(context, token))
      return context->schedulerStatus != TALOS_RT_OK ? context->schedulerStatus
                                                     : TALOS_RT_INVALID_FRAME;
    process = findScheduledProcess(context, token);
    if (!process || !process->instance || !computedWait(*process)) {
      result = ComputedWaitRetest::Moved;
      return TALOS_RT_OK;
    }
  }
  waitOn(context, *process, *computedWait(*process));
  return context->schedulerStatus;
}

ScheduledProcess *findScheduledProcess(talos_rt_context *context,
                                       uint64_t token) {
  // Native tokens start at one and new processes append to the scheduler.
  // A rollback or compaction can break that correspondence. The token in
  // the candidate slot is authoritative before using the positional lookup.
  auto &processes = context->scheduledProcesses;
  if (token - 1 < processes.size() && processes[token - 1].token == token)
    return &processes[token - 1];
  // Compaction shifts the processes started after a finished one. The few
  // that keep waking hit the rank hints the scheduler already keeps.
  size_t &hint =
      context
          ->nativeRankIndexHints[token % context->nativeRankIndexHints.size()];
  if (hint < processes.size() && processes[hint].token == token)
    return &processes[hint];
  if (auto indexed = context->scheduledProcessIndices.find(token);
      indexed != context->scheduledProcessIndices.end() &&
      indexed->second < processes.size()) {
    ScheduledProcess &process = processes[indexed->second];
    if (process.token == token) {
      hint = indexed->second;
      return &process;
    }
  }
  for (ScheduledProcess &process : context->scheduledProcesses)
    if (process.token == token)
      return &process;
  return nullptr;
}

ScheduledProcess *findLiveScheduledProcess(talos_rt_context *context,
                                           uint64_t token) {
  // A terminated process may be compacted away, which the general lookup
  // would establish only by a scan.
  auto &processes = context->scheduledProcesses;
  ScheduledProcess *process =
      token - 1 < processes.size() && processes[token - 1].token == token
          ? &processes[token - 1]
      : context->terminatedNativeProcesses.count(token)
          ? nullptr
          : findScheduledProcess(context, token);
  return process && process->instance ? process : nullptr;
}

ScheduledProcess *
findScheduledProcessByInstance(talos_rt_context *context,
                               talos_rt_process_instance_v1 *instance) {
  ScheduledProcess *first = nullptr;
  auto [begin, end] = context->scheduledProcessTokens.equal_range(instance);
  for (auto it = begin; it != end; ++it)
    if (auto *process = findScheduledProcess(context, it->second);
        process && process->instance == instance &&
        (!first || process->token < first->token))
      first = process;
  if (first)
    return first;
  // Internal fixtures and recovery may install records before rebuilding.
  for (auto &process : context->scheduledProcesses)
    if (process.instance == instance)
      return &process;
  return nullptr;
}

void updateScheduledProcessInstance(talos_rt_context *context,
                                    ScheduledProcess &process,
                                    talos_rt_process_instance_v1 *instance) {
  auto [begin, end] =
      context->scheduledProcessTokens.equal_range(process.instance);
  for (auto it = begin; it != end; ++it) {
    if (it->second != process.token)
      continue;
    auto node = context->scheduledProcessTokens.extract(it);
    if (instance) {
      // Reuse the ownership record; task calls and returns allocate no index
      // nodes and cannot leave a key pointing at a destroyed callee.
      node.key() = instance;
      context->scheduledProcessTokens.insert(std::move(node));
    }
    break;
  }
  process.instance = instance;
}

bool talos_rt_index_native_observer_wait_unlocked(
    talos_rt_context *context, ScheduledProcess &process,
    const talos_rt_computed_wait_record_v1 &wait) {
  auto &index = context->nativeObserverWaiters;
  process.observerIndexSerial = 0;
  const auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  if (!dependencies)
    return true;
  TALOS_RT_TRY {
    for (uint32_t i = 0; i != wait.dependency_count; ++i) {
      const talos_rt_computed_dependency_v1 &dependency = dependencies[i];
      auto *lists = dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT
                        ? &index.events
                    : dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED
                        ? &index.managed
                        : nullptr;
      if (!lists)
        continue;
      if (process.observerIndexSerial == 0) {
        if (index.nextSerial == 0) {
          context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
          return false;
        }
        process.observerIndexSerial = index.nextSerial++;
      }
      (*lists)[dependency.stable_id].emplace_back(process.token,
                                                  process.observerIndexSerial);
      ++index.entries;
    }
    if (index.entries >= index.sweepAt)
      sweepNativeObserverWaiters(context);
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

bool talos_rt_evaluate_computed_waiters_unlocked(talos_rt_context *context,
                                                 uint32_t dependencyKind,
                                                 uint64_t publishedHandle,
                                                 uint64_t publishedWidth) {
  if (context->observerRunning) {
    TALOS_RT_TRY {
      context->observerPublications.push_back(
          {dependencyKind, publishedHandle, publishedWidth});
      return true;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    }
    return false;
  }
  return evaluateNativeComputedWaiters(context, dependencyKind, publishedHandle,
                                       publishedWidth) &&
         talos_rt_evaluate_design_observers_unlocked(
             context, dependencyKind, publishedHandle, publishedWidth);
}

bool talos_rt_notify_observer_event_unlocked(talos_rt_context *context,
                                             uint64_t stableID) {
  if (!talos_rt_evaluate_computed_waiters_unlocked(
          context, TALOS_RT_OBSERVER_DEPENDENCY_EVENT, stableID, 1) ||
      !talos_rt_evaluate_covergroup_event_clock_events_unlocked(context,
                                                                stableID))
    return false;
  if (context->eventWatchTokens.empty())
    return true;
  auto watched = context->eventWatchTokens.find(stableID);
  if (watched == context->eventWatchTokens.end())
    return true;
  // IEEE 1800-2023 10.3, 15.5.3: only direct managed waiters (continuous
  // assignments and port connections) reevaluate .triggered back to 0 when
  // simulation time advances. Skip expiration tracking when only procedural
  // computed waits/event controls watch this event.
  if (!context->managedWatchWaiters.empty()) {
    auto waiters = context->managedWatchWaiters.find(watched->second);
    if (waiters != context->managedWatchWaiters.end() &&
        !waiters->second.empty()) {
      if (auto event = context->events.find(stableID);
          event != context->events.end()) {
        TALOS_RT_TRY { expireNextSlot(context, stableID, event->second); }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
          return false;
        }
      }
      // They run ahead of the other processes, as at the end of the state, so
      // that a process which keeps the state in a bit does so before its
      // readers run.
      if (!talos_rt_notify_managed_waiters_unlocked(context, watched->second,
                                                    /*urgent=*/true))
        return false;
    }
  }
  return talos_rt_notify_observer_managed_unlocked(context, watched->second);
}

bool talos_rt_notify_observer_signal_unlocked(talos_rt_context *context,
                                              uint64_t stableID,
                                              uint64_t width) {
  // The publication has queued the waiters it reaches. Most reach none.
  if (context->pendingNativeComputedWaiters.empty() &&
      context->pendingDesignComputedWaiters.empty())
    return true;
  return talos_rt_evaluate_computed_waiters_unlocked(
      context, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, stableID, width);
}

bool talos_rt_notify_observer_managed_unlocked(talos_rt_context *context,
                                               uint64_t token) {
  return talos_rt_evaluate_computed_waiters_unlocked(
             context, TALOS_RT_OBSERVER_DEPENDENCY_MANAGED, token, 1) &&
         talos_rt_evaluate_covergroup_managed_clock_events_unlocked(context,
                                                                    token);
}

bool talos_rt_evaluate_postponed_processes_unlocked(
    talos_rt_context *context, const std::vector<uint64_t> &tokens) {
  return evaluateNativeComputedWaiters(context, kPostponedEvaluation, 0, 0,
                                       &tokens);
}
