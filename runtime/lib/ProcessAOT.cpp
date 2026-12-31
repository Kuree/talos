//===- ProcessAOT.cpp - Native AOT schedule plan execution ---------------===//
//
// Execution of an installed native AOT schedule plan: fragment actions and
// execution, the periodic clock fast path, checkpoint handoff back to the
// generic scheduler, deoptimization snapshots, and the external-write
// invalidation hooks that keep a plan's cached state coherent.  Split out of
// Process.cpp; the generic scheduler loop remains there.
//
//===----------------------------------------------------------------------===//

#include "MonitorWaits.h"
#include "OwnerRevocation.h"
#include "PrivateEntries.h"
#include "ProcessAllocation.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessSchedulerScope.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "SlotConvergence.h"
#include "StaticSpecializationGuard.h"
#include "VPIGateDelays.h"
#include "WakeupCheck.h"
#include "talos/Runtime/ClockKernelReadySet.h"
#include "talos/Runtime/PromotionRangeIndex.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <numeric>
#include <optional>
#include <tuple>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

using namespace talos::process;
using namespace talos::runtime;

static uint32_t fanoutRoute(const talos_rt_static_fanout_entry &entry) {
  return entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK;
}

//===------------------------------------------------------------------===//
// Plan readiness: dirty static roots, actor readiness, and the deadline heap
//===------------------------------------------------------------------===//

static auto watchedRangeKey(const talos_rt_watched_range &range) {
  return std::tuple(range.static_state, range.edge, range.low_bit);
}

bool watchedRangesFit(const talos_rt_context *context,
                      const talos_rt_native_schedule_plan *plan) {
  for (uint64_t at = 0; at != plan->watched_range_count; ++at) {
    const talos_rt_watched_range &range = plan->watched_ranges[at];
    const NativeStaticState *state =
        findNativeStaticState(context, range.static_state);
    if (!state || range.edge > TALOS_RT_WAIT_CHANGE_TO_BITS ||
        range.bit_width == 0 || range.low_bit >= state->bitWidth ||
        range.bit_width > state->bitWidth - range.low_bit)
      return false;
    if (at == 0)
      continue;
    const talos_rt_watched_range &last = plan->watched_ranges[at - 1];
    if (watchedRangeKey(last) >= watchedRangeKey(range) ||
        (last.static_state == range.static_state && last.edge == range.edge &&
         last.low_bit + last.bit_width > range.low_bit))
      return false;
  }
  return true;
}

bool watchedRangeCovers(const talos_rt_context *context,
                        const talos_rt_wait_entry_v1 &entry) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  talos_rt_stable_handle_v1 handle;
  if (!plan || !plan->watched_range_count ||
      entry.edge > TALOS_RT_WAIT_CHANGE_TO_BITS ||
      entry.reserved == TALOS_RT_WAIT_WIDTH_MANAGED ||
      !talos_rt_stable_handle_decode(entry.stable_id, &handle) ||
      handle.kind != TALOS_RT_STABLE_HANDLE_STATIC || handle.offset < 0)
    return false;
  const uint64_t low = static_cast<uint64_t>(handle.offset);
  const NativeStaticState *state = findNativeStaticState(context, handle.id);
  if (!state || low >= state->bitWidth ||
      entry.reserved > state->bitWidth - low)
    return false;
  // An edge of a vector is an edge of its least significant bit (9.4.2).
  const uint64_t width =
      talos_rt_is_change_wait(entry.edge) ? entry.reserved : 1;
  const talos_rt_watched_range *begin = plan->watched_ranges;
  const talos_rt_watched_range *range =
      std::upper_bound(begin, begin + plan->watched_range_count,
                       std::tuple(handle.id, entry.edge, low),
                       [](const auto &key, const talos_rt_watched_range &row) {
                         return key < watchedRangeKey(row);
                       });
  if (range == begin)
    return false;
  --range;
  return range->static_state == handle.id && range->edge == entry.edge &&
         low - range->low_bit < range->bit_width &&
         width <= range->bit_width - (low - range->low_bit);
}

bool designWaitProven(const talos_rt_context *context,
                      talos_rt_suspend_kind kind,
                      const talos_rt_wait_record_v1 *record) {
  switch (kind) {
  case TALOS_RT_SUSPEND_NONE:
  case TALOS_RT_SUSPEND_DELAY:
  case TALOS_RT_SUSPEND_EVENT:
  case TALOS_RT_SUSPEND_AWAIT:
  case TALOS_RT_SUSPEND_JOIN:
  case TALOS_RT_SUSPEND_FOREVER:
  case TALOS_RT_SUSPEND_CHILDREN:
  case TALOS_RT_SUSPEND_MAILBOX:
  case TALOS_RT_SUSPEND_SEMAPHORE:
  case TALOS_RT_SUSPEND_EVENT_ORDER:
    return true;
  case TALOS_RT_SUSPEND_CHANGE:
  case TALOS_RT_SUSPEND_EDGE:
    break;
  default:
    return false;
  }
  if (!record || record->count == 0 ||
      (record->flags & ~kPlainSignalWaitFlags) != 0)
    return false;
  const talos_rt_wait_entry_v1 *entries = waitEntries(record);
  return std::all_of(entries, entries + record->count,
                     [&](const talos_rt_wait_entry_v1 &entry) {
                       return watchedRangeCovers(context, entry);
                     });
}

bool nativeStaticSpecializationEnvironmentClean(
    const talos_rt_context *context) {
  if (!context || !designWaitsServed(context) ||
      talos_rt_iff_reads_generated_state(context))
    return false;
  if (!context->activeComputedObserverWaiterCount &&
      !context->nativeDynamicSignalSubscriptions)
    return true;
  // The only asynchronously observed roots on this shared image are written
  // and published by individual port activations. No NBA can target them.
  // Keep the observer's own evaluation on its publication-time read path.
  return context->nativeSchedulePlan &&
         (context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS) &&
         context->stateValue.shared() && !context->observerDepth &&
         !context->observerForcesCanonicalPlane &&
         context->nativeDynamicSignalSubscriptions ==
             context->nativeComputedSignalSubscriptions;
}

// The calendar certificate covers the complete read sets of concurrent
// disable predicates. Their active subscriptions can coexist with generated
// fanout while the canonical publication image stays separate.
static bool nativeFanoutEnvironmentClean(const talos_rt_context *context) {
  if (nativeStaticSpecializationEnvironmentClean(context))
    return true;
  return context && context->nativeSchedulePlan &&
         (context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS) &&
         (!context->stateValue.shared() ||
          (context->nativeSchedulePlan->flags &
           TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS)) &&
         designWaitsServed(context) &&
         context->nativeDynamicSignalSubscriptions ==
             context->nativeComputedSignalSubscriptions &&
         !talos_rt_iff_reads_generated_state(context);
}

bool nativeAOTUpdatesReconciled(const talos_rt_context *context) {
  if (!context || context->nativeScheduleExternalWritePending ||
      context->nativeScheduleDirtyRootsPresent ||
      talos_rt_covergroup_strobe_work_unlocked(context) ||
      context->vpiObservationDemand)
    return false;
  // A held VPI put on a net (IEEE 1800-2023 38.34) marks its roots
  // persistently dirty, which the check above already sees.
  return !context->forceBitCount && !context->assignBitCount;
}

bool nativeAOTTransientBoundaryClean(const talos_rt_context *context) {
  return nativeAOTUpdatesReconciled(context) &&
         !(context->observedWriters && context->observedWriters->clockHandoff);
}

bool nativePeriodicAOTEnvironmentClean(const talos_rt_context *context) {
  if (!nativeAOTTransientBoundaryClean(context) ||
      context->programFinishPending ||
      (context->preponedSlotHooks & kNextStepSlotHook) ||
      talos_rt_iff_reads_generated_state(context))
    return false;
  if (!context->activeComputedObserverWaiterCount)
    return true;
  // Shared periodic execution enters Preponed before every edge and drains
  // the runtime regions before advancing time. Its certified, individually
  // published disable inputs therefore keep their ordinary subscriptions
  // throughout the clock loop (1800-2023 4.4.2, 16.5.1, 16.12).
  const auto *plan = context->nativeSchedulePlan;
  return plan && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS) &&
         context->stateValue.shared() && nativeFanoutEnvironmentClean(context);
}

static bool canUseScopedGeneratedEval(const talos_rt_context *context) {
  const auto *plan = context ? context->nativeSchedulePlan : nullptr;
  return plan && !context->nativeScheduleDeoptimized &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION) &&
         context->nativeScopedWrite &&
         !context->nativeScopedWrite->unscopedWritePending &&
         (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC |
                         TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL)) &&
         plan->timeslot_coordinator && !context->vpiObservationDemand &&
         !talos_rt_covergroup_strobe_work_unlocked(context) &&
         nativeStaticSpecializationEnvironmentClean(context);
}

static bool canUseRuntimeCalendarEval(const talos_rt_context *context) {
  const auto *plan = context ? context->nativeSchedulePlan : nullptr;
  return plan && !context->nativeScheduleDeoptimized &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
         ((!context->nativeScheduleStopAtCleanBoundary &&
           nativeAOTTransientBoundaryClean(context)) ||
          // Full-VPI coordinators guard each source owner independently.
          // A force/deposit changes addressing/scheduling proof, even with a
          // known value (IEEE 1800-2023 38.34, 10.6). Dirty owners use their
          // original fine executor; unrelated owners retain generated eval.
          canUseScopedGeneratedEval(context));
}

bool canUseStaticAOTFanout(const talos_rt_context *context) {
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  if (!plan || context->nativeScheduleDeoptimized || !context->execution)
    return false;
  bool specialized = plan->specialization_fast && *plan->specialization_fast;
  bool guarded = (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT) != 0;
  bool fanoutOwned = (plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT) ||
                     context->nativeScheduleGuardedFanoutActive ||
                     (guarded && specialized);
  if (!fanoutOwned && !guarded)
    return false;
  // IEEE 1800-2017 Clause 31.7 requires a timing condition to be sampled only
  // after its primary publication. Before periodic preparation proves that no
  // generated write can reach a runtime-owned primary, an eval island must use
  // the publishing fallback. A compile-certified runtime-calendar closure
  // instead checkpoints every runtime-observed writer (IEEE 1800-2023 4.6,
  // 9.4.2), so independent generated work need not wait for exclusive clock
  // ownership. FULLY_STATIC plans retain their existing path.
  bool needsCalendar =
      !fanoutOwned ||
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND) &&
       !context->nativeStaticEvalIslandCertified);
  if (needsCalendar) {
    if (cleanCalendarOwnsFanout<false>(context))
      return true;
    // Calendar admission includes a clean boundary or a scoped write proof.
    // One check supplies both the fanout and the island certificate.
    if (!canUseRuntimeCalendarEval(context))
      return false;
  } else if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION) &&
             !specialized && !nativeAOTTransientBoundaryClean(context) &&
             !canUseScopedGeneratedEval(context))
    return false;
  // The activation guard's fast flag already represents this same clean
  // environment and is invalidated synchronously on every writable-VPI
  // handover. Reuse it instead of rescanning empty runtime inventories at
  // every NBA root commit.
  return specialized || (!context->vpiObservationDemand &&
                         nativeFanoutEnvironmentClean(context));
}

//===----------------------------------------------------------------------===//
// One record for a pending wake
//
// A direct wait is one that generated code serves: its fanout row has the route
// DIRECT. One arrival of a process at such an event control has one record of
// its wake (IEEE 1800-2023 4.5, 9.4.2), the ready bit, whoever makes the
// change. The coordinator consumes the bits. Where it may not run, the runtime
// ends the use of the bits for the rest of the time step: each becomes the mark
// of its process (signalTriggered) before anything is selected.
//===----------------------------------------------------------------------===//

void deriveGeneratedIngress(talos_rt_context *context) {
  if (context->nativeSchedulePlan &&
      !context->nativeScheduleClockIngressPending &&
      generatedActivePending(context))
    context->nativeScheduleClockIngressPending = true;
}

bool generatedCommitsHideClockingEvents(const talos_rt_context *context) {
  return context->clockingEventOnNBARoot &&
         !(context->nativeSchedulePlan->flags &
           TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL);
}

bool coordinatorMayRun(const talos_rt_context *context) {
  return !context->nativeScheduleDeoptimized &&
         context->runtimeStepTime != context->schedulerTime &&
         ((context->nativeSchedulePlan->flags &
           TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
          (!generatedCommitsHideClockingEvents(context) &&
           canUseStaticAOTFanout(context)));
}

/// The waits that each ready bit stands for. A bit without a row of the fanout
/// belongs to a continuation inside a body: a #0, or an Active handoff. The bit
/// alone is the key, since all clock kernels of an eval plan share one ingress
/// array.
void collectReadyBits(talos_rt_context *context) {
  if (!context->readyBits.empty())
    return;
  const auto *plan = context->nativeSchedulePlan;
  auto &bits = context->readyBits;
  auto add = [&](uint32_t bit, uint32_t kernel, uint32_t slot,
                 uint32_t continuation) -> ReadyBit * {
    if (kernel >= plan->clock_kernel_count)
      return nullptr;
    if (bit >= bits.size())
      bits.resize(bit + 1);
    ReadyBit &entry = bits[bit];
    entry.kernel = kernel;
    assert(plan->clock_kernels[kernel].ingress_mask ==
               plan->clock_kernels[0].ingress_mask &&
           "the kernels of an eval plan share one ingress array");
    const std::pair wait{slot, continuation};
    if (std::find(entry.waits.begin(), entry.waits.end(), wait) ==
        entry.waits.end())
      entry.waits.push_back(wait);
    return &entry;
  };
  for (uint64_t index = 0; index != plan->fanout_entry_count; ++index)
    if (const auto &row = plan->fanout_entries[index];
        (row.reserved & TALOS_RT_FANOUT_ROUTE_MASK) == TALOS_RT_FANOUT_DIRECT)
      if (ReadyBit *entry =
              add(row.merged_bit, row.kernel, row.actor_slot, row.continuation))
        entry->hasRow = true;
  for (uint64_t index = 0; index != plan->merged_fragment_count; ++index)
    if (const auto &owner = plan->merged_fragments[index];
        owner.bit >= bits.size() || !bits[owner.bit].hasRow)
      if (ReadyBit *entry = add(owner.bit, owner.kernel, owner.actor_slot,
                                owner.continuation))
        entry->deferred |=
            (owner.flags & TALOS_RT_MERGED_FRAGMENT_DEFERRED) != 0;
}

static uint64_t &readyWord(talos_rt_context *context, uint32_t bit) {
  return context->nativeSchedulePlan
      ->clock_kernels[context->readyBits[bit].kernel]
      .ingress_mask[bit / 64];
}

bool isReady(const talos_rt_context *context, uint32_t bit) {
  const uint32_t kernel = context->readyBits[bit].kernel;
  return kernel != UINT32_MAX &&
         (context->nativeSchedulePlan->clock_kernels[kernel]
                  .ingress_mask[bit / 64] >>
              (bit % 64) &
          1);
}

ScheduledProcess *processAtWait(talos_rt_context *context,
                                std::pair<uint32_t, uint32_t> wait) {
  auto *actor = context->nativeScheduleActors[wait.first];
  const size_t index = context->nativeScheduleActorIndices[wait.first];
  if (!actor || index >= context->scheduledProcesses.size() ||
      actor->continuation != wait.second ||
      context->scheduledProcesses[index].instance != actor)
    return nullptr;
  return &context->scheduledProcesses[index];
}

bool generatedBodySuspended(talos_rt_context *context) {
  collectReadyBits(context);
  for (uint32_t bit = 0; bit != context->readyBits.size(); ++bit) {
    const ReadyBit &entry = context->readyBits[bit];
    if (!entry.hasRow && !entry.deferred && isReady(context, bit) &&
        std::none_of(entry.waits.begin(), entry.waits.end(),
                     [&](auto wait) { return processAtWait(context, wait); }))
      return true;
  }
  return false;
}

talos_rt_status endReadyBitsUnlocked(talos_rt_context *context) {
  collectReadyBits(context);
  for (uint32_t bit = 0; bit != context->readyBits.size(); ++bit) {
    if (!isReady(context, bit))
      continue;
    readyWord(context, bit) &= ~(uint64_t{1} << (bit % 64));
    // The bit of a process that does not wait there is no activation (9.4.2).
    for (auto wait : context->readyBits[bit].waits) {
      ScheduledProcess *process = processAtWait(context, wait);
      if (!process || signalWaitWoken(*process))
        continue;
      process->signalTriggered = true;
      if (process->signalLatch)
        process->signalLatch->triggered = true;
      if (!markNativeAOTActorReadyUnlocked(context, wait.first))
        return TALOS_RT_INVALID_CONTINUATION;
    }
  }
  context->nativeScheduleClockIngressPending = false;
  context->nativeScheduleCoordinatorYielded = false;
  // Once per time step: the coordinator does not run again in this one, so the
  // two sides cannot take turns in it without end, and without a VPI client its
  // bodies need not ask for assignments in the queue.
  context->runtimeStepTime = context->schedulerTime;
  context->runtimeAloneTime = context->schedulerTime;
  // Generated code captures nothing more in this step. What it has captured
  // comes before what the runtime assigns from here on (4.6(b), 10.4.2), so it
  // goes to the runtime's queue, whatever kind of plan this is.
  beginOrderedNBAsUnlocked(context);
  const talos_rt_status status = takeOverGeneratedNBAsUnlocked(context);
  if (status == TALOS_RT_OK && context->wakeupCheck) [[unlikely]]
    return talos_rt_check_captures_queued_unlocked(context);
  return status;
}

void recordSelfWakeUnlocked(talos_rt_context *context,
                            ScheduledProcess &process) {
  const auto *plan = context->nativeSchedulePlan;
  if (!process.signalTriggered || !plan || context->nativeScheduleDeoptimized ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) ||
      process.aotActorSlot == UINT32_MAX)
    return;
  collectReadyBits(context);
  const std::pair wait{process.aotActorSlot, process.instance->continuation};
  for (uint32_t bit = 0; bit != context->readyBits.size(); ++bit) {
    const ReadyBit &entry = context->readyBits[bit];
    if (!entry.hasRow || std::find(entry.waits.begin(), entry.waits.end(),
                                   wait) == entry.waits.end())
      continue;
    process.signalTriggered = false;
    talos::runtime::publishClockKernelReady(plan->clock_kernels[entry.kernel],
                                            bit);
    context->nativeScheduleClockIngressPending = true;
    return;
  }
}

// Whether generated code may write a bit that `subscription` waits on.
template <typename Subscription>
static bool readsGeneratedWrite(const GeneratedWriteRanges &generatedWrites,
                                const Subscription &subscription) {
  uint32_t staticID = 0;
  int64_t offset = 0;
  return decodeNativeStatic(subscription.stableID, staticID, offset) &&
         offset >= 0 &&
         generatedWrites.overlaps(staticID, static_cast<uint64_t>(offset),
                                  std::max<uint64_t>(subscription.bitWidth, 1));
}

bool nativeClockOccurrencePrimaryReadsGeneratedState(
    const talos_rt_context *context,
    const GeneratedWriteRanges &generatedWrites) {
  if (!context || !context->clockOccurrences || generatedWrites.empty())
    return false;
  for (const auto &[logicalToken, subscriptions] :
       context->clockOccurrences->subscriptions) {
    (void)logicalToken;
    for (const auto &subscription : subscriptions)
      if (subscription && readsGeneratedWrite(generatedWrites, *subscription))
        return true;
  }
  return false;
}

bool canUseIndexedExternalAOTFanout(const talos_rt_context *context) {
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  return plan &&
         ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND) == 0 ||
          context->nativeStaticEvalIslandCertified ||
          canUseRuntimeCalendarEval(context)) &&
         (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                         TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT)) != 0 &&
         !context->nativeScheduleDeoptimized &&
         ((!context->nativeScheduleExternalWritePending &&
           !context->nativeScheduleDirtyRootsPresent) ||
          canUseScopedGeneratedEval(context)) &&
         !context->nativeScheduleNodes.empty() &&
         context->nativeScheduleReadyNodes.wordCount() != 0 &&
         nativeFanoutEnvironmentClean(context);
}

bool staticNBARootNeedsTransitions(const talos_rt_context *context,
                                   uint32_t rootIndex) {
  return !canUseStaticAOTFanout(context) ||
         rootIndex >= context->staticNBARootHasFanout.size() ||
         context->staticNBARootHasFanout[rootIndex] != 0 ||
         rootIndex >= context->nativeScheduleNBARootCount ||
         // The plan's fanout has no row for a wait that the runtime owns
         // (IEEE 1800-2023 9.4.2).
         staticSignalObjectWatched(
             context,
             context->nativeScheduleNBARoots[rootIndex].static_state) ||
         staticSignalHasProceduralPathSource(
             context,
             context->nativeScheduleNBARoots[rootIndex].static_state) ||
         talos_rt_coverage_tracks_static_state_unlocked(
             context,
             context->nativeScheduleNBARoots[rootIndex].static_state) ||
         (context->saif &&
          talos_rt_saif_tracks_static_state_unlocked(
              context,
              context->nativeScheduleNBARoots[rootIndex].static_state));
}

// A root an external write or an override left dirty: its current value is
// the runtime's copy until reconciled to the generated planes.
bool nativeStaticRootMarkedDirty(const talos_rt_context *context,
                                 uint32_t staticState) {
  auto dirty = [staticState](const std::vector<uint64_t> &mask,
                             const std::unordered_set<uint32_t> &sparse) {
    uint64_t word = staticState / 64;
    return word < mask.size()
               ? (mask[word] & (uint64_t{1} << (staticState % 64))) != 0
               : sparse.find(staticState) != sparse.end();
  };
  return context->nativeScheduleDirtyRootsPresent &&
         (dirty(context->nativeScheduleTransientDirtyMask,
                context->nativeScheduleTransientDirtyRoots) ||
          dirty(context->nativeSchedulePersistentDirtyMask,
                context->nativeSchedulePersistentDirtyRoots));
}

bool nativeStaticRootDirty(const talos_rt_context *context,
                           uint32_t staticState) {
  return (context->observedWriters &&
          context->observedWriters->rootUsers.count(staticState)) ||
         nativeStaticRootMarkedDirty(context, staticState);
}

void markNativeDirtyRootUnlocked(talos_rt_context *context, uint32_t id,
                                 bool persistent) {
  auto &dirty = persistent ? context->nativeSchedulePersistentDirtyRoots
                           : context->nativeScheduleTransientDirtyRoots;
  auto &mask = persistent ? context->nativeSchedulePersistentDirtyMask
                          : context->nativeScheduleTransientDirtyMask;
  auto &summary = persistent ? context->nativeSchedulePersistentDirtySummary
                             : context->nativeScheduleTransientDirtySummary;
  dirty.insert(id);
  uint32_t word = id / 64;
  if (word < mask.size()) {
    mask[word] |= uint64_t{1} << (id % 64);
    uint32_t summaryWord = word / 64;
    if (summaryWord < summary.size())
      summary[summaryWord] |= uint64_t{1} << (word % 64);
  }
  context->nativeScheduleDirtyRootsPresent = true;
  // The generated loop cannot compare what monitors read (currentPlanes).
  if (context->slotWatches.count)
    context->slotWatches.pending |= kMonitorPendingRead;
  if (context->observedWriters)
    context->observedWriters->revokeOwnerGuard();
  // The root's owners leave native execution before the write is published.
  talos_rt_owner_revocation_root_changed_unlocked(context, id, "dirty");
  talos_rt_owner_revocation_refresh_unlocked(context, "dirty");
  refreshStateSlowRootUnlocked(context, id);
}

void clearNativeDirtyRootUnlocked(talos_rt_context *context, uint32_t id,
                                  bool persistent) {
  auto &dirty = persistent ? context->nativeSchedulePersistentDirtyRoots
                           : context->nativeScheduleTransientDirtyRoots;
  auto &mask = persistent ? context->nativeSchedulePersistentDirtyMask
                          : context->nativeScheduleTransientDirtyMask;
  auto &summary = persistent ? context->nativeSchedulePersistentDirtySummary
                             : context->nativeScheduleTransientDirtySummary;
  dirty.erase(id);
  uint32_t word = id / 64;
  if (word < mask.size()) {
    mask[word] &= ~(uint64_t{1} << (id % 64));
    uint32_t summaryWord = word / 64;
    if (mask[word] == 0 && summaryWord < summary.size())
      summary[summaryWord] &= ~(uint64_t{1} << (word % 64));
  }
  talos_rt_owner_revocation_root_changed_unlocked(context, id, "clean");
  refreshStateSlowRootUnlocked(context, id);
}

void invalidateNativeStaticSpecializationFastUnlocked(
    talos_rt_context *context) {
  if (context && context->observedWriters)
    context->observedWriters->revokeOwnerGuard();
  if (context && context->nativeStateSpecializationFast)
    *context->nativeStateSpecializationFast = 0;
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  if (!plan || !plan->specialization_fast)
    return;
  *plan->specialization_fast = 0;
}

bool queuedDesignWaitsServed(const talos_rt_context *context) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  return plan &&
         (plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
         context->stateValue.shared() && context->stateUnknown.shared();
}

void noteDesignTaskQueuedUnlocked(talos_rt_context *context) {
  if (context->nativeSchedulePlan)
    invalidateNativeStaticSpecializationFastUnlocked(context);
}

void noteDesignWaitUnlocked(talos_rt_context *context,
                            ScheduledDesignTask &task,
                            talos_rt_suspend_kind kind,
                            const talos_rt_wait_record_v1 *record) {
  const bool unproven = !designWaitProven(context, kind, record);
  if (unproven == task.unprovenWait)
    return;
  task.unprovenWait = unproven;
  if (!unproven) {
    --context->unprovenDesignTasks;
    return;
  }
  ++context->unprovenDesignTasks;
  noteDesignTaskQueuedUnlocked(context);
}

void noteDesignTaskEndUnlocked(talos_rt_context *context,
                               ScheduledDesignTask &task) {
  if (std::exchange(task.unprovenWait, false))
    --context->unprovenDesignTasks;
}

/// Revokes a proof. A cached FAILED scan is also reset: some reports cover a
/// footprint that only may have become X/Z, so the write may have cleared it.
static void invalidatePromotionCertificate(
    const talos_rt_native_promotion_certificate &certificate) {
  if (certificate.latch || certificate.route_slot) {
    if (certificate.latch)
      *certificate.latch = TALOS_RT_PROMOTION_LATCH_UNKNOWN;
    if (certificate.word)
      *certificate.word |= certificate.mask;
    if (certificate.route_slot)
      std::memcpy(certificate.route_slot, &certificate.fallback,
                  sizeof(certificate.fallback));
  } else if (certificate.word) {
    *certificate.word &= ~certificate.mask;
  }
}

static void recheckPromotionCertificate(
    const talos_rt_native_promotion_certificate &certificate) {
  // An unproven latch is UNKNOWN or a cached FAILED scan. A recheck reports
  // that some bit became known, so a cached failure must scan again.
  bool failed =
      certificate.latch && *certificate.latch != TALOS_RT_PROMOTION_LATCH_KNOWN;
  if (failed)
    *certificate.latch = TALOS_RT_PROMOTION_LATCH_UNKNOWN;
  if (certificate.route_slot) {
    talos_rt_native_promotion_invalidate selected;
    std::memcpy(&selected, certificate.route_slot, sizeof(selected));
    failed = selected == certificate.fallback;
  }
  if (failed && certificate.word)
    *certificate.word |= certificate.mask;
}

extern "C" void talos_rt_v1_native_promotion_invalidate_ranges(
    const talos_rt_native_promotion_dependency *dependencies,
    uint64_t dependencyCount,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate invalidateAggregate,
    uint64_t bitOffset, uint64_t bitWidth) {
  bool affected = false;
  visitPromotionRangeDependencies(
      dependencies, dependencyCount, bitOffset, bitWidth, [&](uint64_t id) {
        invalidatePromotionCertificate(certificates[id]);
        affected = true;
      });
  if (affected)
    invalidateAggregate();
}

extern "C" void talos_rt_v1_native_promotion_recheck_ranges(
    const talos_rt_native_promotion_dependency *dependencies,
    uint64_t dependencyCount,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate requestRecheck, uint64_t bitOffset,
    uint64_t bitWidth) {
  bool affected = false;
  visitPromotionRangeDependencies(
      dependencies, dependencyCount, bitOffset, bitWidth, [&](uint64_t id) {
        recheckPromotionCertificate(certificates[id]);
        affected = true;
      });
  if (affected)
    requestRecheck();
}

extern "C" void talos_rt_v1_native_promotion_invalidate_buckets(
    const uint32_t *starts, const uint64_t *records, uint64_t bucketCount,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate invalidateAggregate,
    uint64_t bitOffset, uint64_t bitWidth) {
  bool affected = false;
  visitPromotionBucketDependencies(
      starts, records, bucketCount, bitOffset, bitWidth, [&](uint64_t id) {
        invalidatePromotionCertificate(certificates[id]);
        affected = true;
      });
  if (affected)
    invalidateAggregate();
}

extern "C" void talos_rt_v1_native_promotion_recheck_buckets(
    const uint32_t *starts, const uint64_t *records, uint64_t bucketCount,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate requestRecheck, uint64_t bitOffset,
    uint64_t bitWidth) {
  bool affected = false;
  visitPromotionBucketDependencies(
      starts, records, bucketCount, bitOffset, bitWidth, [&](uint64_t id) {
        recheckPromotionCertificate(certificates[id]);
        affected = true;
      });
  if (affected)
    requestRecheck();
}

namespace {
/// X/Z bits of the unknown plane in [begin, end).
uint64_t countUnknownBits(const uint8_t *plane, uint64_t begin, uint64_t end) {
  uint64_t count = 0;
  while (begin < end && begin % 64) {
    count += (plane[begin / 8] >> (begin % 8)) & 1;
    ++begin;
  }
  for (; begin + 64 <= end; begin += 64) {
    uint64_t word;
    std::memcpy(&word, plane + begin / 8, sizeof(word));
    count += static_cast<uint64_t>(__builtin_popcountll(word));
  }
  for (; begin < end; ++begin)
    count += (plane[begin / 8] >> (begin % 8)) & 1;
  return count;
}

/// With TALOS_RT_VERIFY_PROMOTION_SLICES, the plan's slice counts are checked
/// against the unknown plane when the program exits, after every publication
/// has run (a generated activation publishes its stores after the whole
/// batch). Designs with conservative writers (VPI, force) may legitimately
/// overcount; the check is for exact designs.
void registerPromotionSliceCheck(
    const talos_rt_native_promotion_slices *slices) {
  static const talos_rt_native_promotion_slices *registered = nullptr;
  if (registered || !std::getenv("TALOS_RT_VERIFY_PROMOTION_SLICES"))
    return;
  registered = slices;
  std::atexit([] {
    for (uint64_t slice = 0; slice != registered->count; ++slice) {
      uint64_t expected =
          countUnknownBits(registered->unknown, registered->ranges[2 * slice],
                           registered->ranges[2 * slice + 1]);
      if (registered->counts[slice] == expected)
        continue;
      std::fprintf(stderr,
                   "talos: promotion slice %llu holds %llu X/Z bits, counted "
                   "%llu\n",
                   static_cast<unsigned long long>(slice),
                   static_cast<unsigned long long>(expected),
                   static_cast<unsigned long long>(registered->counts[slice]));
      std::abort();
    }
  });
}

/// Adds `bits` X/Z bits to `slice` (or removes them) and acts on its
/// dependents. Bits reported X/Z always invalidate them: some writers report
/// a footprint that only may have become X/Z, and a recount can see stores
/// not yet published, so a count can exceed the plane's. Counts therefore
/// gate only the recheck of pending dependents: once a slice's count reaches
/// zero, they become eligible, and their readiness scans, which read the
/// plane, decide. A wrong count can delay that recheck but never keep an
/// invalid proof (IEEE 1800-2023 6.3.1). A dependent whose last scan failed
/// is rescanned after every recovery, whatever the count, so a wrong count
/// cannot pin it to its four-state body. Returns whether any certificate was
/// touched.
bool adjustPromotionSlice(
    const talos_rt_native_promotion_slices &slices, uint64_t slice,
    const talos_rt_native_promotion_certificate *certificates, uint64_t bits,
    bool becameUnknown) {
  uint64_t &count = slices.counts[slice];
  uint64_t old = count;
  // Clamped: an overcount (see above) can meet exact removals.
  count = becameUnknown ? old + bits : (old > bits ? old - bits : 0);
  bool transition = becameUnknown ? bits != 0 : old != 0 && count == 0;
  bool recovered = !becameUnknown && bits != 0;
  if (!transition && !recovered)
    return false;
  bool touched = false;
  for (uint64_t index = slices.starts[slice]; index != slices.starts[slice + 1];
       ++index) {
    const auto &certificate = certificates[slices.dependents[index]];
    if (becameUnknown) {
      invalidatePromotionCertificate(certificate);
    } else if (transition ||
               (certificate.latch &&
                *certificate.latch == TALOS_RT_PROMOTION_LATCH_FAILED)) {
      recheckPromotionCertificate(certificate);
    } else {
      continue;
    }
    touched = true;
  }
  return touched;
}
} // namespace

extern "C" void talos_rt_v1_native_promotion_slices_adjust(
    const talos_rt_native_promotion_slices *slices,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate aggregate, uint64_t bitOffset,
    uint64_t bitWidth, uint32_t becameUnknown) {
  uint64_t end =
      bitOffset > UINT64_MAX - bitWidth ? UINT64_MAX : bitOffset + bitWidth;
  // The first slice ending after bitOffset.
  uint64_t low = 0, high = slices->count;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (slices->ranges[2 * middle + 1] <= bitOffset)
      low = middle + 1;
    else
      high = middle;
  }
  bool affected = false;
  for (uint64_t slice = low;
       slice != slices->count && slices->ranges[2 * slice] < end; ++slice) {
    uint64_t first = std::max(slices->ranges[2 * slice], bitOffset);
    uint64_t last = std::min(slices->ranges[2 * slice + 1], end);
    affected |= adjustPromotionSlice(*slices, slice, certificates, last - first,
                                     becameUnknown != 0);
  }
  if (affected)
    aggregate();
}

extern "C" void talos_rt_v1_native_promotion_slices_recount(
    const talos_rt_native_promotion_slices *slices) {
  registerPromotionSliceCheck(slices);
  for (uint64_t slice = 0; slice != slices->count; ++slice)
    slices->counts[slice] =
        countUnknownBits(slices->unknown, slices->ranges[2 * slice],
                         slices->ranges[2 * slice + 1]);
}

extern "C" void talos_rt_v1_native_promotion_publish_window(
    const uint64_t *records, uint64_t recordCount,
    const talos_rt_native_promotion_certificate *certificates,
    talos_rt_native_promotion_invalidate invalidateAggregate,
    talos_rt_native_promotion_invalidate requestRecheck, uint64_t changed,
    uint64_t unknown, const talos_rt_native_promotion_slices *slices) {
  constexpr uint64_t kSlice = uint64_t{1} << 63;
  // IEEE 1800-2023 6.3.1: a bit that became X/Z can break a two-state proof;
  // one that became known can only make a failed proof eligible again.
  uint64_t lost = changed & unknown;
  uint64_t gained = changed & ~unknown;
  if (lost) {
    bool affected = false;
    for (uint64_t index = 0; index != recordCount; ++index) {
      uint64_t mask = records[2 * index] & lost, id = records[2 * index + 1];
      if (!mask)
        continue;
      if (id & kSlice) {
        affected |= adjustPromotionSlice(
            *slices, id & ~kSlice, certificates,
            static_cast<uint64_t>(__builtin_popcountll(mask)), true);
        continue;
      }
      invalidatePromotionCertificate(certificates[id]);
      affected = true;
    }
    if (affected)
      invalidateAggregate();
  }
  if (gained) {
    bool affected = false;
    for (uint64_t index = 0; index != recordCount; ++index) {
      uint64_t mask = records[2 * index] & gained, id = records[2 * index + 1];
      if (!mask)
        continue;
      if (id & kSlice) {
        affected |= adjustPromotionSlice(
            *slices, id & ~kSlice, certificates,
            static_cast<uint64_t>(__builtin_popcountll(mask)), false);
        continue;
      }
      recheckPromotionCertificate(certificates[id]);
      affected = true;
    }
    if (affected)
      requestRecheck();
  }
}

void invalidateNativeTwoStatePromotionUnlocked(talos_rt_context *context) {
  markNativeUnknownAllUnlocked(context);
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  if (plan && plan->promotion_invalidate)
    plan->promotion_invalidate();
}

void invalidateNativeTwoStatePromotionRangeUnlocked(talos_rt_context *context,
                                                    uint64_t bitOffset,
                                                    uint64_t bitWidth) {
  markNativeUnknownRangeUnlocked(context, bitOffset, bitWidth);
  const auto *plan = context ? context->nativeSchedulePlan : nullptr;
  if (!plan || bitWidth == 0)
    return;
  if (plan->promotion_invalidate_range && bitOffset <= plan->state_bit_count &&
      bitWidth <= plan->state_bit_count - bitOffset) {
    plan->promotion_invalidate_range(bitOffset, bitWidth);
    return;
  }
  // An unknown/unrepresentable footprint cannot support a scoped proof.
  invalidateNativeTwoStatePromotionUnlocked(context);
}

void publishNativeKnownnessChangeUnlocked(
    const talos_rt_native_schedule_plan *plan, uint64_t bitOffset,
    uint64_t bitWidth, uint64_t oldUnknown, uint64_t newUnknown) {
  if (!plan || bitWidth == 0)
    return;
  if (bitWidth > 64 || bitOffset > plan->state_bit_count ||
      bitWidth > plan->state_bit_count - bitOffset) {
    if (plan->promotion_invalidate)
      plan->promotion_invalidate();
    return;
  }
  uint64_t changed = (oldUnknown ^ newUnknown) & packedWidthMask(bitWidth);
  if (!changed)
    return;
  uint64_t lost = changed & newUnknown;
  uint64_t recovered = changed & oldUnknown;
  if ((lost && !plan->promotion_invalidate_range) ||
      (recovered && !plan->promotion_recheck_range)) {
    if (plan->promotion_invalidate)
      plan->promotion_invalidate();
    return;
  }
  auto publish = [&](uint64_t mask,
                     talos_rt_native_promotion_invalidate_range hook) {
    while (mask) {
      unsigned first = static_cast<unsigned>(__builtin_ctzll(mask));
      uint64_t inverted = ~(mask >> first);
      unsigned width =
          inverted ? static_cast<unsigned>(__builtin_ctzll(inverted)) : 64;
      hook(bitOffset + first, width);
      // Unsigned wrap also handles a run through bit 63 or a full word.
      mask &= mask + (uint64_t{1} << first);
    }
  };
  publish(lost, plan->promotion_invalidate_range);
  publish(recovered, plan->promotion_recheck_range);
}

static bool fanoutIndexOwnsWait(const talos_rt_context *context,
                                uint32_t actorSlot, uint32_t continuation) {
  const auto &starts = context->nativeScheduleOwnedWaitStarts;
  if (size_t{actorSlot} + 1 >= starts.size())
    return false;
  const auto waits = context->nativeScheduleOwnedWaits.begin();
  return std::binary_search(waits + starts[actorSlot],
                            waits + starts[actorSlot + 1], continuation);
}

void indexFanoutOwnedWaitsUnlocked(talos_rt_context *context,
                                   const talos_rt_native_schedule_plan *plan,
                                   const talos_rt_static_fanout_entry *entries,
                                   uint64_t count) {
  auto &starts = context->nativeScheduleOwnedWaitStarts;
  auto &waits = context->nativeScheduleOwnedWaits;
  auto &indices = context->nativePeriodicOwnedFanoutIndices;
  auto &ranges = context->nativePeriodicRuntimeFanoutRanges;
  starts.assign(size_t{plan->actor_capacity} + 1, 0);
  waits.clear();
  indices.clear();
  ranges.clear();
  if (!(plan->flags & (TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                       TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT)))
    return;
  // In a runtime calendar, a runtime row without a rank stands for a wait that
  // the runtime owns.
  const bool calendar =
      plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
  std::vector<std::pair<uint32_t, uint32_t>> owned;
  for (uint64_t index = 0; index != count; ++index) {
    const talos_rt_static_fanout_entry &entry = entries[index];
    if (entry.actor_slot < plan->actor_capacity &&
        (!calendar || fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT ||
         (entry.reserved &
          (TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_DYNAMIC_WATCH))))
      owned.emplace_back(entry.actor_slot, entry.continuation);
  }
  std::sort(owned.begin(), owned.end());
  owned.erase(std::unique(owned.begin(), owned.end()), owned.end());
  waits.reserve(owned.size());
  for (auto [slot, continuation] : owned) {
    waits.push_back(continuation);
    ++starts[size_t{slot} + 1];
  }
  std::partial_sum(starts.begin(), starts.end(), starts.begin());

  if (!(plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC))
    return;
  ranges.resize(context->nativeScheduleStaticStateIndex.size());
  for (uint64_t index = 0; index != count; ++index) {
    const talos_rt_static_fanout_entry &entry = entries[index];
    if (fanoutRoute(entry) != TALOS_RT_FANOUT_RUNTIME ||
        !fanoutIndexOwnsWait(context, entry.actor_slot, entry.continuation))
      continue;
    if (entry.static_state >= ranges.size())
      ranges.resize(size_t{entry.static_state} + 1);
    auto &[first, last] = ranges[entry.static_state];
    if (first == last)
      first = indices.size();
    indices.push_back(index);
    last = indices.size();
  }
}

// Whether static fanout wakes the wait an actor holds at `continuation`, so
// that the wait has no runtime subscription. That holds from the installation
// of the plan until it is given up, whoever publishes a change: generated code
// sets the ready bit of the row, and the runtime walks the same rows
// (wakeStaticFanoutUnlocked).
bool talos_rt_static_fanout_owns_continuation_unlocked(
    const talos_rt_context *context, uint32_t actorSlot,
    uint32_t continuation) {
  return !context->nativeScheduleDeoptimized &&
         fanoutIndexOwnsWait(context, actorSlot, continuation);
}

bool talos_rt_static_fanout_owns_wait_unlocked(
    const talos_rt_context *context, const ScheduledProcess &process) {
  return process.aotActorSlot != UINT32_MAX && process.instance &&
         talos_rt_static_fanout_owns_continuation_unlocked(
             context, process.aotActorSlot, process.instance->continuation);
}

static void splitNativePublicationImageUnlocked(talos_rt_context *context) {
  if (context->stateValue.shared()) {
    TALOS_RT_TRY {
      CanonicalPlane value(context->stateValue), unknown(context->stateUnknown);
      context->stateValue.swap(value);
      context->stateUnknown.swap(unknown);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    }
    TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_INVALID_DESIGN; }
  }
  if (context->nativeRangeSync)
    context->nativeRangeSync->invalidate();
  // Changing the publication backing invalidates the fast path. The
  // mutation's ordinary write hooks still handle its value-domain effects.
  invalidateNativeStaticSpecializationFastUnlocked(context);
  context->nativeStaticEvalIslandCertified = false;
}

void talos_rt_aot_observation_demand_changed_unlocked(talos_rt_context *context,
                                                      bool active) {
  if (!context || context->vpiObservationDemand == active)
    return;
  context->vpiObservationDemand = active;
  if (context->slotWatches.count)
    context->slotWatches.pending |= kMonitorPendingRead;
  talos_rt_owner_revocation_refresh_unlocked(context,
                                             active ? "observe" : "unobserve");
  if (!active)
    return;
  splitNativePublicationImageUnlocked(context);
  // A live lease takes over publication.
  context->nativeScheduleGuardedFanoutActive = false;
}

[[gnu::cold]] talos_rt_status
talos_rt_aot_prepare_vpi_mutation_unlocked(talos_rt_context *context) {
  if (context->nativeStateSharingRevokedByVPI ||
      context->schedulerStatus != TALOS_RT_OK)
    return context->schedulerStatus;

  const bool wasShared = context->stateValue.shared();
  if (context->nativeStateSharingAllowed || wasShared) {
    splitNativePublicationImageUnlocked(context);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    // Clean generated code can still publish on separated planes.
    context->nativeScheduleGuardedFanoutActive &=
        nativeAOTTransientBoundaryClean(context) &&
        nativeStaticSpecializationEnvironmentClean(context);
  }
  if (context->nativeRangeSync)
    context->nativeRangeSync->invalidate();
  // This also forbids binding at plan installation or rejoining after a
  // temporary read lease ends. The mutation keeps its regular write guards.
  context->nativeStateSharingAllowed = false;
  context->nativeStateSharingRevokedByVPI = true;
  if (context->signalDiagnosticsEnabled)
    std::fprintf(
        stderr, "talos-vpi-sharing-revoked time=%" PRIu64 " shared-before=%u\n",
        context->schedulerTime, static_cast<unsigned>(wasShared));
  return TALOS_RT_OK;
}

// Hand the plan's planes back to generated code after the runtime has run on
// them. They hold the current value of every clean root (see the rejoin in
// refreshNativeStaticSpecializationFastUnlocked), and the runtime's own copy,
// when the two are not shared, can be older. Carry over the dirty roots only,
// then bring that copy current. Copying it over the planes instead would undo
// a store that generated code made after the runtime's last import, for
// example a clock edge a process waits for (IEEE 1800-2023 4.5, 9.4.2).
static bool
handBackNativeStatePlanesUnlocked(talos_rt_context *context,
                                  const talos_rt_native_schedule_plan *plan) {
  if (!context->stateValue.shared() &&
      !reconcileNativeDirtyRootsToPlanesUnlocked(context, plan))
    return false;
  return importNativeStatePlanesUnlocked(context, plan->state_value,
                                         plan->state_unknown,
                                         plan->state_bit_count);
}

// Make the generated planes the runtime's image again while value change
// callbacks are active. As without them, every runtime store of a clean root
// has reached those planes (refreshNativeStaticSpecializationFastUnlocked);
// what a watch adds is that its writers publish. So nothing may be on its way
// that was captured, staged or held apart from the planes:
// - the plan is scoped: a watched writer publishes each change instead of
//   marking its root dirty, and no write of unknown footprint is pending;
// - no write, dirty root, force, assign, held net or observation lease is
//   left (nativeAOTUpdatesReconciled);
// - no NBA update is staged: no coordinator runs or has yielded, no owner
//   group finishes one on its source route, no commit is being captured;
// - no other consumer keeps values of its own;
// - the planes hold the last published value of every watched object, so that
//   its next change is compared with what the callbacks have seen (IEEE
//   1800-2023 38.36.1, lrm-2023.txt:74046).
static void rejoinWatchedPlanesUnlocked(talos_rt_context *context) {
  const auto &observed = *context->observedWriters;
  const auto *scope = context->nativeScopedWrite.get();
  if (!scope || scope->unscopedWritePending ||
      context->nativeScheduleDeoptimized || context->activeNativeProcess ||
      context->nativeScheduleCoordinatorRunning ||
      context->nativeScheduleCoordinatorYielded ||
      vpiNBACaptureHasStagingUnlocked(context) ||
      context->staticNBASlowRootsPresent ||
      talos_rt_owner_revocation_has_staging_unlocked(context) ||
      !nativeAOTUpdatesReconciled(context) ||
      !context->netDepositHolds.empty() ||
      !staticOnlyPublicationEnvironment(context) ||
      !nativeStaticSpecializationEnvironmentClean(context) ||
      !(context->nativeScheduleRunning || canUseRuntimeCalendarEval(context)) ||
      !observed.planesHoldPublished || !observed.planesHoldPublished(context))
    return;
  context->stateValue.bind(context->nativeStateValue,
                           context->stateValue.size());
  context->stateUnknown.bind(context->nativeStateUnknown,
                             context->stateUnknown.size());
  if (context->signalDiagnosticsEnabled)
    std::fprintf(stderr, "talos-vpi-sharing-rejoined time=%" PRIu64 "\n",
                 context->schedulerTime);
}

void refreshNativeStaticSpecializationFastUnlocked(talos_rt_context *context) {
  if (context && context->nativeStateSpecializationFast &&
      !context->nativeSchedulePlan) {
    if (*context->nativeStateSpecializationFast != 0)
      return;
    // Generic fragments always publish through the shared scheduler. Their
    // addressing proof needs no closed actor inventory or AOT plan. A force
    // or procedural assign still owns its bits (LRM 10.6.1/10.6.2), and an
    // observer's captured view must not be replaced with the live plane.
    // A held VPI put on a net (38.34) likewise keeps its drives on the store
    // path that can leave the held bits alone.
    *context->nativeStateSpecializationFast =
        !context->observerForcesCanonicalPlane && context->observerDepth == 0 &&
        !context->vpiObservationDemand && !context->observedWriters &&
        !context->forceBitCount && !context->assignBitCount &&
        context->netDepositHolds.empty();
    return;
  }
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  if (plan && context->nativeStateSpecializationFast) {
    // IEEE 1800-2023 4.6: ordered NBAs constrain commit order, not direct
    // addressing of the current publication image. Keep this proof separate
    // from the NBA accumulator lease; VPI intervention invalidates both.
    *context->nativeStateSpecializationFast =
        !context->observedWriters && context->nativeStateSharingAllowed &&
        context->stateValue.shared() && !context->nativeScheduleDeoptimized &&
        !context->observerForcesCanonicalPlane && !context->observerDepth &&
        !hasDesignTask(context) && nativeAOTTransientBoundaryClean(context) &&
        nativeStaticSpecializationEnvironmentClean(context) &&
        (context->nativeScheduleRunning || canUseRuntimeCalendarEval(context));
  }
  if (!plan || !plan->specialization_fast ||
      (*plan->specialization_fast != 0 &&
       (!context->nativeStateSharingAllowed || context->stateValue.shared())))
    return;
  if (context->observedWriters) {
    *plan->specialization_fast = 0;
    if (context->nativeStateSharingAllowed && !context->stateValue.shared())
      rejoinWatchedPlanesUnlocked(context);
    return;
  }
  bool slowNBA = context->staticNBASlowRootsPresent;
  // IEEE 1800-2023 4.5-4.6, 38.34: a reconciled runtime checkpoint can
  // use the same addressing proof when both tiers share the publication
  // image. Intervention still invalidates the flag before changing state.
  bool sharedCalendar = context->nativeStateSharingAllowed &&
                        context->stateValue.shared() &&
                        canUseRuntimeCalendarEval(context);
  *plan->specialization_fast =
      (context->nativeScheduleRunning || sharedCalendar) &&
              !hasDesignTask(context) && !context->nativeScheduleDeoptimized &&
              !context->vpiObservationDemand &&
              !context->nativeScheduleExternalWritePending &&
              !context->nativeScheduleDirtyRootsPresent && !slowNBA &&
              (!context->nativeStateSharingAllowed ||
               context->stateValue.shared() ||
               (!context->activeNativeProcess && !context->observerDepth &&
                !context->observerForcesCanonicalPlane)) &&
              nativeStaticSpecializationEnvironmentClean(context)
          ? 1
          : 0;
  if (*plan->specialization_fast && context->nativeStateSharingAllowed &&
      !context->stateValue.shared() && !context->activeNativeProcess &&
      !context->observerDepth && !context->observerForcesCanonicalPlane) {
    // IEEE 1800-2023 4.5-4.6: rejoin only at a clean scheduler boundary,
    // after intervention has been reconciled and the last reader has left.
    // No dirty root is left. Every runtime store of a clean root reaches the
    // generated planes: interpreted design stores and VPI puts sync them, a
    // store addressed to the runtime's own copy stores them too
    // (nativeStateStorePlane), and a bytecode activation exports its stores
    // when it ends (executeAOTNode). So they hold the current value of every
    // root.
    // The copy can be older: generated code that the fine scheduler runs
    // stores and fans out a clean root on the generated planes alone, and the
    // copy sees that store only at the next import. Keep the generated planes;
    // copying the runtime image over them would undo such a store, for
    // example a port's clock edge, which its readers then miss (9.4.2).
    context->stateValue.bind(context->nativeStateValue,
                             context->stateValue.size());
    context->stateUnknown.bind(context->nativeStateUnknown,
                               context->stateUnknown.size());
  }
}

uint32_t findNativeAOTNodeUnlocked(const talos_rt_context *context,
                                   uint32_t actorSlot, uint32_t continuation) {
  if (actorSlot >= context->nativeScheduleActorNodes.size())
    return UINT32_MAX;
  return lookupNativeContinuation(context->nativeScheduleActorNodes[actorSlot],
                                  continuation, UINT32_MAX);
}

static const ScheduledProcess *findArmedSignalWait(
    const talos_rt_context *context, uint32_t actorSlot, uint32_t continuation) {
  if (actorSlot >= context->nativeScheduleActors.size() ||
      actorSlot >= context->nativeScheduleActorIndices.size())
    return nullptr;
  const auto *actor = context->nativeScheduleActors[actorSlot];
  size_t processIndex = context->nativeScheduleActorIndices[actorSlot];
  if (!actor || actor->continuation != continuation ||
      actor->lifecycle != TALOS_RT_PROCESS_SUSPENDED ||
      processIndex >= context->scheduledProcesses.size())
    return nullptr;
  const ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
  if (scheduled.instance != actor || !scheduled.started ||
      scheduled.phase != 0 ||
      (scheduled.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       scheduled.suspendKind != TALOS_RT_SUSPEND_EDGE &&
       scheduled.suspendKind != TALOS_RT_SUSPEND_OBSERVER))
    return nullptr;
  return &scheduled;
}

extern "C" uint32_t talos_rt_v1_scheduler_signal_wait_armed(
    const talos_rt_context *context, uint32_t actorSlot, uint32_t continuation) {
  return context && findArmedSignalWait(context, actorSlot, continuation);
}

bool markNativeAOTActorReadyUnlocked(talos_rt_context *context,
                                     uint32_t actorSlot) {
  if (actorSlot >= context->nativeScheduleActors.size())
    return context->nativeScheduleNodes.empty();
  talos_rt_process_instance_v1 *actor =
      context->nativeScheduleActors[actorSlot];
  size_t processIndex = context->nativeScheduleActorIndices[actorSlot];
  if (!actor || processIndex >= context->scheduledProcesses.size())
    return false;
  const ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
  if (scheduled.instance != actor ||
      scheduled.phase != (context->schedulerRunningFinals ? 1u : 0u))
    return true;
  // A startup callback can hand execution to the ordinary scheduler before
  // the generated calendar has installed its nodes. Its time-zero
  // activations still belong in the ordinary ready index (4.9.1, 9.2.2.2).
  if (!context->nativeScheduleNodes.empty()) {
    uint32_t node =
        findNativeAOTNodeUnlocked(context, actorSlot, actor->continuation);
    if (node == UINT32_MAX)
      return false;
    context->nativeScheduleReadyNodes.set(node);
    context->nativeScheduleMinimumActivatedNode =
        std::min(context->nativeScheduleMinimumActivatedNode, node);
  }
  context->nativePollCandidates.insert(scheduled.token);
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
  return true;
}

// Groups the installed plan's merged fragments by actor slot, in plan order.
// Arming visits each started actor once, and a plan has one fragment per
// kernel bit, so scanning the table per actor is quadratic (two-tier B4: 602M
// of BP hello's 3.1G insns). Built once per installation; plan release and
// installation clear it.
static bool
indexMergedFragmentsByActorUnlocked(talos_rt_context *context,
                                    const talos_rt_native_schedule_plan *plan) {
  if (context->nativeScheduleMergedByActorSource == plan->merged_fragments &&
      context->nativeScheduleMergedByActorStarts.size() ==
          size_t{plan->actor_capacity} + 1 &&
      context->nativeScheduleMergedByActor.size() ==
          plan->merged_fragment_count)
    return true;
  TALOS_RT_TRY {
    // Plan installation validated every actor_slot < actor_capacity.
    std::vector<uint64_t> starts(size_t{plan->actor_capacity} + 1, 0);
    for (uint64_t fragment = 0; fragment != plan->merged_fragment_count;
         ++fragment)
      ++starts[plan->merged_fragments[fragment].actor_slot + 1];
    for (size_t at = 0; at + 1 < starts.size(); ++at)
      starts[at + 1] += starts[at];
    std::vector<uint64_t> fragments(plan->merged_fragment_count);
    std::vector<uint64_t> next(starts.begin(), starts.end() - 1);
    for (uint64_t fragment = 0; fragment != plan->merged_fragment_count;
         ++fragment)
      fragments[next[plan->merged_fragments[fragment].actor_slot]++] = fragment;
    context->nativeScheduleMergedByActorStarts = std::move(starts);
    context->nativeScheduleMergedByActor = std::move(fragments);
    context->nativeScheduleMergedByActorSource = plan->merged_fragments;
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return false; }
}

void clearNativeAOTMergedFragmentIndexUnlocked(talos_rt_context *context) {
  context->nativeScheduleMergedByActorSource = nullptr;
  context->nativeScheduleMergedByActorStarts = {};
  context->nativeScheduleMergedByActor = {};
}

talos_rt_status armStartedNativeAOTActorsUnlocked(talos_rt_context *context) {
  if (context->nativeScheduleStartedPending.empty())
    return TALOS_RT_OK;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Index before arming anything, so an allocation failure arms no actor.
  if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
      !indexMergedFragmentsByActorUnlocked(context, plan))
    return TALOS_RT_OUT_OF_MEMORY;
  auto pending = std::move(context->nativeScheduleStartedPending);
  context->nativeScheduleStartedPending.clear();
  for (auto [slot, start] : pending) {
    if (slot >= context->nativeScheduleActors.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_process_instance_v1 *actor = context->nativeScheduleActors[slot];
    size_t index = context->nativeScheduleActorIndices[slot];
    if (!actor || index >= context->scheduledProcesses.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    ScheduledProcess &scheduled = context->scheduledProcesses[index];
    // Nothing can run or end a started actor before it is armed; a mismatch
    // would silently drop a mandated time-zero activation (9.2.2.2).
    if (scheduled.instance != actor || !scheduled.started ||
        scheduled.suspendKind != start->wait_record->kind)
      return TALOS_RT_INVALID_LIFECYCLE;
    // Arm the wait exactly as the first activation's suspension would have:
    // static fanout when it owns this continuation, otherwise an ordinary
    // runtime subscription (executeAOTNode's suspend path).
    const bool ownsStaticWait =
        talos_rt_static_fanout_owns_continuation_unlocked(context, slot,
                                                          start->continuation);
    if (!ownsStaticWait &&
        !talos_rt_register_signal_wait_unlocked(
            context, currentWait(scheduled), scheduled.signalSubscriptions,
            scheduled.signalLatch, scheduled.token, false))
      return context->schedulerStatus;
    ++context->startedOwnerDiagnostics.armed;
    ++(ownsStaticWait ? context->startedOwnerDiagnostics.staticWaits
                      : context->startedOwnerDiagnostics.subscribedWaits);
    if ((start->flags & TALOS_RT_PROCESS_START_TIME_ZERO) == 0)
      continue;
    // IEEE 1800-2023 9.2.2.2 (9.2.2.3 for always_latch): evaluated once at
    // time zero, after all initial and always procedures have been started;
    // a continuous assignment is evaluated at time zero too (4.9.1). A
    // change of an input before that evaluation does not schedule a second
    // one: the process is not yet suspended at its event control (9.4.2,
    // 4.3). So the activation must share the route of every wake that can
    // precede it. In an eval plan every wake of a direct owner with a static
    // wait is its generated ready bit (runtime writers' static transitions
    // raise it, in checkpoint drains too), and the coordinator runs no owner
    // while a procedure is unstarted. Writes from outside, whose wakes mark the
    // process instead (wakeStaticFanoutUnlocked), come only from VPI and
    // force/assign, which admission excludes (NativeStartAdmission.cpp, 38.34,
    // 10.6). Otherwise the runtime node takes the activation, marked triggered
    // as a wake would be; executing it replays the entry, which is the
    // activation.
    bool raised = false;
    if (ownsStaticWait && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
        !context->nativeScheduleDeoptimized) {
      const uint64_t *fragments = context->nativeScheduleMergedByActor.data();
      const std::vector<uint64_t> &starts =
          context->nativeScheduleMergedByActorStarts;
      for (const uint64_t *fragment = fragments + starts[slot],
                          *last = fragments + starts[slot + 1];
           fragment != last; ++fragment) {
        const talos_rt_native_merged_fragment &merged =
            plan->merged_fragments[*fragment];
        if (merged.continuation != start->continuation ||
            merged.kernel >= plan->clock_kernel_count)
          continue;
        talos::runtime::publishClockKernelReady(
            plan->clock_kernels[merged.kernel], merged.bit);
        context->nativeScheduleClockIngressPending = true;
        raised = true;
      }
    }
    if (raised) {
      ++context->startedOwnerDiagnostics.timeZeroReadyBits;
      continue;
    }
    if (!markNativeAOTActorReadyUnlocked(context, slot))
      return TALOS_RT_INVALID_CONTINUATION;
    // Exactly as a subscription wake: a later wake of the same wait, by any
    // route, must find the process already triggered (one activation).
    scheduled.signalTriggered = true;
    if (scheduled.signalLatch)
      scheduled.signalLatch->triggered = true;
    ++context->startedOwnerDiagnostics.timeZeroNodes;
  }
  return TALOS_RT_OK;
}

void clearNativeAOTNodeReadyUnlocked(talos_rt_context *context, uint32_t node) {
  context->nativeScheduleReadyNodes.reset(node);
}

static bool nativeAOTDeadlineLess(const talos_rt_context *context, uint32_t lhs,
                                  uint32_t rhs) {
  return std::pair{context->nativeScheduleDeadlines[lhs], lhs} <
         std::pair{context->nativeScheduleDeadlines[rhs], rhs};
}

static void swapNativeAOTDeadlinesUnlocked(talos_rt_context *context,
                                           size_t lhs, size_t rhs) {
  std::swap(context->nativeScheduleDeadlineHeap[lhs],
            context->nativeScheduleDeadlineHeap[rhs]);
  context->nativeScheduleDeadlinePositions
      [context->nativeScheduleDeadlineHeap[lhs]] = lhs;
  context->nativeScheduleDeadlinePositions
      [context->nativeScheduleDeadlineHeap[rhs]] = rhs;
}

static void siftNativeAOTDeadlineUpUnlocked(talos_rt_context *context,
                                            size_t position) {
  while (position != 0) {
    size_t parent = (position - 1) / 2;
    if (!nativeAOTDeadlineLess(context,
                               context->nativeScheduleDeadlineHeap[position],
                               context->nativeScheduleDeadlineHeap[parent]))
      break;
    swapNativeAOTDeadlinesUnlocked(context, position, parent);
    position = parent;
  }
}

static void siftNativeAOTDeadlineDownUnlocked(talos_rt_context *context,
                                              size_t position) {
  size_t size = context->nativeScheduleDeadlineHeap.size();
  for (;;) {
    size_t child = position * 2 + 1;
    if (child >= size)
      return;
    if (child + 1 < size &&
        nativeAOTDeadlineLess(context,
                              context->nativeScheduleDeadlineHeap[child + 1],
                              context->nativeScheduleDeadlineHeap[child]))
      ++child;
    if (!nativeAOTDeadlineLess(context,
                               context->nativeScheduleDeadlineHeap[child],
                               context->nativeScheduleDeadlineHeap[position]))
      return;
    swapNativeAOTDeadlinesUnlocked(context, position, child);
    position = child;
  }
}

void removeNativeAOTDeadlineUnlocked(talos_rt_context *context,
                                     uint32_t actorSlot) {
  if (actorSlot >= context->nativeScheduleDeadlinePositions.size())
    return;
  uint32_t position = context->nativeScheduleDeadlinePositions[actorSlot];
  if (position == UINT32_MAX)
    return;
  size_t last = context->nativeScheduleDeadlineHeap.size() - 1;
  if (position != last)
    swapNativeAOTDeadlinesUnlocked(context, position, last);
  context->nativeScheduleDeadlineHeap.pop_back();
  context->nativeScheduleDeadlinePositions[actorSlot] = UINT32_MAX;
  context->nativeScheduleDeadlines[actorSlot] = UINT64_MAX;
  if (position < context->nativeScheduleDeadlineHeap.size()) {
    if (position != 0 &&
        nativeAOTDeadlineLess(
            context, context->nativeScheduleDeadlineHeap[position],
            context->nativeScheduleDeadlineHeap[(position - 1) / 2]))
      siftNativeAOTDeadlineUpUnlocked(context, position);
    else
      siftNativeAOTDeadlineDownUnlocked(context, position);
  }
}

void setNativeAOTDeadlineUnlocked(talos_rt_context *context, uint32_t actorSlot,
                                  uint64_t deadline) {
  if (actorSlot < context->nativeScheduleDeadlinePositions.size() &&
      context->nativeScheduleDeadlinePositions[actorSlot] == UINT32_MAX &&
      context->nativeScheduleDeadlineHeap.empty()) {
    context->nativeScheduleDeadlines[actorSlot] = deadline;
    context->nativeScheduleDeadlinePositions[actorSlot] = 0;
    context->nativeScheduleDeadlineHeap.push_back(actorSlot);
    context->signalDiagnostics.aotDeadlineHighWater =
        std::max<uint64_t>(context->signalDiagnostics.aotDeadlineHighWater, 1);
    return;
  }
  removeNativeAOTDeadlineUnlocked(context, actorSlot);
  context->nativeScheduleDeadlines[actorSlot] = deadline;
  context->nativeScheduleDeadlinePositions[actorSlot] =
      context->nativeScheduleDeadlineHeap.size();
  context->nativeScheduleDeadlineHeap.push_back(actorSlot);
  siftNativeAOTDeadlineUpUnlocked(
      context, context->nativeScheduleDeadlineHeap.size() - 1);
  context->signalDiagnostics.aotDeadlineHighWater =
      std::max<uint64_t>(context->signalDiagnostics.aotDeadlineHighWater,
                         context->nativeScheduleDeadlineHeap.size());
}

bool markDueNativeAOTDeadlinesUnlocked(talos_rt_context *context) {
  if (context->nativeScheduleDeadlineHeap.size() == 1) {
    uint32_t slot = context->nativeScheduleDeadlineHeap.front();
    if (context->nativeScheduleDeadlines[slot] > context->schedulerTime)
      return true;
    context->nativeScheduleDeadlineHeap.clear();
    context->nativeScheduleDeadlinePositions[slot] = UINT32_MAX;
    context->nativeScheduleDeadlines[slot] = UINT64_MAX;
    return markNativeAOTActorReadyUnlocked(context, slot);
  }
  while (!context->nativeScheduleDeadlineHeap.empty()) {
    uint32_t slot = context->nativeScheduleDeadlineHeap.front();
    if (context->nativeScheduleDeadlines[slot] > context->schedulerTime)
      break;
    removeNativeAOTDeadlineUnlocked(context, slot);
    if (!markNativeAOTActorReadyUnlocked(context, slot))
      return false;
  }
  return true;
}

talos_rt_status refreshNativeAOTReadyPhaseUnlocked(talos_rt_context *context) {
  context->nativeScheduleReadyNodes.clear();
  if (context->schedulerRunningFinals && context->schedulerFinalsAborted)
    return TALOS_RT_OK;
  for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
       ++slot) {
    talos_rt_process_instance_v1 *actor = context->nativeScheduleActors[slot];
    if (!actor)
      continue;
    size_t processIndex = context->nativeScheduleActorIndices[slot];
    if (processIndex >= context->scheduledProcesses.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    const ScheduledProcess &scheduled =
        context->scheduledProcesses[processIndex];
    if (scheduled.instance != actor)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (scheduled.phase != (context->schedulerRunningFinals ? 1u : 0u))
      continue;
    if (nativeProcessReady(*context, scheduled) &&
        !markNativeAOTActorReadyUnlocked(context, slot))
      return TALOS_RT_INVALID_CONTINUATION;
  }
  return TALOS_RT_OK;
}

talos_rt_status
initializeNativeAOTNodesUnlocked(talos_rt_context *context,
                                 const talos_rt_native_schedule_node *nodes,
                                 uint32_t nodeCount) {
  if (!context->nativeScheduleNodes.empty()) {
    // A compiler-certified plan owns an immutable node table for its
    // lifetime. Checkpoint and periodic reentry pass that same table; its
    // complete identities were already validated when installed.
    if (nodes == context->nativeScheduleNodeSource &&
        context->nativeScheduleNodes.size() == nodeCount)
      return TALOS_RT_OK;
    if (context->nativeScheduleNodes.size() != nodeCount ||
        !std::equal(context->nativeScheduleNodes.begin(),
                    context->nativeScheduleNodes.end(), nodes,
                    [](const talos_rt_native_schedule_node &lhs,
                       const talos_rt_native_schedule_node &rhs) {
                      return lhs.actor_slot == rhs.actor_slot &&
                             lhs.continuation == rhs.continuation &&
                             lhs.fusion_group == rhs.fusion_group;
                    }))
      return TALOS_RT_INVALID_ARGUMENT;
    return TALOS_RT_OK;
  }
  std::vector<talos_rt_native_schedule_node> installedNodes(nodes,
                                                            nodes + nodeCount);
  std::vector<std::vector<std::pair<uint32_t, uint32_t>>> actorNodes(
      context->nativeScheduleActors.size());
  for (uint32_t nodeIndex = 0; nodeIndex != nodeCount; ++nodeIndex) {
    const talos_rt_native_schedule_node &node = nodes[nodeIndex];
    if (node.actor_slot >= context->nativeScheduleActors.size())
      return TALOS_RT_INVALID_ARGUMENT;
    actorNodes[node.actor_slot].emplace_back(node.continuation, nodeIndex);
  }
  for (auto &entries : actorNodes) {
    std::sort(entries.begin(), entries.end());
    for (size_t index = 1; index < entries.size(); ++index)
      if (entries[index - 1].first == entries[index].first)
        return TALOS_RT_INVALID_ARGUMENT;
  }
  // Validate active identities before installing any worklist state. In
  // particular, a partial inventory must not publish the first actors and
  // only then discover that another live continuation has no owner.
  for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
       ++slot) {
    auto *actor = context->nativeScheduleActors[slot];
    if (!actor)
      continue;
    const auto &entries = actorNodes[slot];
    auto found =
        std::lower_bound(entries.begin(), entries.end(), actor->continuation,
                         [](const auto &entry, uint32_t continuation) {
                           return entry.first < continuation;
                         });
    if (found == entries.end() || found->first != actor->continuation)
      return TALOS_RT_INVALID_CONTINUATION;
  }
  std::vector<uint32_t> fanoutNodes(context->nativeScheduleFanoutEntryCount,
                                    UINT32_MAX);
  for (uint64_t index = 0; index != context->nativeScheduleFanoutEntryCount;
       ++index) {
    const talos_rt_static_fanout_entry &entry =
        context->nativeScheduleFanoutEntries[index];
    if (entry.actor_slot >= actorNodes.size() ||
        entry.compute_node >= nodeCount)
      return TALOS_RT_INVALID_ARGUMENT;
    const talos_rt_native_schedule_node &node = nodes[entry.compute_node];
    if (node.actor_slot != entry.actor_slot ||
        node.continuation != entry.continuation)
      return TALOS_RT_INVALID_CONTINUATION;
    fanoutNodes[index] = entry.compute_node;
  }
  context->nativeScheduleNodes = std::move(installedNodes);
  context->nativeScheduleNodeSource = nodes;
  context->nativeScheduleActorNodes = std::move(actorNodes);
  context->nativeScheduleFanoutNodes = std::move(fanoutNodes);
  context->nativeScheduleReadyNodes.resize(nodeCount);
  for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
       ++slot) {
    talos_rt_process_instance_v1 *actor = context->nativeScheduleActors[slot];
    if (!actor)
      continue;
    size_t processIndex = context->nativeScheduleActorIndices[slot];
    if (processIndex >= context->scheduledProcesses.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    const ScheduledProcess &scheduled =
        context->scheduledProcesses[processIndex];
    if (scheduled.instance != actor)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (scheduled.started && scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY) {
      setNativeAOTDeadlineUnlocked(context, slot, scheduled.wakeTime);
      continue;
    }
  }
  talos_rt_status status = refreshNativeAOTReadyPhaseUnlocked(context);
  if (status == TALOS_RT_OK)
    return status;
  context->nativeScheduleNodes.clear();
  context->nativeScheduleNodeSource = nullptr;
  context->nativeScheduleActorNodes.clear();
  context->nativeScheduleFanoutNodes.clear();
  context->nativeScheduleReadyNodes.resize(0);
  context->nativeScheduleDeadlineHeap.clear();
  std::fill(context->nativeScheduleDeadlines.begin(),
            context->nativeScheduleDeadlines.end(), UINT64_MAX);
  std::fill(context->nativeScheduleDeadlinePositions.begin(),
            context->nativeScheduleDeadlinePositions.end(), UINT32_MAX);
  return status;
}

namespace {

// This boundary is entered for every compute fragment. Inline it so the
// generated-actions caller folds away continuation/action validation branches
// and shares its action storage instead of paying a second call frame. The
// lifecycle and error checks below still apply to both callers.
__attribute__((always_inline)) inline talos_rt_status executeStaticNativeAOT(
    talos_rt_process_instance_v1 *instance, talos_rt_context *context,
    talos_rt_fragment_action_v1 &action, bool generatedActions) {
  action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  if (!instance || !context || !instance->descriptor ||
      !instance->descriptor->native_execute ||
      (instance->descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE) ==
          0 ||
      instance->descriptor->execution != context->execution ||
      instance->lifecycle == TALOS_RT_PROCESS_EXECUTING ||
      instance->lifecycle == TALOS_RT_PROCESS_TERMINATED ||
      (!generatedActions &&
       !validContinuation(*instance->descriptor->frame_layout,
                          instance->continuation)) ||
      (instance->ownership_context && instance->ownership_context != context))
    return TALOS_RT_INVALID_LIFECYCLE;
  if (__builtin_expect(hasPendingProcessStart(instance), 0))
    if (talos_rt_status status = replayPendingProcessStart(
            instance, context, TALOS_RT_TIER_NATIVE);
        status != TALOS_RT_OK)
      return status;
  countStartedOwnerBodyActivation(instance, context);
  instance->ownership_context = context;
  instance->tier = TALOS_RT_TIER_NATIVE;
  instance->context = context;
  instance->action = &action;
  instance->status = TALOS_RT_OK;
  instance->lifecycle = TALOS_RT_PROCESS_EXECUTING;
  std::optional<ManagedExecutionScope> managedExecution;
  talos_rt_status status;
  TALOS_RT_TRY {
    if (instance->descriptor->flags & TALOS_RT_PROCESS_UNMANAGED_NATIVE) {
      status = instance->descriptor->native_execute(instance);
    } else {
      // Transient plusarg strings still need a live GC lane. Open a scope
      // only for entries that may use managed state. Outside a scheduler run
      // the lane is released at the fragment boundary; under a run's hold
      // the scope's entry serves a collector another thread requested.
      managedExecution.emplace(context);
      status = managedExecution->getStatus();
      if (status == TALOS_RT_OK)
        status = instance->descriptor->native_execute(instance);
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  instance->context = nullptr;
  instance->action = nullptr;
  if (status == TALOS_RT_OK && !generatedActions)
    status = validateAction(*instance, action, false,
                            processValidatedSuspension(instance));
  instance->status = status;
  if (status != TALOS_RT_OK) {
    if (status == TALOS_RT_AOT_CHECKPOINT) {
      // A generated branch checkpoint is a tier boundary, not a failed native
      // fragment. Preserve its frame and native resources so executeAOTNode
      // can run the same continuation in bytecode transactionally.
      instance->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
      return status;
    }
    if (instance->native_handle) {
      instance->descriptor->native_destroy(instance);
      if (instance->native_handle)
        instance->status = status = TALOS_RT_INVALID_LIFECYCLE;
    }
    instance->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
    return status;
  }
  instance->continuation = action.continuation;
  instance->lifecycle =
      action.kind == TALOS_RT_FRAGMENT_TERMINATE ? TALOS_RT_PROCESS_TERMINATED
      : action.kind == TALOS_RT_FRAGMENT_SUSPEND ? TALOS_RT_PROCESS_SUSPENDED
                                                 : TALOS_RT_PROCESS_READY;
  if (instance->lifecycle == TALOS_RT_PROCESS_TERMINATED) {
    unregisterManagedFrameRoots(instance);
    releaseOwnedNativeStates(context, instance);
  }
  return TALOS_RT_OK;
}

talos_rt_status executeAOTNode(talos_rt_context *context, uint32_t actorSlot,
                               bool sharedDriver = false) {
  talos_rt_process_instance_v1 *selected = nullptr;
  size_t selectedIndex = SIZE_MAX;
  talos_rt_execution_tier tier = TALOS_RT_TIER_NATIVE;
  bool generatedActions = false;
  bool checkpointHandoff = false;
  {
    ContextMutexLock lock(context);
    if (!context->nativeSchedulePlan ||
        actorSlot >= context->nativeScheduleActors.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    selected = context->nativeScheduleActors[actorSlot];
    uint64_t token = context->nativeScheduleActorTokens[actorSlot];
    selectedIndex = context->nativeScheduleActorIndices[actorSlot];
    if (!selected || token == 0 ||
        selectedIndex >= context->scheduledProcesses.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    ScheduledProcess &scheduled = context->scheduledProcesses[selectedIndex];
    if (scheduled.instance != selected || scheduled.token != token ||
        scheduled.aotActorSlot != actorSlot)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (context->activeNativeProcess)
      return TALOS_RT_INVALID_LIFECYCLE;
    bool asleep = false;
    if (talos_rt_status status =
            noteProcessRunUnlocked(context, scheduled, asleep);
        status != TALOS_RT_OK)
      return status;
    if (asleep) {
      talos_rt_sleep_on_unlocked(context, scheduled);
      ++context->schedulerSlotProgress;
      return TALOS_RT_OK;
    }
    if (context->signalDiagnosticsEnabled && actorSlot < 64)
      ++context->signalDiagnostics.aotActorExecutions[actorSlot];
    checkpointHandoff = context->nativeScheduleCheckpointActorSlot == actorSlot;
    if (checkpointHandoff)
      context->nativeScheduleCheckpointActorSlot = UINT32_MAX;

    const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
    generatedActions =
        (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GENERATED_ACTIONS) != 0;
    bool requireBytecode =
        context->execution &&
        (context->execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) != 0;
    bool bytecodeFragment = std::binary_search(
        scheduled.bytecodeContinuations.begin(),
        scheduled.bytecodeContinuations.end(), selected->continuation);
    bool nativeRootBootstrap =
        actorSlot == 0 && selected->continuation == 0 &&
        (plan->flags & TALOS_RT_NATIVE_SCHEDULE_ROOT_SLOT_ZERO) != 0;
    // An external disturbance invalidates a scheduling/value shortcut, not
    // the compiled executor. Native fragments retain range-guarded state
    // access and NBA publication; only an unmapped continuation or explicit
    // required-bytecode policy selects Tier 3. Unaffected fragments retain
    // their native execution and indexed publication routes.
    // An owner with only a bytecode body outside the generated coordinator
    // uses that body even during clock bootstrap (IEEE 1800-2023 9.4.2).
    bool nativeless = (selected->descriptor->available_tiers &
                       TALOS_RT_TIER_MASK_NATIVE) == 0;
    if (requireBytecode || nativeless ||
        (bytecodeFragment && !nativeRootBootstrap)) {
      if ((selected->descriptor->available_tiers &
           TALOS_RT_TIER_MASK_BYTECODE) == 0)
        return TALOS_RT_TIER_UNAVAILABLE;
      tier = TALOS_RT_TIER_BYTECODE;
    }

    bool resuming =
        scheduled.started && scheduled.suspendKind != TALOS_RT_SUSPEND_NONE;
    if (!scheduled.started)
      talos_rt_unregister_unstarted_actor(
          context, scheduled.phase, kNativeLogicalProcessTag | scheduled.token);
    if (scheduled.signalLatch) {
      scheduled.signalLatch->triggered = false;
      scheduled.signalLatch->affected = false;
      scheduled.signalLatch->armed = !scheduled.signalLatch->disarmWhileRunning;
    }
    scheduled.signalTriggered = false;
    scheduled.selfWokenContinuation = UINT32_MAX;
    scheduled.started = true;
    scheduled.observedEpoch = context->schedulerEpoch;
    context->activeNativeProcess = selected;
    context->activeHomeRegion = scheduled.homeRegion;
    context->activeExecRegion = scheduled.queuedRegion;
    context->activeLogicalProcessToken =
        kNativeLogicalProcessTag | scheduled.token;
    context->activeProgramOwner = scheduled.programOwner;
    context->activeLogicalProcessParent = scheduled.parent;
    context->activeOriginProcess = scheduled.originProcess;
    context->activeWaitOrderFailed = resuming && takeWaitFailure(scheduled);
    // A resume flushes pending reports (16.4.2). With none, the first
    // enqueue in this time step will initialize the report tables.
    if (resuming && !context->deferredImmediateReports.empty())
      talos_rt_flush_deferred_reports_at_resume(
          context, context->activeLogicalProcessToken, scheduled.suspendKind,
          [&] { return currentWait(scheduled); });
    context->activeControls = std::move(scheduled.controls);
  }

  talos_rt_fragment_action_v1 action{};
  ManagedReadFrame reads(context);
  SAIFExecutionScope activity(context, context->activeLogicalProcessToken,
                              &action);
  talos_rt_status status = TALOS_RT_OK;
  auto ownsStaticSignalWait = [&](uint32_t continuation) {
    return talos_rt_static_fanout_owns_continuation_unlocked(context, actorSlot,
                                                             continuation);
  };
  // Whether a change has woken the actor at `continuation`. A different
  // returned continuation does not inherit the old node's publication.
  auto isReadyNode = [&](uint32_t continuation) {
    uint32_t node = findNativeAOTNodeUnlocked(context, actorSlot, continuation);
    return node != UINT32_MAX && context->nativeScheduleReadyNodes.test(node);
  };
  generatedActions &= tier == TALOS_RT_TIER_NATIVE;
  if (tier == TALOS_RT_TIER_BYTECODE) {
    ContextMutexLock lock(context);
    // Tier 3 may introduce X/Z through operations that do not cross the
    // external-write hook. Invalidate before executing it so the next
    // quiescent generated dispatch rescans canonical unknown planes instead
    // of reusing a stale two-state selection, unless the design interpreter
    // reports each write's range itself (shared planes, B1).
    if (!(selected->descriptor->flags & TALOS_RT_PROCESS_BYTECODE_READ_ONLY) &&
        (!selected->descriptor->design_bytecode ||
         !designBytecodeReportsWritesUnlocked(context)))
      invalidateNativeTwoStatePromotionUnlocked(context);
    const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
    bool synchronized = plan && plan->state_bit_count == 0;
    if (plan && plan->state_bit_count != 0) {
      synchronized =
          (!context->nativeScheduleExternalWritePending ||
           reconcileNativeDirtyRootsToPlanesUnlocked(context, plan)) &&
          importNativeStatePlanesUnlocked(context, plan->state_value,
                                          plan->state_unknown,
                                          plan->state_bit_count);
    }
    if (!synchronized)
      status = TALOS_RT_LAYOUT_MISMATCH;
  }
  if (status == TALOS_RT_OK && tier == TALOS_RT_TIER_NATIVE) {
    NativeWriterScope writer(context, NativeWriter::Actor, actorSlot);
    status =
        executeStaticNativeAOT(selected, context, action, generatedActions);
  } else if (status == TALOS_RT_OK) {
    status =
        talos_rt_v1_process_instance_execute(selected, context, tier, &action);
  }
  // A generated branch checkpoint deliberately leaves the callback or other
  // unsupported operation outside the Tier-1/Tier-2 call graph. Resume that
  // same continuation in bytecode, then map its returned action back onto the
  // existing actor ready bit instead of deoptimizing the complete schedule.
  if (status == TALOS_RT_AOT_CHECKPOINT && tier == TALOS_RT_TIER_NATIVE &&
      (selected->descriptor->available_tiers & TALOS_RT_TIER_MASK_BYTECODE) !=
          0) {
    {
      ContextMutexLock lock(context);
      const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
      if (!plan || (plan->state_bit_count != 0 &&
                    !importNativeStatePlanesUnlocked(context, plan->state_value,
                                                     plan->state_unknown,
                                                     plan->state_bit_count)))
        status = TALOS_RT_LAYOUT_MISMATCH;
      else
        status = TALOS_RT_OK;
    }
    if (status == TALOS_RT_OK) {
      {
        ContextMutexLock lock(context);
        if (!(selected->descriptor->flags &
              TALOS_RT_PROCESS_BYTECODE_READ_ONLY) &&
            (!selected->descriptor->design_bytecode ||
             !designBytecodeReportsWritesUnlocked(context)))
          invalidateNativeTwoStatePromotionUnlocked(context);
      }
      tier = TALOS_RT_TIER_BYTECODE;
      generatedActions = false;
      status = talos_rt_v1_process_instance_execute(selected, context, tier,
                                                    &action);
    }
  }
  if (tier == TALOS_RT_TIER_BYTECODE) {
    ContextMutexLock lock(context);
    // The legacy fragment interpreter writes shared planes in place without
    // reporting its footprint; the design interpreter reports each write
    // when the planes are shared (B1).
    if (!(selected->descriptor->flags & TALOS_RT_PROCESS_BYTECODE_READ_ONLY) &&
        (!selected->descriptor->design_bytecode ||
         !designBytecodeReportsWritesUnlocked(context)))
      markNativeUnknownAllUnlocked(context);
    const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
    if ((!plan || (plan->state_bit_count != 0 &&
                   !exportNativeStatePlanesUnlocked(context, plan->state_value,
                                                    plan->state_unknown,
                                                    plan->state_bit_count))) &&
        status == TALOS_RT_OK)
      status = TALOS_RT_LAYOUT_MISMATCH;
  }
  uint64_t preparedCallID = 0;
  talos_rt_status preparedCallStatus = TALOS_RT_OK;
  if (status == TALOS_RT_OK && context->vpiState &&
      action.kind == TALOS_RT_FRAGMENT_TASK_CALL)
    preparedCallStatus = talos_rt_vpi_pending_call(context, &preparedCallID);
  bool terminationRequested = false;
  bool killRequested = false;
  bool handledGeneratedSuspend = false;
  {
    ContextMutexLock lock(context);
    if (selectedIndex < context->scheduledProcesses.size() &&
        context->scheduledProcesses[selectedIndex].instance == selected) {
      context->scheduledProcesses[selectedIndex].controls =
          std::move(context->activeControls);
      killRequested =
          context->killedNativeProcesses.count(
              context->scheduledProcesses[selectedIndex].token) != 0;
    }
    context->activeControls.clear();
    context->activeNativeProcess = nullptr;
    context->activeHomeRegion = UINT32_MAX;
    context->activeExecRegion = UINT32_MAX;
    context->activeLogicalProcessToken = 0;
    context->activeProgramOwner = 0;
    context->activeLogicalProcessParent = 0;
    context->activeOriginProcess = 0;
    context->activeWaitOrderFailed = false;
    terminationRequested =
        context->schedulerFinishRequested.load(std::memory_order_relaxed);
    if (terminationRequested)
      enterFinalPhaseUnlocked(context);
    // The process wrote a signal of one of its waits while it ran. A mark of
    // any other wait than the one it returns to is no wake: it must not count
    // for a later activation that does return there.
    if (status == TALOS_RT_OK &&
        selectedIndex < context->scheduledProcesses.size() &&
        context->scheduledProcesses[selectedIndex].instance == selected &&
        context->scheduledProcesses[selectedIndex].signalTriggered)
      for (auto [continuation, node] :
           context->nativeScheduleActorNodes[actorSlot])
        if (continuation != selected->continuation)
          clearNativeAOTNodeReadyUnlocked(context, node);
    if (!terminationRequested && !killRequested && status == TALOS_RT_OK &&
        generatedActions && action.kind == TALOS_RT_FRAGMENT_SUSPEND &&
        (action.suspend_kind == TALOS_RT_SUSPEND_DELAY ||
         action.suspend_kind == TALOS_RT_SUSPEND_CHANGE ||
         action.suspend_kind == TALOS_RT_SUSPEND_EDGE)) {
      if (selectedIndex >= context->scheduledProcesses.size() ||
          context->scheduledProcesses[selectedIndex].instance != selected)
        return TALOS_RT_INVALID_LIFECYCLE;
      ScheduledProcess &scheduled = context->scheduledProcesses[selectedIndex];
      const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
          static_cast<const uint8_t *>(selected->frame) + action.payload);
      uint64_t delay =
          action.suspend_kind == TALOS_RT_SUSPEND_DELAY ? wait->payload : 1;
      if (delay != 0 &&
          (action.suspend_kind == TALOS_RT_SUSPEND_DELAY
               ? canUseStaticAOTFanout(context)
               : ownsStaticSignalWait(action.continuation)) &&
          !context->nativeScheduleExternalWritePending &&
          scheduled.signalSubscriptions.empty() &&
          !scheduled.computedObserverWaitRegistered &&
          scheduled.waitGenerations.empty()) {
        scheduled.suspendKind = action.suspend_kind;
        scheduled.terminationParkSerial = 0;
        noteNativeSlotFinalWait(context, wait);
        if (context->wakeupCheck) [[unlikely]]
          talos_rt_note_sleep_unlocked(
              context, kNativeLogicalProcessTag | scheduled.token,
              action.suspend_kind, wait);
        scheduled.waitOffset = action.payload;
        scheduled.waitSize = action.auxiliary;
        updateNativeAOTContinuationRank(scheduled, action.continuation);
        scheduled.observedEpoch = context->schedulerEpoch;
        // A wake since the activation began is one that the process, or an
        // observer of its writes, caused while it ran. It is the next
        // activation if it was for the wait that the process returns to.
        scheduled.signalTriggered =
            scheduled.signalTriggered &&
            action.suspend_kind != TALOS_RT_SUSPEND_DELAY &&
            isReadyNode(action.continuation);
        scheduled.startupProcess = false;
        scheduled.urgent = false;
        if (!talos_rt_next_queued_region(
                scheduled.homeRegion, action.suspend_kind, delay, action.flags,
                scheduled.queuedRegion, scheduled.observedResumption))
          return TALOS_RT_INVALID_ARGUMENT;
        scheduled.activeHandoff = talos_rt_is_active_handoff(
            scheduled.homeRegion, action.suspend_kind, delay, action.flags);
        if (scheduled.activeHandoff)
          talos_rt_record_active_handoff(context, kNativeLogicalProcessTag |
                                                      scheduled.token);
        if (scheduled.postObserved())
          context->postObservedResumptions.push_back(kNativeLogicalProcessTag |
                                                     scheduled.token);
        if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY) {
          scheduled.wakeTime = delay > UINT64_MAX - context->schedulerTime
                                   ? UINT64_MAX
                                   : context->schedulerTime + delay;
          indexScheduledProcessDelayUnlocked(context, scheduled);
          setNativeAOTDeadlineUnlocked(context, actorSlot, scheduled.wakeTime);
        } else {
          removeNativeAOTDeadlineUnlocked(context, actorSlot);
          scheduled.signalLatch.reset();
        }
        if (context->schedulerSlotProgress == UINT64_MAX) {
          context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
          return context->schedulerStatus;
        }
        ++context->schedulerSlotProgress;
        ++context->signalDiagnostics.aotNodeExecutions;
        handledGeneratedSuspend = true;
      }
    }
  }
  if (!terminationRequested && status != TALOS_RT_OK)
    return status;
  if (terminationRequested || killRequested)
    action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  if (handledGeneratedSuspend)
    return TALOS_RT_OK;

  auto destroyPendingCallee =
      [](talos_rt_process_instance_v1 *instance) noexcept {
        if (instance)
          (void)talos_rt_v1_process_instance_destroy(instance);
      };
  std::unique_ptr<talos_rt_process_instance_v1, decltype(destroyPendingCallee)>
      pendingCallee(nullptr, destroyPendingCallee);
  if (action.kind == TALOS_RT_FRAGMENT_TASK_CALL) {
    auto *callee = reinterpret_cast<talos_rt_process_instance_v1 *>(
        static_cast<uintptr_t>(action.payload));
    if (!callee || callee == selected)
      return TALOS_RT_INVALID_LIFECYCLE;
    pendingCallee.reset(callee);
    if (callee->lifecycle != TALOS_RT_PROCESS_READY || !callee->descriptor ||
        callee->descriptor->execution != selected->descriptor->execution ||
        (callee->ownership_context && callee->ownership_context != context))
      return TALOS_RT_INVALID_LIFECYCLE;
    callee->ownership_context = context;
    if (preparedCallStatus != TALOS_RT_OK)
      return preparedCallStatus;
    const uint64_t callID =
        (action.flags & TALOS_RT_ACTION_VPI_CALL_SITE) ? action.auxiliary : 0;
    auto callStatus = talos_rt_vpi_bind_native_callsite(context, callee, callID,
                                                        preparedCallID);
    if (callStatus != TALOS_RT_OK)
      return callStatus;
  }

  bool destroy = false;
  bool requestFallback = false;
  std::vector<talos_rt_process_instance_v1 *> terminatedCallers;
  {
    ContextMutexLock lock(context);
    if (selectedIndex >= context->scheduledProcesses.size() ||
        context->scheduledProcesses[selectedIndex].instance != selected)
      return TALOS_RT_INVALID_LIFECYCLE;
    ScheduledProcess &scheduled = context->scheduledProcesses[selectedIndex];
    switch (action.kind) {
    case TALOS_RT_FRAGMENT_TERMINATE:
      if (!scheduled.callers.empty() && !terminationRequested &&
          !killRequested) {
        if (scheduled.callerDepths.size() != scheduled.callers.size())
          return TALOS_RT_INVALID_LIFECYCLE;
        talos_rt_process_instance_v1 *caller = scheduled.callers.back();
        status = context->nativeSchedulePlan->bind(
            context->nativeSchedulePlan->mutable_state, context, actorSlot,
            caller);
        if (status != TALOS_RT_OK)
          return status;
        if (context->vpiState) {
          status = talos_rt_vpi_frame_unwind_process(
              context, kNativeLogicalProcessTag | scheduled.token,
              scheduled.callerDepths.back().vpiFrameDepth);
          if (status != TALOS_RT_OK)
            return status;
        }
        scheduled.callers.pop_back();
        scheduled.callerDepths.pop_back();
        if (!scheduled.signalSubscriptions.empty() ||
            scheduled.computedObserverWaitRegistered)
          talos_rt_unregister_signal_wait_unlocked(
              context, scheduled.signalSubscriptions, scheduled.token, false);
        updateScheduledProcessInstance(context, scheduled, caller);
        scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
        scheduled.waitOffset = 0;
        scheduled.waitSize = 0;
        scheduled.waitGenerations.clear();
        scheduled.signalTriggered = false;
        scheduled.urgent = true;
        scheduled.queuedRegion = scheduled.homeRegion;
        context->nativeScheduleActors[actorSlot] = caller;
        context->nativeScheduleActorTokens[actorSlot] = scheduled.token;
        context->nativeScheduleActorIndices[actorSlot] = selectedIndex;
        destroy = true;
        requestFallback = true;
        break;
      }
      status = context->nativeSchedulePlan->bind(
          context->nativeSchedulePlan->mutable_state, context, actorSlot,
          nullptr);
      if (status != TALOS_RT_OK)
        return status;
      if (context->vpiState)
        (void)talos_rt_vpi_frame_unwind_process(
            context, kNativeLogicalProcessTag | scheduled.token, 0);
      talos_rt_program_complete_unlocked(
          context, kNativeLogicalProcessTag | scheduled.token,
          scheduled.programOwner);
      if (scheduled.rootProcess) {
        if (!importNativeRootInitializerPlanesUnlocked(context))
          return TALOS_RT_LAYOUT_MISMATCH;
        talos_rt_program_seal_unlocked(context);
        if (talos_rt_status status = armStartedNativeAOTActorsUnlocked(context);
            status != TALOS_RT_OK)
          return status;
        if (talos_rt_status status =
                talos_rt_recapture_initialized_preponed_unlocked(context);
            status != TALOS_RT_OK)
          return status;
      }
      talos_rt_retire_process_parent_unlocked(
          context, kNativeLogicalProcessTag | scheduled.token,
          scheduled.parent);
      talos_rt_record_termination_unlocked(
          context, kNativeLogicalProcessTag | scheduled.token,
          scheduled.random);
      talos_rt_unregister_signal_wait_unlocked(
          context, scheduled.signalSubscriptions, scheduled.token, false);
      updateScheduledProcessInstance(context, scheduled, nullptr);
      ++context->schedulerDeadProcessCount;
      context->schedulerCompactionPending = true;
      if (terminationRequested || killRequested)
        terminatedCallers.swap(scheduled.callers);
      scheduled.callerDepths.clear();
      talos_rt_release_controls_unlocked(context, scheduled.controls);
      scheduled.controls.clear();
      scheduled.signalTriggered = false;
      scheduled.urgent = false;
      if (++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
      destroy = true;
      break;
    case TALOS_RT_FRAGMENT_SUSPEND: {
      if (action.suspend_kind != TALOS_RT_SUSPEND_DELAY &&
          action.suspend_kind != TALOS_RT_SUSPEND_CHANGE &&
          action.suspend_kind != TALOS_RT_SUSPEND_EDGE) {
        status = adoptScheduledSuspendUnlocked(context, scheduled, action);
        if (status != TALOS_RT_OK)
          return status;
        // The common driver already owns these wait kinds and their wakeup
        // queues. A suspension changes this actor's readiness, not the tier
        // of unrelated actors or the ownership of the event loop.
        requestFallback = !sharedDriver;
        break;
      }
      if (scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      scheduled.suspendKind = action.suspend_kind;
      scheduled.terminationParkSerial = 0;
      scheduled.waitOffset = action.payload;
      scheduled.waitSize = action.auxiliary;
      updateNativeAOTContinuationRank(scheduled, action.continuation);
      scheduled.observedEpoch = context->schedulerEpoch;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.startupProcess = false;
      scheduled.urgent = false;
      const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
          static_cast<const uint8_t *>(selected->frame) + action.payload);
      noteNativeSlotFinalWait(context, wait);
      if (context->wakeupCheck) [[unlikely]]
        talos_rt_note_sleep_unlocked(context,
                                     kNativeLogicalProcessTag | scheduled.token,
                                     action.suspend_kind, wait);
      uint64_t delayPayload =
          action.suspend_kind == TALOS_RT_SUSPEND_DELAY ? wait->payload : 1;
      if (!talos_rt_next_queued_region(
              scheduled.homeRegion, action.suspend_kind, delayPayload,
              action.flags, scheduled.queuedRegion, scheduled.observedResumption))
        return TALOS_RT_INVALID_ARGUMENT;
      scheduled.activeHandoff =
          talos_rt_is_active_handoff(scheduled.homeRegion, action.suspend_kind,
                                     delayPayload, action.flags);
      if (scheduled.activeHandoff)
        talos_rt_record_active_handoff(context, kNativeLogicalProcessTag |
                                                    scheduled.token);
      if (scheduled.postObserved())
        context->postObservedResumptions.push_back(kNativeLogicalProcessTag |
                                                   scheduled.token);
      if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY) {
        releaseSignalWaitForDelay(context, scheduled);
        scheduled.wakeTime = wait->payload > UINT64_MAX - context->schedulerTime
                                 ? UINT64_MAX
                                 : context->schedulerTime + wait->payload;
        indexScheduledProcessDelayUnlocked(context, scheduled);
        // IEEE 1800-2023 4.4-4.5: #0 resumes in Inactive/Re-Inactive before
        // the corresponding NBA barrier. The common driver arbitrates that
        // region directly; a generated single-node caller needs a boundary.
        requestFallback = !sharedDriver && wait->payload == 0;
        // At an Active handoff the runtime runs the rest of the time step, the
        // other processes and the rest of this body in the order of their
        // ranks (4.7). The plan stays installed.
        if (requestFallback && scheduled.activeHandoff) {
          context->nativeScheduleEvalCutHandoff = true;
          if (context->nativeSchedulePlan->flags &
              TALOS_RT_NATIVE_SCHEDULE_EVAL) {
            context->runtimeStepTime = context->schedulerTime;
            context->nativeScheduleClockIngressPending = true;
          }
        }
      } else {
        // Static fanout wakes a wait that it owns, whoever publishes the
        // change. Every other wait, such as that of a writer which the
        // runtime owns, needs its subscription (IEEE 1800-2023 9.4.2).
        if (ownsStaticSignalWait(action.continuation)) {
          if (!scheduled.signalSubscriptions.empty() ||
              scheduled.computedObserverWaitRegistered)
            talos_rt_unregister_signal_wait_unlocked(
                context, scheduled.signalSubscriptions, scheduled.token, false);
          scheduled.signalLatch.reset();
          break;
        }
        wait = currentWait(scheduled);
        if (!wait)
          return TALOS_RT_INVALID_FRAME;
        bool sameSignalWait =
            talos_rt_is_clock_occurrence_wait_flags(wait->flags)
                ? talos_rt_same_clock_occurrence_wait_unlocked(
                      context, wait, scheduled.token, false)
                // Events that a loop has reported belong to this new wait
                // alone.
                : !(wait->flags & TALOS_RT_WAIT_TAKE_READS) &&
                      hasSameDirectSignalWait(scheduled, wait);
        if (!sameSignalWait &&
            !talos_rt_register_signal_wait_unlocked(
                context, wait, scheduled.signalSubscriptions,
                scheduled.signalLatch, scheduled.token, false)) {
          return context->schedulerStatus;
        }
        if (sameSignalWait) {
          unparkSignalWait(context, scheduled);
          talos_rt_signal_wait_begins_unlocked(context, wait);
        }
        // Registration storage may be reused, but encountering the event
        // control arms a new wait. The latch was disarmed while this body ran.
        if (scheduled.signalLatch)
          scheduled.signalLatch->armed = true;
      }
      break;
    }
    case TALOS_RT_FRAGMENT_CONTINUE:
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.urgent = scheduled.startupProcess;
      scheduled.queuedRegion = scheduled.homeRegion;
      break;
    case TALOS_RT_FRAGMENT_PROCESS_SUSPEND:
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.explicitlySuspended = true;
      scheduled.urgent = false;
      scheduled.queuedRegion = scheduled.homeRegion;
      requestFallback = !sharedDriver;
      break;
    case TALOS_RT_FRAGMENT_TASK_CALL: {
      talos_rt_process_instance_v1 *callee = pendingCallee.get();
      if (!callee)
        return TALOS_RT_INVALID_LIFECYCLE;
      if (scheduled.callers.size() == std::numeric_limits<size_t>::max())
        return TALOS_RT_OUT_OF_RESOURCES;
      uint64_t frameDepth = 0;
      if (context->vpiState) {
        status = talos_rt_vpi_frame_depth_process(
            context, kNativeLogicalProcessTag | scheduled.token, &frameDepth);
        if (status != TALOS_RT_OK)
          return status;
      }
      scheduled.callers.reserve(scheduled.callers.size() + 1);
      scheduled.callerDepths.reserve(scheduled.callerDepths.size() + 1);
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      status = suspendNativeAOTTaskCallerUnlocked(context, scheduled);
      if (status != TALOS_RT_OK)
        return status;
      scheduled.callers.push_back(selected);
      scheduled.callerDepths.push_back({scheduled.controls.size(), frameDepth});
      updateScheduledProcessInstance(context, scheduled, callee);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.urgent = true;
      scheduled.queuedRegion = scheduled.homeRegion;
      pendingCallee.release();
      requestFallback = !sharedDriver;
      break;
    }
    default:
      return TALOS_RT_INVALID_ARGUMENT;
    }

    // A generated transition can queue the very wait that this activation
    // resuspends on. Preserve that distinct publication in the shared wait
    // state before the driver reconstructs readiness.
    if (!destroy &&
        (scheduled.suspendKind == TALOS_RT_SUSPEND_CHANGE ||
         scheduled.suspendKind == TALOS_RT_SUSPEND_EDGE) &&
        isReadyNode(selected->continuation))
      scheduled.signalTriggered = true;
    if (!destroy && !requestFallback &&
        action.kind == TALOS_RT_FRAGMENT_SUSPEND &&
        action.suspend_kind == TALOS_RT_SUSPEND_DELAY) {
      setNativeAOTDeadlineUnlocked(context, actorSlot, scheduled.wakeTime);
    } else {
      removeNativeAOTDeadlineUnlocked(context, actorSlot);
      if (!destroy && !requestFallback &&
          action.kind == TALOS_RT_FRAGMENT_CONTINUE &&
          !markNativeAOTActorReadyUnlocked(context, actorSlot))
        return TALOS_RT_INVALID_CONTINUATION;
    }
    if (destroy) {
      context->nativeScheduleActors[actorSlot] = nullptr;
      context->nativeScheduleActorTokens[actorSlot] = 0;
      context->nativeScheduleActorIndices[actorSlot] = SIZE_MAX;
    }
    if (terminationRequested) {
      status = refreshNativeAOTReadyPhaseUnlocked(context);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (context->schedulerSlotProgress == UINT64_MAX) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return context->schedulerStatus;
    }
    ++context->schedulerSlotProgress;
    ++context->signalDiagnostics.aotNodeExecutions;
  }
  if (destroy) {
    status = talos_rt_v1_process_instance_destroy(selected);
    if (status != TALOS_RT_OK)
      return status;
  }
  for (auto caller = terminatedCallers.rbegin();
       caller != terminatedCallers.rend(); ++caller) {
    status = talos_rt_v1_process_instance_destroy(*caller);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (destroy) {
    status = talos_rt_end_programs_if_any(context);
    if (status != TALOS_RT_OK)
      return status;
  }
  return requestFallback ? TALOS_RT_TIER_UNAVAILABLE : TALOS_RT_OK;
}

// Lets the fine scheduler own as many event slots as an asynchronous
// intervention requires, but returns as soon as force/assign and dirty-root
// state are reconciled at a quiescent boundary. This is a transient Tier-2/3
// handoff, not a permanent AOT deoptimization.
class NativeScheduleCleanBoundaryScope {
public:
  explicit NativeScheduleCleanBoundaryScope(talos_rt_context *context)
      : context(context) {
    ContextMutexLock lock(context);
    context->nativeScheduleStopAtCleanBoundary = true;
    context->nativeScheduleCleanBoundaryReached = false;
  }
  NativeScheduleCleanBoundaryScope(const NativeScheduleCleanBoundaryScope &) =
      delete;
  NativeScheduleCleanBoundaryScope &
  operator=(const NativeScheduleCleanBoundaryScope &) = delete;
  ~NativeScheduleCleanBoundaryScope() {
    ContextMutexLock lock(context);
    context->nativeScheduleStopAtCleanBoundary = false;
  }
  bool reached() const {
    ContextMutexLock lock(context);
    return context->nativeScheduleCleanBoundaryReached;
  }

private:
  talos_rt_context *context;
};

// Claimed periodic actors have no runtime deadline. Query the existing delay
// heap rather than walking every suspended design actor at each clock edge.
uint64_t nextPeriodicRuntimeDeadlineUnlocked(talos_rt_context *context) {
  uint64_t nextRuntimeDeadline = UINT64_MAX;
  auto considerDeadline = [&](uint64_t candidate) {
    if (candidate > context->schedulerTime)
      nextRuntimeDeadline = std::min(nextRuntimeDeadline, candidate);
  };
  if (context->nextVPITimeCallback)
    considerDeadline(*context->nextVPITimeCallback);
  if (context->nextVPISyncCallback)
    considerDeadline(*context->nextVPISyncCallback);
  auto generation = context->schedulerSelectionGeneration;
  if (auto deadline = nextScheduledProcessDelayUnlocked(context))
    considerDeadline(*deadline);
  if (generation != context->schedulerSelectionGeneration)
    return context->schedulerTime; // Drain the newly admitted delay first.
  for (const ScheduledDesignNBA &update : context->scheduledDesignNBAs)
    considerDeadline(update.dueTime);
  for (const ScheduledNBA &update : context->scheduledNBAs)
    if (!update.cancelled)
      considerDeadline(update.dueTime);
  if (!context->scheduledInertialPathNBAs.empty())
    considerDeadline(
        earliestInertial(context->scheduledInertialPathNBAs)->first.time);
  for (uint32_t region : {TALOS_RT_REGION_NBA, TALOS_RT_REGION_RE_NBA})
    if (const ScheduledManagedNBA *update =
            context->scheduledManagedNBAs.front(region))
      considerDeadline(update->dueTime);
  for (const ScheduledDesignEvent &event : context->scheduledDesignEvents)
    considerDeadline(event.dueTime);
  if (const ReplaceableEventFeatureState *replaceable =
          talos_rt_replaceable_events(context);
      replaceable && !replaceable->calendar.empty())
    considerDeadline(replaceable->calendar.begin()->first.first);
  if (!context->scheduledPassSwitchEvents.empty())
    considerDeadline(context->scheduledPassSwitchEvents.begin()->first.first);
  return nextRuntimeDeadline;
}

// Bootstrap and checkpoint work use the same actor/region arbitration as
// ordinary execution. Restrict only calendar advancement, not executor tiers.
// Generated owners run only through the coordinator, which a checkpoint
// drain (returnGeneratedIngress) leaves to the plan entry's next preparation.
talos_rt_status
drainNativeAOTCurrentSlotUnlocked(talos_rt_context *context,
                                  bool returnGeneratedIngress = false) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeSchedulePlan)
    return TALOS_RT_INVALID_LIFECYCLE;
  return runScheduler(context, {/*nativePlan=*/true, /*currentSlotOnly=*/true,
                                returnGeneratedIngress});
}

} // namespace

talos_rt_status executeNativeAOTNodeUnlocked(talos_rt_context *context,
                                             uint32_t actorSlot) {
  return executeAOTNode(context, actorSlot, /*sharedDriver=*/true);
}

// The generated clock loop writes its primary and projected aliases without
// executing their source frames. Only watches on those exact outputs need
// the runtime clock. Other watched writers have individual owner guards.
static bool watchesPeriodicOutput(talos_rt_context *context) {
  if (!context->observedWriters || !context->nativeScopedWrite)
    return false;
  const auto &watched = context->observedWriters->rootUsers;
  auto &scope = *context->nativeScopedWrite;
  auto observed = [&](uint32_t root) {
    if (!watched.count(root))
      return false;
    if (!scope.readAliasLease)
      return true;
    if (!scope.sourceClockPublishing)
      scope.aliasReprepare = true;
    return false;
  };
  for (uint32_t i = 0; i < scope.clockCount; ++i)
    if (observed(scope.clocks[i].static_state))
      return true;
  for (uint32_t i = 0; i < scope.aliasCount; ++i)
    if (observed(scope.aliases[i].target_static_state))
      return true;
  return false;
}

static bool mayProjectReadClocks(
    talos_rt_context *context, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount) {
  if (!context || !context->nativeScopedWrite || !clocks ||
      (aliasCount && !aliases))
    return 0;
  auto &scope = *context->nativeScopedWrite;
  scope.readAliasLease = true;
  scope.aliasReprepare = false;
  scope.sourceClockPublishing = false;
  if (auto *observed = context->observedWriters.get()) {
    for (uint32_t i = 0; i < clockCount; ++i)
      scope.sourceClockPublishing |=
          observed->rootUsers.count(clocks[i].static_state) != 0;
    for (uint32_t i = 0; !scope.sourceClockPublishing && i < aliasCount; ++i)
      scope.sourceClockPublishing |=
          observed->rootUsers.count(aliases[i].target_static_state) != 0;
  }
  return !scope.sourceClockPublishing;
}

// The root initializer installs these trackers for the life of the design.
// Bind each changed bit to the trackers for its two possible edges once,
// before the bootstrap takes any edges (IEEE 1800-2023 9.4.2, 14.10).
struct PeriodicClockEvents {
  std::vector<ClockOccurrenceSubscription *> rise, fall;

  void record(talos_rt_context *context, bool rising) const {
    for (auto *tracker : rising ? rise : fall)
      tracker->recordClockingOutput(context->schedulerTime,
                                    context->observedRegionEpoch);
  }
};

// Stop at the first tracked bit on entry. For the first bootstrap edge,
// collect all matches in the same order as the clocks and their copies.
static bool tracksPeriodicClock(
    const talos_rt_context *context,
    const talos_rt_native_periodic_clock_v2 *clocks, uint32_t clockCount,
    const talos_rt_native_periodic_alias_v1 *aliases, uint32_t aliasCount,
    std::vector<PeriodicClockEvents> *events = nullptr) {
  if (!context->clockOccurrences)
    return false;
  for (const auto &entry : context->clockOccurrences->clockingOutputs) {
    auto *tracker = entry.second;
    uint32_t staticID = 0;
    int64_t offset = 0;
    if (!tracker || !decodeNativeStatic(tracker->stableID, staticID, offset) ||
        offset < 0)
      continue;
    const NativeStaticState *state = findNativeStaticState(context, staticID);
    if (!state)
      continue;
    uint64_t begin = state->bitOffset + static_cast<uint64_t>(offset);
    uint64_t width = std::max<uint64_t>(tracker->bitWidth, 1);
    uint64_t end = width > UINT64_MAX - begin ? UINT64_MAX : begin + width;
    auto bind = [&](size_t index) {
      if (events->empty())
        events->resize(size_t{clockCount} + aliasCount);
      auto &event = (*events)[index];
      if (signalEdgeMatches(tracker->edge,
                            TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_POSEDGE))
        event.rise.push_back(tracker);
      if (signalEdgeMatches(tracker->edge,
                            TALOS_RT_SIGNAL_CHANGE | TALOS_RT_SIGNAL_NEGEDGE))
        event.fall.push_back(tracker);
    };
    for (uint32_t index = 0; index != clockCount; ++index)
      if (clocks[index].bit_offset >= begin && clocks[index].bit_offset < end) {
        if (!events)
          return true;
        bind(index);
      }
    for (uint32_t index = 0; index != aliasCount; ++index)
      if (aliases[index].target_static_state == staticID &&
          aliases[index].target_bit_offset >= begin &&
          aliases[index].target_bit_offset < end) {
        if (!events)
          return true;
        bind(size_t{clockCount} + index);
      }
  }
  return events && !events->empty();
}

static talos_rt_status preparePeriodicClock(
    talos_rt_context *context, const talos_rt_native_schedule_node *nodes,
    uint32_t nodeCount, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount, uint64_t *nextEdges,
    talos_rt_native_periodic_control_v1 *outControl, uint32_t *useViews) {
  if (useViews)
    *useViews = 0;
  if (!context || !nodes || nodeCount == 0 || !clocks || clockCount == 0 ||
      (aliasCount != 0 && !aliases) || !nextEdges || !outControl ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context)
    return TALOS_RT_INVALID_ARGUMENT;
  // Once a tracked clock returns to the runtime, leave it there. A waiter
  // can hand it back on every cycle (14.11), before the loop takes an edge.
  if (tracksPeriodicClock(context, clocks, clockCount, aliases, aliasCount)) {
    if (context->signalDiagnosticsEnabled)
      std::fprintf(stderr, "talos-periodic-reject=clocking-tracker\n");
    return TALOS_RT_TIER_UNAVAILABLE;
  }
  bool staticEvalIsland = context->nativeSchedulePlan &&
                          (context->nativeSchedulePlan->flags &
                           TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND) != 0;
  const bool sharedCalendar =
      context->nativeSchedulePlan && (context->nativeSchedulePlan->flags &
                                      TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC);
  if (staticEvalIsland)
    context->nativeStaticEvalIslandCertified = false;
  // Generated run_until owns `schedulerTime` directly, so its time slots
  // complete without re-entering the runtime. A loop with postponed hooks ends
  // each of them in talos_rt_v1_scheduler_postponed_slot_aot (or in the shared
  // drain) while a dump is open, which records the slot's value changes at its
  // own time (IEEE 1800-2023 21.7). Decline any other loop while a dump is
  // open rather than silently dropping slots.
  const bool postponedHooks =
      context->nativeSchedulePlan && (context->nativeSchedulePlan->flags &
                                      TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS);
  auto dumpBlocksLoop = [&] {
    return !postponedHooks && talos_rt_dump_active_unlocked(context);
  };
  if (dumpBlocksLoop() || !context->activeTriggeredEvents.empty())
    return TALOS_RT_TIER_UNAVAILABLE;
  TALOS_RT_TRY {
    talos_rt_status status =
        initializeNativeAOTNodesUnlocked(context, nodes, nodeCount);
    if (status != TALOS_RT_OK)
      return status;
    // IEEE 1800-2017 31.9.1 delayed-terminal monitors are runtime-owned until
    // the finite bootstrap prefix reaches the exact periodic handoff. Let a
    // hybrid island arbitrate its certified checkpoint continuations here so
    // their runtime subscriptions remain live during that prefix. Every plan
    // uses the shared driver's current-slot policy for this bootstrap.
    status = drainNativeAOTCurrentSlotUnlocked(context);
    if (status != TALOS_RT_OK)
      return status;
    if (context->schedulerFinishRequested.load(std::memory_order_relaxed))
      return TALOS_RT_TIER_UNAVAILABLE;
    constexpr uint32_t maxPeriodicBootstrapSteps = 4096;
    uint32_t periodicBootstrapSteps = 0;
    auto advanceBootstrap = [&]() -> talos_rt_status {
      talos_rt_status status;
      {
        NativeScheduleStepScope step(context, UINT32_MAX, false);
        status = runScheduler(context);
      }
      if (status != TALOS_RT_OK)
        return status;
      // The one-action restriction ends before draining the slot.
      // A resumed child can release a join or enqueue another ready waiter;
      // those Active events must complete before the next clock deadline.
      status = drainNativeAOTCurrentSlotUnlocked(context);
      if (status != TALOS_RT_OK)
        return status;
      return context->schedulerFinishRequested.load(std::memory_order_relaxed)
                 ? TALOS_RT_TIER_UNAVAILABLE
                 : TALOS_RT_OK;
    };
    // A clock may still be suspended in its one-time prefix. Let the
    // ordinary scheduler reach the recurring delay, retaining all intervening
    // events (lrm-2023.txt:14732-14736), before inspecting the clock levels.
    for (uint32_t i = 0; i < clockCount; ++i) {
      const auto &clock = clocks[i];
      if (clock.actor_slot >= context->nativeScheduleActors.size())
        return TALOS_RT_INVALID_ARGUMENT;
      for (;;) {
        auto *actor = context->nativeScheduleActors[clock.actor_slot];
        if (!actor)
          return TALOS_RT_TIER_UNAVAILABLE;
        if (actor->continuation == clock.continuation)
          break;
        if (periodicBootstrapSteps++ == maxPeriodicBootstrapSteps)
          return TALOS_RT_TIER_UNAVAILABLE;
        status = advanceBootstrap();
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    // The loop and its bootstrap both implement inversion by toggling a
    // known bit. Check every source before projecting aliases or taking any
    // edges. X and Z need the original process (lrm-2023.txt:18186-18196).
    const auto *plan = context->nativeSchedulePlan;
    auto clocksKnown = [&] {
      for (uint32_t i = 0; i < clockCount; ++i)
        if (byteBit(plan->state_unknown, clocks[i].bit_offset))
          return false;
      return true;
    };
    for (uint32_t i = 0; i < clockCount; ++i)
      if (clocks[i].bit_offset >= plan->state_bit_count)
        return TALOS_RT_INVALID_CONTINUATION;
    if (!clocksKnown())
      return TALOS_RT_TIER_UNAVAILABLE;
    if (useViews) {
      if (!sharedCalendar || !context->nativeScopedWrite)
        return TALOS_RT_INVALID_LIFECYCLE;
      // Only a prepared loop can project a clock. Establish the value proof
      // after the startup or checkpoint actors have actually settled. If a
      // copy is pending, keep primary clock ownership and run its real writer.
      bool project = mayProjectReadClocks(context, clocks, clockCount, aliases,
                                          aliasCount);
      const auto *plan = context->nativeSchedulePlan;
      uint32_t mismatch = UINT32_MAX;
      for (uint32_t i = 0; project && i < aliasCount; ++i) {
        const auto &view = aliases[i];
        if (view.source_bit_offset >= plan->state_bit_count ||
            view.target_bit_offset >= plan->state_bit_count ||
            view.driver_bit_offset >= plan->state_bit_count)
          return TALOS_RT_LAYOUT_MISMATCH;
        const bool level = byteBit(plan->state_value, view.source_bit_offset);
        if (byteBit(plan->state_unknown, view.source_bit_offset) ||
            byteBit(plan->state_unknown, view.target_bit_offset) ||
            byteBit(plan->state_value, view.target_bit_offset) != level) {
          mismatch = i;
          project = false;
        }
      }
      auto &scope = *context->nativeScopedWrite;
      if (context->signalDiagnosticsEnabled && !scope.reportedViewSelection) {
        std::fprintf(stderr,
                     "talos-read-clock-views selected=%u candidates=%u "
                     "first_mismatch=%u\n",
                     project ? aliasCount : 0u, aliasCount, mismatch);
        scope.reportedViewSelection = true;
      }
      if (project) {
        // The copy plan proves an undelayed sole contributor to each
        // resolved bit (6.6.1, 23.3.3.7). Direct evaluation can leave its
        // private contribution unmaterialized. Reconstruct it from the
        // resolved net before the loop maintains both images on each edge.
        // The net itself and its observable transition history stay intact.
        for (uint32_t i = 0; i < aliasCount; ++i) {
          const auto &view = aliases[i];
          if (view.driver_bit_offset == view.target_bit_offset)
            continue;
          bool unknown = byteBit(plan->state_unknown, view.driver_bit_offset);
          bool level = byteBit(plan->state_value, view.target_bit_offset);
          setByteBit(plan->state_value, view.driver_bit_offset, level);
          markNativeRangeBitsUnlocked(context, view.driver_bit_offset, 1);
          if (unknown) {
            setByteBit(plan->state_unknown, view.driver_bit_offset, false);
            publishNativeKnownnessChangeUnlocked(plan, view.driver_bit_offset,
                                                 1, 1, 0);
          }
        }
      }
      // A source copy may still hold its time-zero X/Z value. Give every
      // primary its first real edge before reconsidering the projection.
      // A permanently different value keeps its original source actor.
      if (mismatch != UINT32_MAX && !scope.triedSettledClockViews) {
        scope.triedSettledClockViews = true;
        scope.recheckClockViewsAfter = 0;
        for (uint32_t i = 0; i < clockCount; ++i) {
          const auto &clock = clocks[i];
          if (clock.actor_slot >= context->nativeScheduleActorIndices.size())
            return TALOS_RT_INVALID_ARGUMENT;
          size_t index = context->nativeScheduleActorIndices[clock.actor_slot];
          if (index >= context->scheduledProcesses.size())
            return TALOS_RT_INVALID_LIFECYCLE;
          scope.recheckClockViewsAfter =
              std::max(scope.recheckClockViewsAfter,
                       context->scheduledProcesses[index].wakeTime);
        }
      }
      scope.sourceClockPublishing = !project;
      if (!project)
        aliasCount = 0;
      *useViews = project;
    }
    if (context->nativeScopedWrite) {
      auto &scope = *context->nativeScopedWrite;
      scope.clocks = clocks;
      scope.clockCount = clockCount;
      scope.aliases = aliases;
      scope.aliasCount = aliasCount;
      scope.aliasReprepare = false;
      bool watched = watchesPeriodicOutput(context);
      if (context->observedWriters)
        context->observedWriters->clockHandoff = watched;
      refreshHandoffHook(context);
      if (watched || scope.aliasReprepare)
        return TALOS_RT_TIER_UNAVAILABLE;
    }
    // Startup actors can enable waveform collection during the drain above.
    // Recheck before the periodic loop takes ownership of the clock.
    if (dumpBlocksLoop())
      return TALOS_RT_TIER_UNAVAILABLE;
    // Tier-3 initialization and finite synchronous stimulus must reach a
    // quiescent handoff before generated run_until takes ownership of the
    // periodic sources.  Execute one trusted generic action at a time while a
    // non-AOT process is runnable or subscribed to one of those sources.  A
    // persistent bytecode clock consumer remains a correctness fallback; a
    // finite consumer (for example a reset sequence) naturally disappears
    // after its last edge and pays only this cold-prefix cost.
    // LRM 4.5, 9.4.2, 10.4.2: a generated activation can also drive a
    // clock copy through an NBA rather than a forwarding alias. Drain live
    // runtime waits on generated writable bits before claiming the calendar;
    // otherwise removing that writer's checkpoint would strand its consumer.
    const GeneratedWriteRanges &generatedWrites =
        context->nativePeriodicGeneratedWrites;
    // Index immutable clock copies by root and bit so subscriptions to
    // runtime-only roots do not need to scan the complete alias inventory.
    std::vector<std::pair<uint32_t, uint64_t>> aliasBits;
    if (!sharedCalendar) {
      aliasBits.reserve(aliasCount);
      for (uint32_t i = 0; i < aliasCount; ++i)
        aliasBits.emplace_back(aliases[i].target_static_state,
                               aliases[i].target_bit_offset);
      std::sort(aliasBits.begin(), aliasBits.end());
    }
    auto subscriptionTouchesClock = [&](const auto &subscription) {
          uint32_t staticID = 0;
          int64_t offset = 0;
          if (!decodeNativeStatic(subscription.stableID, staticID, offset) ||
              offset < 0)
            return false;
          uint64_t width = std::max<uint64_t>(subscription.bitWidth, 1);
          if (generatedWrites.overlaps(staticID, static_cast<uint64_t>(offset),
                                       width))
            return true;
          const NativeStaticState *state =
              findNativeStaticState(context, staticID);
          if (!state)
            return false;
          uint64_t begin = state->bitOffset + static_cast<uint64_t>(offset);
          uint64_t end =
              width > UINT64_MAX - begin ? UINT64_MAX : begin + width;
          for (uint32_t index = 0; index != clockCount; ++index)
            if (clocks[index].bit_offset >= begin &&
                clocks[index].bit_offset < end)
              return true;
          auto alias = std::lower_bound(aliasBits.begin(), aliasBits.end(),
                                        std::pair{staticID, begin});
          return alias != aliasBits.end() && alias->first == staticID &&
                 alias->second < end;
        };
    auto hasGeneratedPeriodicOwner =
        [&](uint32_t actorSlot, uint32_t continuation,
            const SignalSubscription &subscription) {
          if (actorSlot == UINT32_MAX)
            return false;
          uint32_t staticID = 0;
          int64_t offset = 0;
          if (!decodeNativeStatic(subscription.stableID, staticID, offset) ||
              offset < 0)
            return false;
          uint64_t subscriptionLow = static_cast<uint64_t>(offset);
          uint64_t subscriptionWidth =
              std::max<uint64_t>(subscription.bitWidth, 1);
          uint64_t subscriptionEnd = subscriptionLow + subscriptionWidth;
          // LRM 9.4.2: ownership requires the exact continuation and an
          // overlapping selection. A clock has an entry for each of its
          // readers, and each reader's wait asks here, so search.
          const auto *entries = context->nativeScheduleFanoutEntries;
          auto key = [&](uint64_t index) {
            const auto &entry = entries[index];
            return std::tuple{entry.static_state, entry.actor_slot,
                              entry.continuation};
          };
          auto &sorted = context->nativePeriodicFanoutByActor;
          if (sorted.empty()) {
            uint64_t count = context->nativeScheduleFanoutEntryCount;
            for (uint64_t index = 0; index != count; ++index)
              if (fanoutRoute(entries[index]) != TALOS_RT_FANOUT_RUNTIME &&
                  entries[index].bit_width != 0)
                sorted.push_back(index);
            std::sort(sorted.begin(), sorted.end(),
                      [&](uint64_t lhs, uint64_t rhs) {
                        return key(lhs) < key(rhs);
                      });
          }
          const std::tuple wanted{staticID, actorSlot, continuation};
          for (auto it =
                   std::lower_bound(sorted.begin(), sorted.end(), wanted,
                                    [&](uint64_t index, const auto &value) {
                                      return key(index) < value;
                                    });
               it != sorted.end() && key(*it) == wanted; ++it) {
            const auto &entry = entries[*it];
            if (entry.low_bit < subscriptionEnd &&
                subscriptionLow < entry.low_bit + entry.bit_width)
              return true;
          }
          return false;
        };
    auto hasTier3PeriodicWork = [&] {
      ContextMutexLock lock(context);
      // Every unstarted or nonsuspended process is in the existing poll
      // index. Blocked generated actors have neither a poll entry nor a live
      // subscription, so a periodic bootstrap must not walk their frames on
      // each edge. Scheduling, resumption and task handoff maintain this
      // index even when the bootstrap creates new processes.
      for (uint64_t token : context->nativePollCandidates) {
        const ScheduledProcess *scheduled =
            findScheduledProcess(context, token);
        if (!scheduled || !scheduled->instance || scheduled->phase != 0)
          continue;
        if (!scheduled->started ||
            scheduled->suspendKind == TALOS_RT_SUSPEND_NONE) {
          if (context->signalDiagnosticsEnabled)
            std::fprintf(stderr,
                         "talos-periodic-bootstrap=runnable actor=%u "
                         "continuation=%u initial=%u started=%u suspend=%u\n",
                         scheduled->aotActorSlot,
                         scheduled->instance->continuation,
                         scheduled->initialProcess, scheduled->started,
                         scheduled->suspendKind);
          return true;
        }
      }
      // Direct and computed signal waits already have an exact live index.
      // A wide subscription occupies several buckets; its first slot suffices
      // because the overlap check below uses the subscription's full range.
      for (const auto &[key, bucket] : context->signalSubscriptionBuckets) {
        (void)key;
        for (const auto &entry : bucket) {
          const auto *subscription = entry.subscription;
          if (!subscription || entry.slotIndex != 0 ||
              (subscription->target != SignalSubscription::NativeDirectWait &&
               subscription->target !=
                   SignalSubscription::NativeComputedWait) ||
              !subscriptionTouchesClock(*subscription))
            continue;
          const ScheduledProcess *scheduled =
              findScheduledProcess(context, subscription->waiterToken);
          if (scheduled && scheduled->instance && scheduled->phase == 0 &&
              !hasGeneratedPeriodicOwner(scheduled->aotActorSlot,
                                         scheduled->instance->continuation,
                                         *subscription)) {
            if (context->signalDiagnosticsEnabled)
              std::fprintf(stderr,
                           "talos-periodic-bootstrap=subscription actor=%u "
                           "continuation=%u initial=%u\n",
                           scheduled->aotActorSlot,
                           scheduled->instance->continuation,
                           scheduled->initialProcess);
            return true;
          }
        }
      }
      // Repeat event controls and clock coordinators subscribe through
      // clockOccurrences rather than signalSubscriptionBuckets (IEEE 1800-2023
      // 9.4.5, 31.7). Keep draining in the ordinary scheduler while a live
      // waiter watches a clock, its alias, or a generated write.
      if (context->clockOccurrences) {
        for (const auto &[logicalToken, subscriptions] :
             context->clockOccurrences->subscriptions) {
          if (logicalToken == 0)
            continue;
          for (const auto &subscription : subscriptions) {
            if (!subscription || !subscription->native ||
                !subscriptionTouchesClock(*subscription))
              continue;
            const ScheduledProcess *scheduled =
                findScheduledProcess(context, subscription->waiterToken);
            if (scheduled && scheduled->instance && scheduled->phase == 0) {
              if (context->signalDiagnosticsEnabled)
                std::fprintf(stderr,
                             "talos-periodic-bootstrap=clock-occurrence "
                             "actor=%u continuation=%u initial=%u\n",
                             scheduled->aotActorSlot,
                             scheduled->instance->continuation,
                             scheduled->initialProcess);
              return true;
            }
          }
        }
      }
      for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || task.phase != 0)
          continue;
        if (!task.started || task.suspendKind == TALOS_RT_SUSPEND_NONE)
          return true;
        for (const auto &subscription : task.signalSubscriptions)
          if (subscription && subscriptionTouchesClock(*subscription))
            return true;
        if (context->clockOccurrences) {
          auto counted = context->clockOccurrences->subscriptions.find(task.id);
          if (counted != context->clockOccurrences->subscriptions.end())
            for (const auto &subscription : counted->second)
              if (subscription && subscriptionTouchesClock(*subscription))
                return true;
        }
      }
      return false;
    };
    auto periodicFanoutMatches =
        [&](const talos_rt_static_fanout_entry &entry,
            const talos_rt_native_periodic_clock_v2 &clock) {
          if (entry.static_state != clock.static_state || entry.bit_width == 0)
            return false;
          const NativeStaticState *state =
              findNativeStaticState(context, clock.static_state);
          if (!state || clock.bit_offset < state->bitOffset ||
              clock.bit_offset - state->bitOffset >= state->bitWidth)
            return false;
          uint64_t localBit = clock.bit_offset - state->bitOffset;
          return entry.low_bit <= localBit &&
                 localBit - entry.low_bit < entry.bit_width;
        };
    auto aliasTargetFanoutMatches =
        [&](const talos_rt_static_fanout_entry &entry,
            const talos_rt_native_periodic_alias_v1 &alias) {
          if (entry.static_state != alias.target_static_state ||
              entry.bit_width == 0)
            return false;
          const NativeStaticState *state =
              findNativeStaticState(context, alias.target_static_state);
          if (!state || alias.target_bit_offset < state->bitOffset ||
              alias.target_bit_offset - state->bitOffset >= state->bitWidth)
            return false;
          uint64_t localBit = alias.target_bit_offset - state->bitOffset;
          return entry.low_bit <= localBit &&
                 localBit - entry.low_bit < entry.bit_width;
        };
    auto isLiveFanout = [&](const talos_rt_static_fanout_entry &entry) {
      const ScheduledProcess *scheduled = findArmedSignalWait(
          context, entry.actor_slot, entry.continuation);
      return scheduled && !scheduled->signalTriggered;
    };
    auto isPeriodicFanout = [&](const talos_rt_static_fanout_entry &entry) {
      for (uint32_t clockIndex = 0; clockIndex != clockCount; ++clockIndex)
        if (periodicFanoutMatches(entry, clocks[clockIndex]))
          return true;
      for (uint32_t aliasIndex = 0; aliasIndex != aliasCount; ++aliasIndex)
        if (aliasTargetFanoutMatches(entry, aliases[aliasIndex]))
          return true;
      return false;
    };
    auto missingPeriodicFanoutActive = [&] {
      // A generated owner remains generated even when its source process is
      // classified as an initial process (always/always_comb use that
      // lifecycle flag too). Finite unsupported stimulus remains explicitly
      // runtime-owned until its continuation terminates.
      for (uint64_t index : context->nativeScheduleRuntimeFanoutIndices) {
        const auto &entry = context->nativeScheduleFanoutEntries[index];
        if (!isPeriodicFanout(entry) ||
            entry.actor_slot >= context->nativeScheduleActors.size())
          continue;
        talos_rt_process_instance_v1 *actor =
            context->nativeScheduleActors[entry.actor_slot];
        if (actor && actor->continuation == entry.continuation &&
            isLiveFanout(entry)) {
          if (context->signalDiagnosticsEnabled)
            std::fprintf(stderr,
                         "talos-periodic-bootstrap=fanout actor=%u "
                         "continuation=%u initial=%u reserved=%u\n",
                         entry.actor_slot, entry.continuation, 1u,
                         entry.reserved);
          return true;
        }
      }
      return false;
    };
    std::vector<PeriodicClockEvents> events;
    bool firstEdge = true;
    struct MissingActivation {
      uint32_t node;
      uint32_t actor;
      uint32_t continuation;
    };
    std::vector<MissingActivation> activated;
    std::vector<size_t> hiddenClocks;
    while (!sharedCalendar) {
      // A process waiting through a subscription can return to its wait
      // in any slot, as after a task call that takes time (9.4.2, 13.3).
      // These edges serve only fanout and trackers, so ask before each one.
      // A procedural assign or force can hold a clock or its copy even with
      // VPI off. Run the source processes while an override may mask the edge
      // (IEEE 1800-2023 10.6.1, 10.6.2).
      if (hasTier3PeriodicWork() || context->overridesActive()) {
        if (periodicBootstrapSteps++ == maxPeriodicBootstrapSteps) {
          if (context->signalDiagnosticsEnabled)
            std::fprintf(stderr, "talos-periodic-reject=tier3-bootstrap\n");
          return TALOS_RT_TIER_UNAVAILABLE;
        }
        if (context->wakeupCheck && context->wakeupCheck->aliasCount)
            [[unlikely]]
          talos_rt_end_clock_copies_unlocked(context);
        status = advanceBootstrap();
        if (status != TALOS_RT_OK)
          return status;
        continue;
      }
      if (!missingPeriodicFanoutActive())
        break;
      // A runtime slot or the preceding edge can install a clock watch or
      // override. Leave the deadlines with the source processes in that case.
      if (context->vpiState && !nativeAOTTransientBoundaryClean(context))
        return TALOS_RT_TIER_UNAVAILABLE;
      if (periodicBootstrapSteps == maxPeriodicBootstrapSteps) {
        if (context->signalDiagnosticsEnabled)
          std::fprintf(stderr, "talos-periodic-reject=fanout-bootstrap\n");
        return TALOS_RT_TIER_UNAVAILABLE;
      }
      // Runtime work since the last edge may have deposited X/Z.
      if (!clocksKnown())
        return TALOS_RT_TIER_UNAVAILABLE;
      uint64_t nextTime = UINT64_MAX;
      for (uint32_t clockIndex = 0; clockIndex != clockCount; ++clockIndex) {
        size_t processIndex =
            context->nativeScheduleActorIndices[clocks[clockIndex].actor_slot];
        if (processIndex >= context->scheduledProcesses.size())
          return TALOS_RT_INVALID_CONTINUATION;
        nextTime = std::min(nextTime,
                            context->scheduledProcesses[processIndex].wakeTime);
      }
      if (nextTime == UINT64_MAX || nextTime <= context->schedulerTime)
        return TALOS_RT_INVALID_CONTINUATION;
      talos_rt_dump_slot_unlocked(context);
      status = collectBetweenTimeSlots(context);
      if (status != TALOS_RT_OK)
        return status;
      // IEEE 1800-2023 4.4, 4.5: time advances to the next nonempty time slot.
      // Runtime work due before the next edge, such as another process's
      // delay, runs in its own slot with every clock unchanged. The query must
      // not see the clocks' own deadlines, so take them out for its duration.
      hiddenClocks.clear();
      auto indexClocks = [&](uint64_t wakeTime) {
        for (size_t process : hiddenClocks) {
          context->scheduledProcesses[process].wakeTime = wakeTime;
          indexScheduledProcessDelayUnlocked(
              context, context->scheduledProcesses[process]);
        }
      };
      for (uint32_t index = 0; index != clockCount; ++index) {
        size_t process =
            context->nativeScheduleActorIndices[clocks[index].actor_slot];
        if (context->scheduledProcesses[process].wakeTime == nextTime)
          hiddenClocks.push_back(process);
      }
      indexClocks(UINT64_MAX);
      uint64_t runtimeDeadline = nextPeriodicRuntimeDeadlineUnlocked(context);
      indexClocks(nextTime);
      if (context->schedulerStatus != TALOS_RT_OK)
        return context->schedulerStatus;
      // A process whose delay ends in the slot of the edge can wait there for
      // the clock or for a variable that the slot's NBAs change. The edge
      // below and the generated commits publish no event to such a wait
      // (9.4.2), so the ordinary scheduler runs this slot, clocks included.
      if (runtimeDeadline == nextTime) {
        ++periodicBootstrapSteps;
        if (context->wakeupCheck && context->wakeupCheck->aliasCount)
            [[unlikely]]
          talos_rt_end_clock_copies_unlocked(context);
        status = advanceBootstrap();
        if (status != TALOS_RT_OK)
          return status;
        continue;
      }
      status = talos_rt_v1_scheduler_enter_periodic_aot(
          context, std::min(nextTime, runtimeDeadline));
      if (status != TALOS_RT_OK)
        return status;
      if (runtimeDeadline < nextTime) {
        if (context->wakeupCheck && context->wakeupCheck->aliasCount)
            [[unlikely]]
          talos_rt_end_clock_copies_unlocked(context);
        status = drainNativeAOTCurrentSlotUnlocked(context);
        if (status != TALOS_RT_OK)
          return status;
        if (context->schedulerFinishRequested.load(std::memory_order_relaxed))
          return TALOS_RT_TIER_UNAVAILABLE;
        continue;
      }
      // The step limit counts clock edges. The slots between them hold work
      // that any scheduler runs.
      ++periodicBootstrapSteps;

      // The initial slot can install trackers after the entry check. Bind
      // them only if the bootstrap actually takes an edge (14.10).
      if (firstEdge) {
        tracksPeriodicClock(context, clocks, clockCount, aliases, aliasCount,
                            &events);
        firstEdge = false;
      }
      // Direct bootstrap edges update the clock copies themselves in place of
      // the forwarding actors (IEEE 1800-2023 9.4.2, 23.3.3).
      if (context->wakeupCheck) [[unlikely]] {
        context->wakeupCheck->aliases = aliases;
        context->wakeupCheck->aliasCount = aliasCount;
      }
      activated.clear();
      for (uint32_t clockIndex = 0; clockIndex != clockCount; ++clockIndex) {
        const auto &clock = clocks[clockIndex];
        size_t clockProcessIndex =
            context->nativeScheduleActorIndices[clock.actor_slot];
        ScheduledProcess &clockProcess =
            context->scheduledProcesses[clockProcessIndex];
        if (clockProcess.wakeTime != nextTime)
          continue;
        uint8_t *values = context->nativeSchedulePlan->state_value;
        uint8_t *unknown = context->nativeSchedulePlan->state_unknown;
        if (!values || (!unknown && !context->twoState()))
          return TALOS_RT_LAYOUT_MISMATCH;
        uint8_t mask = uint8_t{1} << (clock.bit_offset % 8);
        bool rising = (values[clock.bit_offset / 8] & mask) == 0;
        values[clock.bit_offset / 8] ^= mask;
        if (unknown)
          unknown[clock.bit_offset / 8] &= static_cast<uint8_t>(~mask);
        markNativeRangeBitsUnlocked(context, clock.bit_offset, 1);
        // Record the edge here and on each copy, before the slot drain can
        // run a ##0, @(cb) or drive (IEEE 1800-2023 14.10, 14.11, 14.16).
        if (!events.empty())
          events[clockIndex].record(context, rising);
        uint64_t levelTime = rising ? clock.high_time : clock.low_time;
        if (levelTime > UINT64_MAX - clockProcess.wakeTime)
          return TALOS_RT_OUT_OF_RESOURCES;
        clockProcess.wakeTime += levelTime;
        // Keep the generic calendar current too: the deadline query above
        // reads it, and a bootstrap that gives up hands the clock back to the
        // generic scheduler, which wakes it only from that heap.
        indexScheduledProcessDelayUnlocked(context, clockProcess);
        setNativeAOTDeadlineUnlocked(context, clock.actor_slot,
                                     clockProcess.wakeTime);
        if (clock.coverage_point_count && !clock.coverage_points)
          return TALOS_RT_INVALID_ARGUMENT;
        for (uint64_t point = 0; point != clock.coverage_point_count; ++point) {
          status = talos_rt_v1_coverage_point_hit(
              context, clock.coverage_points[point], 1);
          if (status != TALOS_RT_OK)
            return status;
        }

        auto queueFanout =
            [&](const talos_rt_static_fanout_entry &entry) -> talos_rt_status {
          // IEEE 1800-2023 4.9.1, 9.4.2: the admitted forwarding tree is
          // updated from this same root edge below before any consumer runs.
          // A transitive forwarding actor does not need a second evaluation.
          if (fanoutRoute(entry) == TALOS_RT_FANOUT_PERIODIC_ALIAS)
            return TALOS_RT_OK;
          bool edgeMatches =
              talos_rt_is_change_wait(entry.edge) ||
              entry.edge == TALOS_RT_WAIT_EDGE_BOTH ||
              (rising && entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE) ||
              (!rising && entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE);
          if (!edgeMatches ||
              entry.actor_slot >= context->nativeScheduleActors.size() ||
              entry.kernel >= context->nativeSchedulePlan->clock_kernel_count)
            return TALOS_RT_OK;
          if (fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT) {
            const auto &kernel =
                context->nativeSchedulePlan->clock_kernels[entry.kernel];
            if (entry.merged_bit / 64 >= kernel.ingress_word_count)
              return TALOS_RT_INVALID_CONTINUATION;
            talos::runtime::publishClockKernelReady(kernel, entry.merged_bit);
            context->nativeScheduleClockIngressPending = true;
            return TALOS_RT_OK;
          }
          talos_rt_process_instance_v1 *actor =
              context->nativeScheduleActors[entry.actor_slot];
          // A finite framed process makes the whole periodic slot a runtime
          // transaction: its waiters and the generated owners of this edge
          // all run in the slot drain below, before the next edge.
          if (actor && actor->continuation == entry.continuation &&
              isLiveFanout(entry)) {
            if (std::find_if(activated.begin(), activated.end(),
                             [&](const MissingActivation &candidate) {
                               return candidate.actor == entry.actor_slot &&
                                      candidate.continuation ==
                                          entry.continuation;
                             }) == activated.end())
              activated.push_back(
                  {entry.compute_node, entry.actor_slot, entry.continuation});
            return TALOS_RT_OK;
          }
          return TALOS_RT_OK;
        };
        for (uint64_t index = 0;
             index != context->nativeScheduleFanoutEntryCount; ++index) {
          const auto &entry = context->nativeScheduleFanoutEntries[index];
          if (!periodicFanoutMatches(entry, clock))
            continue;
          bool forwardingAlias = false;
          for (uint32_t aliasIndex = 0; aliasIndex != aliasCount;
               ++aliasIndex) {
            const auto &alias = aliases[aliasIndex];
            forwardingAlias |=
                alias.source_static_state == clock.static_state &&
                alias.source_bit_offset == clock.bit_offset &&
                alias.forwarding_actor_slot == entry.actor_slot &&
                alias.forwarding_continuation == entry.continuation;
          }
          if (forwardingAlias)
            continue;
          status = queueFanout(entry);
          if (status != TALOS_RT_OK)
            return status;
        }
        for (uint32_t aliasIndex = 0; aliasIndex != aliasCount; ++aliasIndex) {
          const auto &alias = aliases[aliasIndex];
          if (alias.source_static_state != clock.static_state ||
              alias.source_bit_offset != clock.bit_offset)
            continue;
          auto writeKnownBit = [&](uint64_t bitOffset) {
            uint8_t aliasMask = uint8_t{1} << (bitOffset % 8);
            if (rising)
              values[bitOffset / 8] |= aliasMask;
            else
              values[bitOffset / 8] &= static_cast<uint8_t>(~aliasMask);
            // A two-state image has no unknown plane, as for the clock bit.
            if (unknown)
              unknown[bitOffset / 8] &= static_cast<uint8_t>(~aliasMask);
            markNativeRangeBitsUnlocked(context, bitOffset, 1);
          };
          const uint64_t target = alias.target_bit_offset;
          bool changed = !events.empty() && (byteBit(values, target) != rising ||
                                             byteBit(unknown, target));
          writeKnownBit(alias.driver_bit_offset);
          writeKnownBit(target);
          if (changed)
            events[size_t{clockCount} + aliasIndex].record(context, rising);
          for (uint64_t index = 0;
               index != context->nativeScheduleFanoutEntryCount; ++index) {
            const auto &entry = context->nativeScheduleFanoutEntries[index];
            if (!aliasTargetFanoutMatches(entry, alias))
              continue;
            status = queueFanout(entry);
            if (status != TALOS_RT_OK)
              return status;
          }
        }
      }
      std::sort(activated.begin(), activated.end(),
                [](const MissingActivation &lhs, const MissingActivation &rhs) {
                  return std::tuple{lhs.node, lhs.actor, lhs.continuation} <
                         std::tuple{rhs.node, rhs.actor, rhs.continuation};
                });
      for (const MissingActivation &activation : activated) {
        size_t processIndex =
            context->nativeScheduleActorIndices[activation.actor];
        if (processIndex >= context->scheduledProcesses.size())
          return TALOS_RT_INVALID_CONTINUATION;
        // Wake the actor exactly as the static fanout's runtime route does
        // (9.4.2), and let the ordinary slot drain below run it in any Active
        // order (4.7). A generated checkpoint reached by that drain returns
        // with the wake still queued, so the plan entry's next preparation
        // resumes this slot instead of losing the activation.
        if (!markNativeAOTActorReadyUnlocked(context, activation.actor))
          return TALOS_RT_INVALID_CONTINUATION;
        ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
        scheduled.signalTriggered = true;
        if (scheduled.signalLatch)
          scheduled.signalLatch->triggered = true;
      }
      // An unsupported cold-prefix activation may stage into a generated NBA
      // accumulator without publishing direct ingress.  It still participates
      // in the same slot-wide NBA barrier before the next periodic edge.
      if (!activated.empty())
        context->nativeScheduleClockIngressPending = true;
      status = drainNativeAOTCurrentSlotUnlocked(context);
      if (status != TALOS_RT_OK)
        return status;
      if (context->schedulerFinishRequested.load(std::memory_order_relaxed))
        return TALOS_RT_TIER_UNAVAILABLE;
    }
    // Every woken bootstrap waiter must have run before the generated loop
    // owns its source (9.4.2). A generated checkpoint can split a slot across
    // preparations, so check the queued wakes themselves rather than the
    // activations of the last edge; the AOT node loop owns any that remain.
    if (!sharedCalendar)
      for (uint64_t index : context->nativeScheduleRuntimeFanoutIndices) {
        const auto &entry = context->nativeScheduleFanoutEntries[index];
        if (!isPeriodicFanout(entry) ||
            entry.actor_slot >= context->nativeScheduleActors.size())
          continue;
        talos_rt_process_instance_v1 *actor =
            context->nativeScheduleActors[entry.actor_slot];
        size_t processIndex =
            context->nativeScheduleActorIndices[entry.actor_slot];
        if (actor && actor->continuation == entry.continuation &&
            processIndex < context->scheduledProcesses.size() &&
            context->scheduledProcesses[processIndex].instance == actor &&
            context->scheduledProcesses[processIndex].signalTriggered)
          return TALOS_RT_TIER_UNAVAILABLE;
      }

    // A finite clocked bootstrap prefix can also enable waveform collection or
    // trigger a watched named event whose expiration needs the next time step.
    if (dumpBlocksLoop() || !context->activeTriggeredEvents.empty())
      return TALOS_RT_TIER_UNAVAILABLE;

    // Check cleanliness only after the finite Tier-3/bootstrap prefix has
    // drained. Initialization and transient deposits legitimately enter with
    // dirty roots and reconcile above; persistent force/assign state must keep
    // the model on the mask-aware scheduler until release.
    // IEEE 1800-2017 Clause 31.7 samples `&&&` only after its primary event.
    // A generated write to that primary must retain runtime ownership so the
    // coordinator observes the publication. Condition handles and compiled
    // observer captures are deliberately absent from this primary-only index:
    // reading generated state cannot create a wakeup or invalidate the eval
    // closure by itself.
    if (nativeClockOccurrencePrimaryReadsGeneratedState(context,
                                                        generatedWrites)) {
      if (context->signalDiagnosticsEnabled)
        std::fprintf(stderr,
                     "talos-periodic-reject=clock-occurrence-primary\n");
      return TALOS_RT_TIER_UNAVAILABLE;
    }
    // Delayed Tier-3 work is compatible with run_until: the earliest runtime
    // deadline below becomes a branch-only checkpoint.  Reject only state
    // that invalidates direct access, callback inventories that require a
    // runtime publication, or a live runtime subscription that can actually
    // be reached by the generated closure.  Requiring scheduledDesignTasks to
    // be empty here incorrectly rejects ordinary timeout processes.
    if (!nativePeriodicAOTEnvironmentClean(context)) {
      if (context->signalDiagnosticsEnabled)
        std::fprintf(stderr, "talos-periodic-reject=dirty-environment\n");
      return TALOS_RT_TIER_UNAVAILABLE;
    }
    // A transferred owner runs its source route, which queues its NBA updates
    // with the runtime (OwnerRevocation.cpp). An exclusive loop commits only
    // generated updates, so the runtime runs each slot while an owner is
    // transferred; a transfer happens outside the loop, which prepares again
    // before it runs. A shared loop completes each NBA barrier with the
    // runtime (talos_rt_v1_scheduler_complete_eval_nba), which commits those
    // updates in the same batch (IEEE 1800-2023 4.5, lrm-2023.txt:3774).
    if (!(context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) &&
        talos_rt_owner_revocation_any_transferred(context)) {
      if (context->signalDiagnosticsEnabled)
        std::fprintf(stderr, "talos-periodic-reject=transferred-owner\n");
      return TALOS_RT_TIER_UNAVAILABLE;
    }
    // Only an indexed subscription can wake its waiter, and each one has a
    // slot-zero entry in the subscription buckets. Walk that index rather
    // than every actor, so the check costs the live runtime waiters, not the
    // size of the design (IEEE 1800-2023 9.4.2).
    if (!sharedCalendar)
      for (const auto &[key, bucket] : context->signalSubscriptionBuckets) {
        (void)key;
        for (const auto &entry : bucket) {
          const SignalSubscription *subscription = entry.subscription;
          if (!subscription || entry.slotIndex != 0 ||
              !readsGeneratedWrite(generatedWrites, *subscription))
            continue;
          const ScheduledProcess *scheduled =
              findScheduledProcess(context, subscription->waiterToken);
          if (!scheduled || !scheduled->instance || scheduled->phase != 0 ||
              scheduled->aotActorSlot != UINT32_MAX ||
              std::none_of(scheduled->signalSubscriptions.begin(),
                           scheduled->signalSubscriptions.end(),
                           [&](const auto &owned) {
                             return owned.get() == subscription;
                           }))
            continue;
          if (context->signalDiagnosticsEnabled)
            std::fprintf(stderr,
                         "talos-periodic-reject=process-subscription\n");
          return TALOS_RT_TIER_UNAVAILABLE;
        }
      }
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated || task.phase != 0)
        continue;
      for (const auto &subscription : task.signalSubscriptions)
        if (!sharedCalendar && subscription &&
            readsGeneratedWrite(generatedWrites, *subscription)) {
          if (context->signalDiagnosticsEnabled)
            std::fprintf(stderr, "talos-periodic-reject=task-subscription\n");
          return TALOS_RT_TIER_UNAVAILABLE;
        }
    }
    // A direct publication has no runtime subscriber scan.  Reject only an
    // unsupported live waiter whose source is actually writable by the
    // generated closure; dormant fanout on runtime-only state cannot be
    // reached while run_until owns the calendar and must not pessimize it.
    for (uint64_t index : context->nativeScheduleRuntimeFanoutIndices) {
      const auto &entry = context->nativeScheduleFanoutEntries[index];
      if (sharedCalendar ||
          !generatedWrites.overlaps(entry.static_state, entry.low_bit,
                                    entry.bit_width) ||
          entry.actor_slot >= context->nativeScheduleActors.size())
        continue;
      talos_rt_process_instance_v1 *actor =
          context->nativeScheduleActors[entry.actor_slot];
      if (actor && actor->continuation == entry.continuation) {
        if (context->signalDiagnosticsEnabled)
          std::fprintf(stderr, "talos-periodic-reject=live-fanout\n");
        return TALOS_RT_TIER_UNAVAILABLE;
      }
    }

    if (!sharedCalendar && !clocksKnown())
      return TALOS_RT_TIER_UNAVAILABLE;
    // Most designs have a handful of clocks among many thousands of actors.
    // A bounded scan avoids clearing an actor-sized table at every checkpoint.
    std::vector<uint8_t> claimed;
    if (clockCount > 8)
      claimed.resize(context->nativeScheduleActors.size());
    for (uint32_t index = 0; index != clockCount; ++index) {
      const auto &clock = clocks[index];
      if (clock.reserved != 0 || clock.high_time == 0 || clock.low_time == 0 ||
          clock.actor_slot >= context->nativeScheduleActors.size())
        return TALOS_RT_INVALID_ARGUMENT;
      if (claimed.empty()) {
        if (std::any_of(clocks, clocks + index, [&](const auto &prior) {
              return prior.actor_slot == clock.actor_slot;
            }))
          return TALOS_RT_INVALID_ARGUMENT;
      } else if (claimed[clock.actor_slot]++) {
        return TALOS_RT_INVALID_ARGUMENT;
      }
      size_t processIndex =
          context->nativeScheduleActorIndices[clock.actor_slot];
      if (processIndex >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_LIFECYCLE;
      ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
      talos_rt_process_instance_v1 *instance =
          context->nativeScheduleActors[clock.actor_slot];
      const NativeStaticState *state =
          findNativeStaticState(context, clock.static_state);
      if (!instance || scheduled.instance != instance || !scheduled.started ||
          scheduled.suspendKind != TALOS_RT_SUSPEND_DELAY ||
          instance->continuation != clock.continuation || !state ||
          clock.bit_offset < state->bitOffset ||
          clock.bit_offset - state->bitOffset >= state->bitWidth ||
          (!context->nativeSchedulePlan->state_unknown &&
           !context->twoState()) ||
          scheduled.wakeTime < context->schedulerTime ||
          (scheduled.wakeTime > context->schedulerTime &&
           scheduled.wakeTime - context->schedulerTime >
               std::max(clock.high_time, clock.low_time)))
        return TALOS_RT_INVALID_CONTINUATION;
      nextEdges[index] = scheduled.wakeTime;
    }
    // A read client can distinguish every variable port and its driver.
    // Start projecting only after their source events have established the
    // same known bit on all planes; a pending copy keeps its original actor.
    if (!useViews && sharedCalendar && aliasCount && context->execution &&
        (context->execution->flags &
         TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS)) {
      const auto *plan = context->nativeSchedulePlan;
      for (uint32_t index = 0; index < aliasCount; ++index) {
        const auto &alias = aliases[index];
        if (alias.source_bit_offset >= plan->state_bit_count ||
            alias.target_bit_offset >= plan->state_bit_count ||
            alias.driver_bit_offset >= plan->state_bit_count)
          return TALOS_RT_LAYOUT_MISMATCH;
        const bool source = byteBit(plan->state_value, alias.source_bit_offset);
        if (byteBit(plan->state_unknown, alias.source_bit_offset) ||
            byteBit(plan->state_unknown, alias.target_bit_offset) ||
            byteBit(plan->state_unknown, alias.driver_bit_offset) ||
            byteBit(plan->state_value, alias.target_bit_offset) != source ||
            byteBit(plan->state_value, alias.driver_bit_offset) != source)
          return TALOS_RT_TIER_UNAVAILABLE;
      }
    }
    // Validate the entire cohort and allocate its bookkeeping before detaching
    // any source, so an invalid later clock cannot partially claim the plan.
    auto *scope = context->nativeScopedWrite.get();
    bool reuseViews = useViews && scope &&
                      scope->indexedClockViews == aliases &&
                      scope->indexedViewCount == aliasCount;
    if (!sharedCalendar || !aliasCount) {
      context->nativePeriodicAliasContinuations.clear();
      context->nativePeriodicAliasSlots.clear();
    } else if (!reuseViews) {
      auto &continuations = context->nativePeriodicAliasContinuations;
      auto &slots = context->nativePeriodicAliasSlots;
      size_t actorCount = context->nativeScheduleActors.size();
      for (uint32_t i = 0; i != aliasCount; ++i) {
        if (aliases[i].forwarding_actor_slot >= actorCount)
          return TALOS_RT_INVALID_ARGUMENT;
      }
      // This index is consulted on signal publication. Keep its constant-time
      // lookup, but invalidate just the previous projection at a handoff.
      slots.reserve(aliasCount);
      if (continuations.size() != actorCount)
        continuations.assign(actorCount, UINT32_MAX);
      else
        for (uint32_t slot : slots)
          continuations[slot] = UINT32_MAX;
      slots.clear();
      for (uint32_t i = 0; i != aliasCount; ++i) {
        const auto &alias = aliases[i];
        slots.push_back(alias.forwarding_actor_slot);
        continuations[alias.forwarding_actor_slot] =
            alias.forwarding_continuation;
      }
    }
    if (scope) {
      scope->indexedClockViews = useViews ? aliases : nullptr;
      scope->indexedViewCount = useViews ? aliasCount : 0;
    }
    if (context->wakeupCheck) [[unlikely]] {
      context->wakeupCheck->aliases = aliases;
      context->wakeupCheck->aliasCount = aliasCount;
    }
    context->nativePeriodicClockActorSlots.clear();
    context->nativePeriodicClockActorSlots.reserve(clockCount);
    for (uint32_t index = 0; index != clockCount; ++index) {
      uint32_t actorSlot = clocks[index].actor_slot;
      context->nativePeriodicClockActorSlots.push_back(actorSlot);
      removeNativeAOTDeadlineUnlocked(context, actorSlot);
      // Invalidate the generic heap entry too. Shared slot drains must not
      // execute the source actor a second time (LRM 4.5, 9.4.1), so it is no
      // poll candidate either until a handoff restores its deadline.
      ScheduledProcess &source =
          context->scheduledProcesses
              [context->nativeScheduleActorIndices[actorSlot]];
      source.wakeTime = UINT64_MAX;
      context->nativePollCandidates.erase(source.token);
    }
    context->nativePeriodicTerminationRequested =
        context->schedulerFinishRequested.load(std::memory_order_relaxed) ? 1u
                                                                          : 0u;
    outControl->scheduler_time = &context->schedulerTime;
    outControl->termination_requested =
        &context->nativePeriodicTerminationRequested;
    outControl->next_runtime_deadline =
        nextPeriodicRuntimeDeadlineUnlocked(context);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    // A cbNextSimTime callback runs as the next time slot begins, whatever
    // makes that slot (IEEE 1800-2023 38.36.2, lrm-2023.txt:74377). The
    // exclusive loop enters no slot of its own edges with the runtime, so its
    // next edge is a checkpoint like a runtime deadline. No other time is one:
    // the callback never creates a slot. A shared loop enters each edge's
    // slot (talos_rt_v1_scheduler_enter_sampled_periodic_aot).
    if (!sharedCalendar && (context->preponedSlotHooks & kVPINextTimeSlotHook))
      for (uint32_t index = 0; index != clockCount; ++index) {
        uint64_t edge = nextEdges[index];
        if (edge == context->schedulerTime) {
          // This edge ends the current level; the next one ends the other.
          const auto &clock = clocks[index];
          bool high = byteBit(context->nativeSchedulePlan->state_value,
                              clock.bit_offset);
          edge += std::min(high ? clock.low_time : clock.high_time,
                           UINT64_MAX - edge);
        }
        outControl->next_runtime_deadline =
            std::min(outControl->next_runtime_deadline, edge);
      }
    outControl->postponed_slot_hooks = &context->postponedSlotHooks;
    outControl->slot_watches = &context->slotWatches;
    if (context->postponedSlotHooks & kMonitorSlotHook)
      talos_rt_refresh_slot_watches_unlocked(context);
    outControl->time_step_published = &context->timeStepPublished;
    // The loop reads the postponed byte afresh after this; a disarm by the
    // bootstrap's own slot dumps above needs no transient handoff.
    context->postponedHooksDisarmed = false;
    context->postponedObserversPending = false;
    context->nativePeriodicRuntimeDeadline = outControl->next_runtime_deadline;
    context->nativePeriodicDelayEpoch = context->processDelayEpoch;
    context->nativePeriodicControl = outControl;
    if (context->signalDiagnosticsEnabled) {
      ++context->signalDiagnostics.periodicPreparations;
      context->signalDiagnostics.periodicClocksHighWater = std::max<uint64_t>(
          context->signalDiagnostics.periodicClocksHighWater, clockCount);
    }
    if (staticEvalIsland)
      context->nativeStaticEvalIslandCertified = !sharedCalendar;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

/// Preparation can take direct clock edges of its own; settle their copies
/// if it returns without entering the generated loop.
static talos_rt_status preparePeriodicClockChecked(
    talos_rt_context *context, const talos_rt_native_schedule_node *nodes,
    uint32_t nodeCount, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount, uint64_t *nextEdges,
    talos_rt_native_periodic_control_v1 *outControl, uint32_t *useViews) {
  WakeupCheck *check = context ? context->wakeupCheck.get() : nullptr;
  talos_rt_status status = preparePeriodicClock(
      context, nodes, nodeCount, clocks, clockCount, aliases, aliasCount,
      nextEdges, outControl, useViews);
  if (check && status != TALOS_RT_OK && check->aliasCount) [[unlikely]] {
    TALOS_RT_TRY { talos_rt_end_clock_copies_unlocked(context); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  }
  return status;
}

extern "C" talos_rt_status talos_rt_v2_scheduler_prepare_periodic_aot(
    talos_rt_context *context, const talos_rt_native_schedule_node *nodes,
    uint32_t nodeCount, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount, uint64_t *nextEdges,
    talos_rt_native_periodic_control_v1 *outControl) {
  return preparePeriodicClockChecked(context, nodes, nodeCount, clocks,
                                     clockCount, aliases, aliasCount, nextEdges,
                                     outControl, nullptr);
}

extern "C" talos_rt_status talos_rt_v2_prepare_read_periodic(
    talos_rt_context *context, const talos_rt_native_schedule_node *nodes,
    uint32_t nodeCount, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount, uint64_t *nextEdges,
    talos_rt_native_periodic_control_v1 *outControl, uint32_t *useViews) {
  if (!useViews)
    return TALOS_RT_INVALID_ARGUMENT;
  return preparePeriodicClockChecked(context, nodes, nodeCount, clocks,
                                     clockCount, aliases, aliasCount, nextEdges,
                                     outControl, useViews);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_enter_periodic_aot(talos_rt_context *context,
                                         uint64_t time) {
  return talos_rt_v1_scheduler_enter_sampled_periodic_aot(context, time,
                                                          nullptr, nullptr);
}

// IEEE 1800-2023 4.4.3.2, 4.10 (Table 4-1), 38.36.2: a timed VPI callback
// due in the slot of a generated clock edge (cbAfterDelay, cbNextSimTime)
// runs in Pre-Active, before the edge's Active events, as the runtime
// scheduler runs it on entering a slot. The edge then stays generated only in
// an environment that the slot-end drain keeps
// (talos_rt_v1_scheduler_drain_periodic_aot); otherwise the runtime takes
// over the slot.
[[gnu::cold, gnu::noinline]] static talos_rt_status
runPreActiveVPIUnlocked(talos_rt_context *context) {
  if (context->schedulerRunningFinals || context->vpiTimeCallbackActive ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
    return TALOS_RT_TIER_UNAVAILABLE;
  talos_rt_status status =
      talos_rt_vpi_dispatch_time_callbacks_unlocked(context);
  if (status != TALOS_RT_OK)
    return status;
  if (context->destroyPending ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed) ||
      (context->nativeScopedWrite &&
       context->nativeScopedWrite->aliasReprepare) ||
      !nativePeriodicAOTEnvironmentClean(context))
    return TALOS_RT_TIER_UNAVAILABLE;
  // What the callback left due in this slot (a zero-delay put, a woken
  // process, a synchronization point) runs in the slot's drain, which follows
  // an edge without generated work only at a runtime deadline. The loop's
  // deadline includes a cbAfterDelay callback, but not a cbNextSimTime one,
  // which has no time of its own.
  auto &deadline = context->nativePeriodicRuntimeDeadline;
  if (deadline > context->schedulerTime && context->nativePeriodicControl) {
    deadline = context->schedulerTime;
    context->nativePeriodicControl->next_runtime_deadline = deadline;
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_enter_sampled_periodic_aot(
    talos_rt_context *context, uint64_t time,
    const talos_rt_execution_descriptor_v1 *execution,
    talos_rt_sampled_plane_copy copy) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || time < context->schedulerTime)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Every generated clock loop, and the one that prepares it, leaves a time
  // slot here or through its postponed hook.
  if (context->wakeupCheck && time > context->schedulerTime &&
      !talos_rt_check_wakeups_unlocked(context)) [[unlikely]]
    return context->schedulerStatus;
  context->schedulerTime = time;
  talos_rt_status status = enterSchedulerTimeSlotUnlocked(
      context, execution && execution == context->execution ? copy : nullptr);
  if (status == TALOS_RT_OK && context->nextVPITimeCallback &&
      *context->nextVPITimeCallback <= time) [[unlikely]]
    return runPreActiveVPIUnlocked(context);
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_prepare_eval_nba(talos_rt_context *context,
                                       uint32_t *outRegion) {
  return talos_rt_v1_scheduler_prepare_eval_nba_local(context, UINT32_MAX,
                                                      outRegion);
}

// Each entry fixes its options, and the coordinator asks several times a step.
__attribute__((always_inline)) static inline talos_rt_status
prepareEvalNBALocal(talos_rt_context *context, uint32_t localRegion,
                    uint32_t *outRegion, bool writable,
                    RuntimeDrain *drained = nullptr,
                    bool selectBarrier = true) {
  if (localRegion != UINT32_MAX && localRegion != TALOS_RT_REGION_NBA)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!context || !outRegion || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeSchedulePlan ||
      !(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return TALOS_RT_INVALID_LIFECYCLE;
  // Active captures cannot authorize an NBA in the middle of Reactive/Re-NBA
  // (LRM 4.5). Return the continuation so it can export at this real cut.
  if (context->schedulerDrainingReactive)
    return TALOS_RT_TIER_UNAVAILABLE;
  SchedulerRunOptions options;
  options.nativePlan = true;
  options.currentSlotOnly = true;
  options.stopBeforeNBA = true;
  options.localPendingNBARegion = localRegion;
  options.stopBeforeUnscopedActors = writable;
  auto status = runScheduler(context, options, drained);
  if (status != TALOS_RT_OK)
    return status;
  if (context->nativeScheduleDeoptimized)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (context->schedulerFinishRequested.load(std::memory_order_relaxed)) {
    // The cut ran a $finish and the final procedures (IEEE 1800-2023 9.2.3):
    // nothing of this slot may run or commit after them.
    *outRegion = TALOS_RT_EVAL_NBA_TERMINATED;
    return TALOS_RT_OK;
  }
  // The continuation will consume every newly published fine ingress bit.
  // This flag belongs to the outer scheduler trampoline, not another queue.
  context->nativeScheduleClockIngressPending = false;
  *outRegion =
      selectBarrier
          ? std::min(nextDueNBABarrierRegionUnlocked(context), localRegion)
          : UINT32_MAX;
  return orderGeneratedCommitUnlocked(context, *outRegion);
}

static talos_rt_status prepareQuietEvalNBA(talos_rt_context *context,
                                           uint32_t *outRegion, uint64_t *cut,
                                           bool selectBarrier) {
  if (!context || !outRegion || !cut)
    return TALOS_RT_INVALID_ARGUMENT;
  if (activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      !context->nativeSchedulePlan ||
      !(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return TALOS_RT_INVALID_LIFECYCLE;
  // Under the calendar lock only quiet captures preserve the stamp.
  // They cannot wake runtime work. A drain that left #0 waiting expires
  // with the last generated Active bit (IEEE 1800-2023 4.4.2.3, 4.5).
  if (cut[0] && cut[0] == context->schedulerSelectionGeneration &&
      cut[1] == context->schedulerTime &&
      (cut[2] >> 1) == context->schedulerSlotProgress &&
      cut[3] == context->schedulerEpoch &&
      cut[4] == context->nextSchedulerSequence &&
      context->schedulerStatus == TALOS_RT_OK && vpiQuietBeforeNBA(context) &&
      !context->schedulerFinishRequested.load(std::memory_order_relaxed) &&
      ((cut[2] & 1) || generatedActivePending(context))) {
    const uint32_t region =
        selectBarrier ? nextDueNBABarrierRegionUnlocked(context) : UINT32_MAX;
    if (region >= TALOS_RT_REGION_NBA) {
      *outRegion = region;
      context->nativeScheduleClockIngressPending = false;
      if (context->signalDiagnosticsEnabled)
        ++context->signalDiagnostics.reusedNBACuts;
      return orderGeneratedCommitUnlocked(context, region);
    }
  }
  cut[0] = 0;
  RuntimeDrain drained = RuntimeDrain::None;
  auto status = prepareEvalNBALocal(context, UINT32_MAX, outRegion, false,
                                    &drained, selectBarrier);
  // Keep the five-word cut ABI. Skip caching if progress needs all 64 bits.
  if (drained != RuntimeDrain::None && status == TALOS_RT_OK &&
      context->schedulerSlotProgress <= UINT64_MAX / 2 &&
      !context->wakeupCheck && *outRegion != TALOS_RT_EVAL_NBA_TERMINATED &&
      !context->nativeScheduleSingleStep && !context->schedulerCohortEnabled &&
      !context->nativeStaticEvalIslandCertified &&
      !context->activeNativeProcess && !context->designTaskExecuting &&
      !context->activeLogicalProcessToken && !context->coverage &&
      !context->saif && vpiQuietBeforeNBA(context) && !context->powerNBAs &&
      !context->clockOccurrences && !context->exactEvents &&
      !context->prioritySignalPending && !context->overridesActive() &&
      context->stateValue.shared() &&
      reinterpret_cast<const uint8_t *>(context->stateValue.data()) ==
          context->nativeSchedulePlan->state_value &&
      (!context->nativeSchedulePlan->state_unknown ||
       (context->stateUnknown.shared() &&
        reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) ==
            context->nativeSchedulePlan->state_unknown))) {
    cut[0] = context->schedulerSelectionGeneration;
    cut[1] = context->schedulerTime;
    cut[2] = (context->schedulerSlotProgress << 1) |
             (drained == RuntimeDrain::ActiveAndInactive);
    cut[3] = context->schedulerEpoch;
    cut[4] = context->nextSchedulerSequence;
  }
  return status;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_prepare_quiet_eval_nba(
    talos_rt_context *context, uint32_t *outRegion, uint64_t *cut) {
  return prepareQuietEvalNBA(context, outRegion, cut, true);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_drain_clocked_active(talos_rt_context *context,
                                           uint32_t *outRegion, uint64_t *cut) {
  return prepareQuietEvalNBA(context, outRegion, cut, false);
}

extern "C" uint32_t
talos_rt_v1_scheduler_clocked_nba_region(talos_rt_context *context) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context)
    return UINT32_MAX;
  const uint32_t region = nextDueNBABarrierRegionUnlocked(context);
  if (talos_rt_status status = orderGeneratedCommitUnlocked(context, region);
      status != TALOS_RT_OK) [[unlikely]] {
    context->schedulerStatus = status;
    return UINT32_MAX;
  }
  return region;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_prepare_eval_nba_local(
    talos_rt_context *context, uint32_t localRegion, uint32_t *outRegion) {
  return prepareEvalNBALocal(context, localRegion, outRegion, false);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_prepare_eval_nba_local_write(
    talos_rt_context *context, uint32_t localRegion, uint32_t *outRegion) {
  return prepareEvalNBALocal(context, localRegion, outRegion, true);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_complete_eval_nba(talos_rt_context *context,
                                        uint32_t region, uint32_t changed) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeSchedulePlan ||
      !(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      region != TALOS_RT_REGION_NBA)
    return TALOS_RT_INVALID_LIFECYCLE;
  // The next round of the NBA region has its own order.
  endOrderedNBAsUnlocked(context);
  refreshStaticNBAAccumulatorsPending(context);
  // A queue prefix can publish generated ingress without changing its final
  // value. Preserve that ingress on any subsequent handoff as well.
  context->nativeScheduleClockIngressPending = true;
  SchedulerRunOptions options;
  options.nativePlan = true;
  options.currentSlotOnly = true;
  options.completeNBABarrier = region;
  options.generatedNBAChanged = changed != 0;
  return runScheduler(context, options);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_drain_periodic_aot(
    talos_rt_context *context, talos_rt_native_periodic_control_v1 *control) {
  if (!context || !control || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeSchedulePlan ||
      !(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC))
    return TALOS_RT_INVALID_LIFECYCLE;
  // IEEE 1800-2023 4.4-4.6, 9.4.1, 10.4.2: finish runtime Active work
  // before the common NBA barrier, then settle all resulting region work.
  // Positive delays in initial blocks keep their exact time and continuation.
  auto status = drainNativeAOTCurrentSlotUnlocked(context);
  if (status != TALOS_RT_OK)
    return status;
  if (auto *scope = context->nativeScopedWrite.get()) {
    if (scope->recheckClockViewsAfter != UINT64_MAX &&
        context->schedulerTime >= scope->recheckClockViewsAfter) {
      scope->recheckClockViewsAfter = UINT64_MAX;
      scope->aliasReprepare = true;
    }
    if (scope->aliasReprepare)
      return TALOS_RT_TIER_UNAVAILABLE;
  }
  if (context->signalDiagnosticsEnabled)
    ++context->signalDiagnostics.periodicSlotDrains;
  if (context->schedulerFinishRequested.load(std::memory_order_relaxed))
    return TALOS_RT_OK;
  if (!nativePeriodicAOTEnvironmentClean(context) ||
      !context->activeTriggeredEvents.empty())
    return TALOS_RT_TIER_UNAVAILABLE;
  // The drain ended this slot. With postponed hooks the shared loop leaves its
  // Postponed work here (IEEE 1800-2023 4.4.2.9, 21.7); any other loop
  // returns the calendar to the runtime while a dump is open.
  if (!(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS)) {
    if (talos_rt_dump_active_unlocked(context))
      return TALOS_RT_TIER_UNAVAILABLE;
  } else if (context->postponedSlotHooks) {
    // As at every runtime slot end, a waveform the dump cannot write (an
    // untraceable selection) is reported once and never ends the run. This
    // loop rereads the byte, so a disarm needs no handoff.
    TALOS_RT_TRY {
      if (context->postponedSlotHooks & kDumpSlotHook) {
        (void)talos_rt_dump_slot_unlocked(context);
        context->postponedHooksDisarmed = false;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    // The compiler gives a plan with --debug-check-wakeups these hooks.
    if (context->wakeupCheck && !talos_rt_check_wakeups_unlocked(context))
      return context->schedulerStatus;
  }
  control->next_runtime_deadline = nextPeriodicRuntimeDeadlineUnlocked(context);
  context->nativePeriodicRuntimeDeadline = control->next_runtime_deadline;
  context->nativePeriodicDelayEpoch = context->processDelayEpoch;
  return context->schedulerStatus;
}

// The generated loop stops at its saved deadline. Only a new earlier
// deadline can shorten the run. A sync callback for this slot runs at
// the ordinary handoff after the step, except for Pre-NBA, which needs
// the runtime before the generated NBA commit (38.36.2).
static bool periodicCallbacksCovered(talos_rt_context *context) {
  const uint64_t now = context->schedulerTime;
  const uint64_t deadline = context->nativePeriodicRuntimeDeadline;
  if (auto time = context->nextVPITimeCallback;
      time && (*time <= now || *time < deadline))
    return false;
  if (auto sync = context->nextVPISyncCallback) {
    if (*sync == now)
      return (context->preponedSlotHooks & kHandoffSlotHook) &&
             !talos_rt_vpi_pre_nba_sync_due_unlocked(context);
    return *sync > now && *sync >= deadline;
  }
  return true;
}

static bool mayHaveEarlierPeriodicDeadlineUnlocked(
    const talos_rt_context *context) {
  const uint64_t deadline = context->nativePeriodicRuntimeDeadline;
  if (context->processDelayEpoch != context->nativePeriodicDelayEpoch)
    return true;
  if ((context->nextVPITimeCallback &&
       *context->nextVPITimeCallback > context->schedulerTime &&
       *context->nextVPITimeCallback < deadline) ||
      (context->nextVPISyncCallback &&
       *context->nextVPISyncCallback > context->schedulerTime &&
       *context->nextVPISyncCallback < deadline))
    return true;
  return !context->scheduledDesignNBAs.empty() ||
         !context->scheduledNBAs.empty() ||
         !context->scheduledInertialPathNBAs.empty() ||
         context->scheduledManagedNBAs.front(TALOS_RT_REGION_NBA) != nullptr ||
         context->scheduledManagedNBAs.front(TALOS_RT_REGION_RE_NBA) !=
             nullptr ||
         !context->scheduledDesignEvents.empty() ||
         !context->scheduledPassSwitchEvents.empty() ||
         (talos_rt_replaceable_events(context) &&
          !talos_rt_replaceable_events(context)->calendar.empty());
}

static bool periodicPostDrainNeedsHandoffUnlocked(talos_rt_context *context) {
  if (context->postponedHooksDisarmed ||
      (context->preponedSlotHooks &
       (kVPINextTimeSlotHook | kTriggeredSlotHook)) ||
      !nativePeriodicAOTEnvironmentClean(context))
    return true;
  if (!mayHaveEarlierPeriodicDeadlineUnlocked(context)) [[likely]]
    return false;
  uint64_t nextDeadline = nextPeriodicRuntimeDeadlineUnlocked(context);
  return nextDeadline > context->schedulerTime &&
         nextDeadline < context->nativePeriodicRuntimeDeadline;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_postponed_slot_aot(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  if (!context->nativeSchedulePlan ||
      !(context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS))
    return TALOS_RT_INVALID_LIFECYCLE;
  // A watched writer can queue ordinary NBAs inside the compiled loop.
  // Settle them before Postponed reads and dumps (1800-2023 4.4, 21.7).
  // As at every runtime slot end, a waveform the dump cannot write (an
  // untraceable selection) is reported once and never ends the run.
  TALOS_RT_TRY {
    if (context->postponedSlotHooks & kVPIWriterSlotHook) {
      context->postponedSlotHooks &= ~kVPIWriterSlotHook;
      if (auto status = drainNativeAOTCurrentSlotUnlocked(context);
          status != TALOS_RT_OK)
        return status;
      // A value callback in this drain can request $finish (38.4). Return
      // the current slot to the scheduler before the exclusive clock loop
      // consumes another deadline.
      if (context->schedulerFinishRequested.load(std::memory_order_relaxed))
        return TALOS_RT_AOT_CHECKPOINT;
      // So can one that registers a callback for an earlier time than the
      // exclusive loop's deadline (vpi_register_cb), installs a clock watch,
      // triggers a watched event, or schedules earlier runtime work: the loop
      // holds its deadline by value and takes a fresh one on re-entry.
      if (!(context->nativeSchedulePlan->flags &
            TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) &&
          periodicPostDrainNeedsHandoffUnlocked(context)) {
        context->postponedHooksDisarmed = true;
        return TALOS_RT_TIER_UNAVAILABLE;
      }
    }
    (void)talos_rt_dump_slot_unlocked(context);
    if (context->wakeupCheck && !talos_rt_check_wakeups_unlocked(context))
      return context->schedulerStatus;
    // IEEE 1800-2023 21.2.3: a $monitor argument changed in this slot. The
    // monitor runs in the runtime's Postponed region: hand the slot over once
    // (a transient handoff), then the loop resumes.
    if (context->postponedSlotHooks & kMonitorSlotHook) {
      bool triggered = false;
      if (!talos_rt_evaluate_postponed_observers_unlocked(context, triggered))
        return context->schedulerStatus;
      if (triggered) {
        context->postponedObserversPending = true;
        return TALOS_RT_TIER_UNAVAILABLE;
      }
    }
    // A shared loop rereads the byte; only an exclusive one needs the
    // re-entry a disarm requests.
    if (context->nativeSchedulePlan->flags &
        TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC)
      context->postponedHooksDisarmed = false;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_IO_ERROR; }
}

extern "C" talos_rt_status talos_rt_v2_scheduler_handoff_periodic_aot(
    talos_rt_context *context, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const uint64_t *nextEdges) {
  if (!context || !clocks || clockCount == 0 || !nextEdges ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    for (uint32_t index = 0; index != clockCount; ++index) {
      const auto &clock = clocks[index];
      if (clock.actor_slot >= context->nativeScheduleActors.size())
        return TALOS_RT_INVALID_ARGUMENT;
      size_t processIndex =
          context->nativeScheduleActorIndices[clock.actor_slot];
      if (processIndex >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_LIFECYCLE;
      ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
      if (!scheduled.instance ||
          scheduled.suspendKind != TALOS_RT_SUSPEND_DELAY ||
          scheduled.instance->continuation != clock.continuation ||
          nextEdges[index] < context->schedulerTime ||
          (nextEdges[index] == context->schedulerTime &&
           !(context->nativeSchedulePlan->flags &
             TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC)))
        return TALOS_RT_INVALID_CONTINUATION;
      if (scheduled.wakeTime != nextEdges[index]) {
        scheduled.wakeTime = nextEdges[index];
        // The generated loop bypasses the generic delay heap. Restore this
        // clock alone so checkpoint arbitration can keep the actor index
        // instead of rebuilding it for every periodic handoff.
        indexScheduledProcessDelayUnlocked(context, scheduled);
      }
      // A shared calendar may restore an edge of the current slot, which no
      // later slot entry admits.
      if (scheduled.wakeTime <= context->schedulerTime)
        context->nativePollCandidates.insert(scheduled.token);
      setNativeAOTDeadlineUnlocked(context, clock.actor_slot, nextEdges[index]);
    }
    // The generated loop no longer writes clock copies once it hands off its
    // clocks (IEEE 1800-2023 9.4.2, 23.3.3).
    if (context->wakeupCheck && context->wakeupCheck->aliasCount) [[unlikely]]
      talos_rt_end_clock_copies_unlocked(context);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_execute_aot_actor(talos_rt_context *context,
                                        uint32_t actorSlot) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Cold generated checkpoints may deliberately name a continuation that is
  // certified bytecode-only. Execute through the ordinary per-actor tier
  // selector so the activation can create its transport child without
  // admitting allocation or scheduler mutation to the generated hot closure.
  auto status = executeAOTNode(context, actorSlot);
  // A source store can synchronously invoke cbValueChange. If its client
  // finishes, return the coordinator to the scheduler before another owner
  // executes; final callbacks must see that publication point (4.10, 38.4).
  if (status == TALOS_RT_OK && context->vpiState &&
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
    return TALOS_RT_TIER_UNAVAILABLE;
  // The coordinator and this process can take turns without end, and then only
  // the runtime can settle them (SlotConvergence.h).
  if (status == TALOS_RT_OK && countsSlotRuns(context)) {
    ContextMutexLock lock(context);
    if (talos_rt_takes_slot_unlocked(context))
      return TALOS_RT_TIER_UNAVAILABLE;
  }
  return status;
}

// A watched source actor executed from an exclusive periodic loop (or a
// synchronous VPI callback it invoked) can wake runtime Active/Inactive
// waiters, arm a Pre-NBA VPI sync callback, spawn Observed/Postponed tasks
// ($strobe, assert #0, fork), queue runtime NBAs or nonblocking events (->>),
// trigger watched named events, install a watch on a periodic clock/alias, or
// schedule an earlier deadline (IEEE 1800-2023 4.4-4.5, 14.11, 15.3-15.5,
// 16.4, 38.36). Ordinary runtime NBAs and deferred events drain at slot end
// via kVPIWriterSlotHook so read-only value-change callbacks stay in the loop.
[[gnu::cold]] static talos_rt_status
finishReadGuardedActorSlowUnlocked(talos_rt_context *context, bool scheduled) {
  bool needImmediateHandoff =
      context->schedulerStatus != TALOS_RT_OK ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed) ||
      context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed) ||
      context->postponedHooksDisarmed || context->postponedObserversPending ||
      (context->preponedSlotHooks &
       (kVPINextTimeSlotHook | kTriggeredSlotHook)) ||
      !context->nativeScheduleStartedPending.empty() ||
      !context->unstartedActiveActors.empty() ||
      !context->designPollCandidates.empty() ||
      (context->designReadyCohort && context->designReadyCohort->valid) ||
      !context->processStateWatches.empty() ||
      talos_rt_vpi_pre_nba_sync_due_unlocked(context) ||
      !nativePeriodicAOTEnvironmentClean(context);
  if (!needImmediateHandoff && !context->nativePollCandidates.empty()) {
    for (uint64_t token : context->nativePollCandidates) {
      const ScheduledProcess *process = findScheduledProcess(context, token);
      if (process && process->instance && process->phase == 0 &&
          nativeProcessReady(*context, *process)) {
        needImmediateHandoff = true;
        break;
      }
    }
  }
  if (needImmediateHandoff) [[unlikely]] {
    context->postponedHooksDisarmed = true;
    deriveGeneratedIngress(context);
    return TALOS_RT_TIER_UNAVAILABLE;
  }
  if ((context->deferredImmediateTime == context->schedulerTime &&
       !context->deferredImmediateReports.empty()) ||
      (scheduled && (mayHaveEarlierPeriodicDeadlineUnlocked(context) ||
                     nextDueNBABarrierRegionUnlocked(
                         context, /*includeGenerated=*/false) != UINT32_MAX)))
    context->postponedSlotHooks |= kVPIWriterSlotHook;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_execute_read_guarded_actor(
    talos_rt_context *context, uint32_t actorSlot) {
  // Only the exclusive periodic loop calls a private dispatcher directly
  // during plan->run. Runtime-owned calls set nativeScheduleCoordinatorRunning;
  // outlined checkpoints run after plan->run returns.
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeScheduleRunning ||
      context->nativeScheduleCoordinatorRunning)
    return talos_rt_v1_scheduler_execute_aot_actor(context, actorSlot);

  // The exclusive loop advances schedulerTime directly without entering the
  // slot with the runtime. Initialize this slot before the source actor runs so
  // work it creates (events, NBAs, callbacks) belongs to this slot and is not
  // cleared or expired when the runtime drains it (IEEE 1800-2023 4.4, 15.5.3).
  if (context->schedulerPreponedTime != context->schedulerTime) {
    if (!context->preponedSlotHooks && !context->generatedNBAsOrdered &&
        !context->staticNBASlowRootsPresent &&
        context->suspendedObservedWaiters.empty() &&
        !context->schedulerCohortEnabled &&
        context->schedulerTime < context->nativePeriodicRuntimeDeadline)
        [[likely]] {
      context->schedulerPreponedTime = context->schedulerTime;
      restartSlotSteps(context);
    } else {
      talos_rt_status entered = enterSchedulerTimeSlotUnlocked(context);
      if (entered != TALOS_RT_OK)
        return entered;
    }
  }

  const uint64_t sequence = context->nextSchedulerSequence;
  const uint64_t epoch = context->schedulerEpoch;
  auto status = talos_rt_v1_scheduler_execute_aot_actor(context, actorSlot);
  if (status != TALOS_RT_OK)
    return status;

  const bool scheduled = sequence != context->nextSchedulerSequence;
  const bool quiet =
      !context->postponedHooksDisarmed && !context->postponedObserversPending &&
      !(context->preponedSlotHooks &
        (kVPINextTimeSlotHook | kVPISignalSlotHook | kTriggeredSlotHook |
         kPendingStrobeHook | kCoverageSlotHook | kNextStepSlotHook)) &&
      context->nativePollCandidates.empty() &&
      context->designPollCandidates.empty() &&
      context->unstartedActiveActors.empty() &&
      context->nativeScheduleStartedPending.empty() &&
      context->deferredImmediateReports.empty() &&
      !context->programFinishPending &&
      !context->staticNBAAccumulatorsPending &&
      context->processDelayEpoch == context->nativePeriodicDelayEpoch &&
      context->schedulerStatus == TALOS_RT_OK &&
      !context->schedulerFinishRequested.load(std::memory_order_relaxed) &&
      !context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed);
  // An unchanged blocking store publishes nothing (38.36.1). The sequence
  // counts queued updates and the epoch counts publications. The checks
  // above also cover unsequenced wakes, spawns and deferred reports (4.5).
  if (quiet && !scheduled && epoch == context->schedulerEpoch &&
      !context->preponedSlotHooks) {
    if (context->signalDiagnosticsEnabled)
      ++context->quietReadActors;
    return TALOS_RT_OK;
  }

  // Ordinary NBAs and nonblocking events need the runtime only at the end
  // of the step. A blocking store can also advance nextSchedulerSequence
  // without queueing anything, so check the queues before asking for a drain.
  if (quiet && context->scheduledInertialPathNBAs.empty() &&
      context->scheduledManagedNBAs.front(TALOS_RT_REGION_NBA) == nullptr &&
      context->scheduledManagedNBAs.front(TALOS_RT_REGION_RE_NBA) == nullptr &&
      periodicCallbacksCovered(context) &&
      !context->nativeScheduleExternalWritePending && !context->forceBitCount &&
      !context->assignBitCount && !context->nativeScheduleDirtyRootsPresent &&
      !context->vpiObservationDemand &&
      !context->activeComputedObserverWaiterCount &&
      !context->conditionalSignalSubscriptions &&
      context->processStateWatches.empty() &&
      !(context->observedWriters && context->observedWriters->clockHandoff) &&
      !context->coverage && !context->powerNBAs &&
      (!context->designReadyCohort || !context->designReadyCohort->valid) &&
      context->scheduledPassSwitchEvents.empty() &&
      !talos_rt_replaceable_events(context)) [[likely]] {
    if (scheduled && (!context->scheduledNBAs.empty() ||
                      !context->scheduledDesignEvents.empty() ||
                      !context->scheduledDesignNBAs.empty()))
      context->postponedSlotHooks |= kVPIWriterSlotHook;
    return TALOS_RT_OK;
  }

  return finishReadGuardedActorSlowUnlocked(context, scheduled);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_queue_aot_checkpoint(
    talos_rt_context *context, uint32_t actorSlot, uint32_t continuation,
    talos_rt_native_checkpoint_callback callback) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context ||
      actorSlot >= context->nativeScheduleActors.size() || continuation == 0 ||
      !callback)
    return TALOS_RT_INVALID_LIFECYCLE;
  talos_rt_process_instance_v1 *actor =
      context->nativeScheduleActors[actorSlot];
  size_t processIndex = context->nativeScheduleActorIndices[actorSlot];
  if (!actor || processIndex >= context->scheduledProcesses.size())
    return TALOS_RT_INVALID_CONTINUATION;
  ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
  if (scheduled.instance != actor || !scheduled.started ||
      scheduled.aotActorSlot != actorSlot)
    return TALOS_RT_INVALID_LIFECYCLE;
  // A process at an Active handoff does not wait, so the change is no
  // activation of it (IEEE 1800-2023 4.7, 9.4.2). The code after the handoff
  // compares its inputs with their values from before. A pulse that is over by
  // then came before the process reached its wait, which is a legal order.
  if (actor->continuation != continuation && scheduled.atActiveHandoff()) {
    continuation = actor->continuation;
    callback = [](talos_rt_context *) -> talos_rt_status {
      return TALOS_RT_OK;
    };
  }
  // The coordinator's runtime entry queues its checkpoint before a generated
  // caller the status reaches queues it again: the same activation is fine.
  if (context->nativeScheduleCheckpointActorSlot == actorSlot &&
      context->nativeScheduleCheckpointContinuation == continuation &&
      context->nativeScheduleCheckpointCallback == callback)
    return TALOS_RT_OK;
  if (context->nativeScheduleCheckpointActorSlot != UINT32_MAX ||
      context->nativeScheduleCheckpointCallback)
    return TALOS_RT_INVALID_LIFECYCLE;
  // The callback executes an outlined cold leaf; it does not resume the
  // coroutine, whose live continuation intentionally remains at the source
  // wait while Tier 1 owns this activation.  Validate the published identity
  // against the actor descriptor and installed AOT plan instead of comparing
  // it with that dormant coroutine state.
  if (!actor->descriptor || !actor->descriptor->frame_layout ||
      !validContinuation(*actor->descriptor->frame_layout, continuation) ||
      actor->continuation != continuation)
    return TALOS_RT_INVALID_CONTINUATION;
  context->nativeScheduleCheckpointActorSlot = actorSlot;
  context->nativeScheduleCheckpointContinuation = continuation;
  context->nativeScheduleCheckpointCallback = callback;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_run_aot_nodes(talos_rt_context *context,
                                    const talos_rt_native_schedule_node *nodes,
                                    uint32_t nodeCount) {
  if (!context || !nodes || nodeCount == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  {
    ContextMutexLock lock(context);
    if (!context->nativeSchedulePlan || context->nativeScheduleSingleStep ||
        context->nativeScheduleForcedSlot != UINT32_MAX ||
        context->nativeScheduleControlOnly)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_status status =
        initializeNativeAOTNodesUnlocked(context, nodes, nodeCount);
    if (status != TALOS_RT_OK)
      return status;
  }

  // Executor policy does not own a second region/calendar loop. The shared
  // driver arbitrates plan nodes together with runtime processes and updates.
  NativeAOTContextScope aotScope(context);
  NativeAOTMutexScope mutexScope(context);
  return runScheduler(context, {/*nativePlan=*/true});
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_snapshot_aot(talos_rt_context *context,
                                   talos_rt_aot_deopt_snapshot *outSnapshot) {
  if (!context || !outSnapshot)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
    if (!plan || context->nativeScheduleRunning ||
        context->nativeScheduleDeoptimized || context->activeNativeProcess)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (plan->state_bit_count != 0 &&
        (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
         !importNativeStatePlanesUnlocked(context, plan->state_value,
                                          plan->state_unknown,
                                          plan->state_bit_count)))
      return TALOS_RT_LAYOUT_MISMATCH;
    for (uint32_t root = 0; root != context->nativeScheduleNBARootCount;
         ++root) {
      if (hasGeneratedNBASlots(context->nativeScheduleNBARoots[root]))
        if (auto status = materializeGeneratedNBAAccumulatorUnlocked(
                context, root, TALOS_RT_REGION_NBA);
            status != TALOS_RT_OK)
          return status;
      GeneratedNBAStorage generated(
          context->nativeScheduleNBARoots[root].generated_accumulator,
          context->twoState());
      if (!generatedNBAStagePending(context, root))
        continue;
      if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
              context, root, generated->exec_region);
          status != TALOS_RT_OK)
        return status;
    }

    auto &actors = context->nativeScheduleSnapshotActors;
    auto &nbas = context->nativeScheduleSnapshotNBAs;
    actors.clear();
    nbas.clear();
    actors.reserve(context->nativeScheduleActors.size());
    uint32_t readyCount = 0;
    for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
         ++slot) {
      talos_rt_process_instance_v1 *instance =
          context->nativeScheduleActors[slot];
      if (!instance)
        continue;
      size_t index = context->nativeScheduleActorIndices[slot];
      if (index >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_LIFECYCLE;
      const ScheduledProcess &scheduled = context->scheduledProcesses[index];
      if (scheduled.instance != instance ||
          scheduled.token != context->nativeScheduleActorTokens[slot] ||
          scheduled.aotActorSlot != slot)
        return TALOS_RT_INVALID_LIFECYCLE;
      bool ready = !scheduled.started ||
                   scheduled.suspendKind == TALOS_RT_SUSPEND_NONE ||
                   (scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY
                        ? scheduled.wakeTime <= context->schedulerTime
                        : scheduled.signalTriggered);
      readyCount += ready;
      talos_rt_fragment_action_v1 action{
          static_cast<talos_rt_fragment_action_kind>(
              scheduled.suspendKind == TALOS_RT_SUSPEND_NONE
                  ? TALOS_RT_FRAGMENT_CONTINUE
                  : TALOS_RT_FRAGMENT_SUSPEND),
          scheduled.suspendKind,
          instance->continuation,
          scheduled.suspendKind == TALOS_RT_SUSPEND_NONE
              ? TALOS_RT_FRAGMENT_FLAGS_NONE
              : TALOS_RT_ACTION_FRAME_WAIT_RECORD,
          scheduled.waitOffset,
          scheduled.waitSize};
      actors.push_back(
          {slot, scheduled.phase,
           nativeAOTContinuationRank(scheduled, instance->continuation),
           scheduled.queuedRegion, scheduled.insertionSequence,
           scheduled.wakeTime, scheduled.waitOffset, scheduled.waitSize, action,
           scheduled.started ? 1u : 0u, ready ? 1u : 0u});
    }

    uint32_t nbaSlot = 0;
    auto appendNBA = [&](uint32_t region, uint64_t sequence, uint64_t dueTime) {
      nbas.push_back({nbaSlot++, region, sequence, dueTime});
    };
    for (const ScheduledNBA &nba : context->scheduledNBAs)
      appendNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const auto &entry : context->scheduledInertialPathNBAs) {
      const ScheduledNBA &nba = entry.second;
      appendNBA(nba.execRegion, nba.sequence, nba.dueTime);
    }
    for (const ScheduledManagedNBA &nba : context->scheduledManagedNBAs)
      appendNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const ScheduledDesignNBA &nba : context->scheduledDesignNBAs)
      appendNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const ScheduledDesignEvent &event : context->scheduledDesignEvents)
      appendNBA(event.execRegion, event.sequence, event.dueTime);
    if (const ReplaceableEventFeatureState *replaceable =
            talos_rt_replaceable_events(context))
      for (const auto &entry : replaceable->calendar) {
        const ScheduledDesignEvent &event = entry.second;
        appendNBA(event.execRegion, event.sequence, event.dueTime);
      }
    for (const auto &entry : context->scheduledPassSwitchEvents)
      appendNBA(TALOS_RT_REGION_ACTIVE, entry.first.second, entry.first.first);
    for (const StaticNBAAccumulator &accumulator :
         context->staticNBAAccumulators)
      if (accumulator.valid)
        appendNBA(accumulator.execRegion, accumulator.sequence,
                  context->schedulerTime);
    if (nbas.size() > UINT32_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;

    *outSnapshot = {sizeof(talos_rt_aot_deopt_snapshot),
                    context->schedulerTime,
                    actors.empty() ? nullptr : actors.data(),
                    static_cast<uint32_t>(actors.size()),
                    readyCount,
                    nbas.empty() ? nullptr : nbas.data(),
                    static_cast<uint32_t>(nbas.size()),
                    0,
                    context->nextSchedulerSequence};
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

namespace {
/// Marks the generated schedule's run: a generated writer may be running
/// beneath any call into the runtime (nativeScheduleRunActive).
class NativeScheduleRunScope {
public:
  explicit NativeScheduleRunScope(talos_rt_context *context)
      : context(context) {
    ContextMutexLock lock(context);
    previous = std::exchange(context->nativeScheduleRunActive, true);
  }
  NativeScheduleRunScope(const NativeScheduleRunScope &) = delete;
  NativeScheduleRunScope &operator=(const NativeScheduleRunScope &) = delete;
  ~NativeScheduleRunScope() {
    ContextMutexLock lock(context);
    context->nativeScheduleRunActive = previous;
  }

private:
  talos_rt_context *context;
  bool previous;
};
} // namespace

// This is the cold runtime boundary around a generated run-until invocation.
// Keeping it out of its caller prevents checkpoint/deoptimization state from
// extending live ranges through the generated hot loop after whole-program
// optimization. A native plan normally crosses this boundary only at startup,
// completion, or an asynchronous handoff.
extern "C" [[gnu::noinline]] talos_rt_status
talos_rt_v1_scheduler_run_aot(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  NativeScheduleRunScope run(context);
  const talos_rt_native_schedule_plan *plan = nullptr;
  bool guardedFanout = false;
  bool specializationFast = false;
  {
    ContextMutexLock lock(context);
    plan = context->nativeSchedulePlan;
    // Without a plan, report the failure generated main recorded when the
    // install was refused rather than the missing plan it caused.
    if (!plan)
      return context->schedulerStatus != TALOS_RT_OK
                 ? context->schedulerStatus
                 : TALOS_RT_INVALID_LIFECYCLE;
    if (context->nativeScheduleRunning)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (context->nativeScheduleDeoptimized)
      return runScheduler(context);
    // VPI gave a gate without delays delays before this plan was installed.
    if (context->vpiGateDelays)
      talos_rt_vpi_gate_route_unlocked(context);
    guardedFanout =
        (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT) != 0 &&
        !context->vpiObservationDemand &&
        !context->nativeScheduleExternalWritePending &&
        !context->nativeScheduleDirtyRootsPresent &&
        nativeStaticSpecializationEnvironmentClean(context);
    specializationFast = plan->specialization_fast && !hasDesignTask(context) &&
                         !context->observedWriters &&
                         !context->vpiObservationDemand &&
                         !context->nativeScheduleExternalWritePending &&
                         !context->nativeScheduleDirtyRootsPresent &&
                         nativeStaticSpecializationEnvironmentClean(context);
    if (plan->specialization_fast)
      *plan->specialization_fast = specializationFast ? 1 : 0;
    if (specializationFast && context->signalDiagnosticsEnabled)
      ++context->signalDiagnostics.aotStateFastPaths;
    context->nativeScheduleGuardedFanoutActive = guardedFanout;
    context->nativeScheduleRunning = true;
  }
  auto needsTransientHandoffUnlocked = [&] {
    return context->nativeScheduleExternalWritePending ||
           context->nativeScheduleEvalCutHandoff ||
           (context->nativeScopedWrite &&
            context->nativeScopedWrite->aliasReprepare) ||
           (context->observedWriters &&
            context->observedWriters->clockHandoff) ||
           context->nativeScheduleDirtyRootsPresent ||
           talos_rt_covergroup_strobe_work_unlocked(context) ||
           talos_rt_generated_deferred_reports_pending(context) ||
           ((context->preponedSlotHooks & kVPISignalSlotHook) &&
            talos_rt_vpi_signals_pending()) ||
           // The fine scheduler enters the step that a process asked for.
           (context->preponedSlotHooks & kNextStepSlotHook) ||
           context->vpiObservationDemand || context->forceBitCount ||
           context->assignBitCount || context->postponedHooksDisarmed ||
           context->postponedObserversPending ||
           !context->activeTriggeredEvents.empty();
  };
  auto giveUpMustWaitUnlocked = [&] {
    return (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) != 0 &&
           generatedBodySuspended(context);
  };
  auto needsTransientHandoff = [&] {
    ContextMutexLock lock(context);
    return needsTransientHandoffUnlocked();
  };
  auto handOverNBAs = [&] {
    ContextMutexLock lock(context);
    return takeOverGeneratedNBAsUnlocked(context);
  };
  auto runTransientHandoff = [&](bool &reachedBoundary) {
    if (auto handOver = handOverNBAs(); handOver != TALOS_RT_OK)
      return handOver;
    {
      ContextMutexLock lock(context);
      context->postponedHooksDisarmed = false;
      context->postponedObserversPending = false;
      context->nativeScheduleEvalCutHandoff = false;
      if (context->nativeScopedWrite)
        context->nativeScopedWrite->aliasReprepare = false;
      deriveGeneratedIngress(context);
      if (plan->state_bit_count != 0 &&
          (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
           !importNativeStatePlanesUnlocked(context, plan->state_value,
                                            plan->state_unknown,
                                            plan->state_bit_count)))
        return TALOS_RT_LAYOUT_MISMATCH;
      context->nativeScheduleRunning = true;
    }
    talos_rt_status transientStatus = TALOS_RT_OK;
    {
      NativeAOTContextScope aotScope(context);
      NativeAOTMutexScope mutexScope(context);
      NativeScheduleCleanBoundaryScope boundaryScope(context);
      // Periodic handoff restores wakeTime in the AOT calendar; checkpoint
      // arbitration can then reserve those entries for Tier 1. If a writer
      // instead sends us into the fine scheduler, rebuild its delay index
      // from those authoritative wake times before advancing time.
      for (uint32_t slot : context->nativePeriodicClockActorSlots) {
        const auto &scheduled =
            context
                ->scheduledProcesses[context->nativeScheduleActorIndices[slot]];
        if (scheduled.instance &&
            scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY) {
          indexScheduledProcessDelayUnlocked(context, scheduled);
          context->nativePollCandidates.insert(scheduled.token);
        }
      }
      transientStatus = runScheduler(context);
      reachedBoundary = boundaryScope.reached();
      if (transientStatus == TALOS_RT_OK && reachedBoundary &&
          !context->nativeScheduleNodes.empty()) {
        // The generic scheduler can advance and rearm framed actors during
        // the handoff. Its wake times are authoritative; the old AOT heap can
        // otherwise replay an expired wake or skip the recovered clock.
        for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
             ++slot) {
          auto *actor = context->nativeScheduleActors[slot];
          if (!actor) {
            removeNativeAOTDeadlineUnlocked(context, slot);
            continue;
          }
          size_t index = context->nativeScheduleActorIndices[slot];
          if (index >= context->scheduledProcesses.size() ||
              context->scheduledProcesses[index].instance != actor)
            return TALOS_RT_INVALID_LIFECYCLE;
          const auto &scheduled = context->scheduledProcesses[index];
          if (scheduled.started && !scheduled.explicitlySuspended &&
              scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY)
            setNativeAOTDeadlineUnlocked(context, slot, scheduled.wakeTime);
          else
            removeNativeAOTDeadlineUnlocked(context, slot);
        }
        transientStatus = refreshNativeAOTReadyPhaseUnlocked(context);
      }
    }
    {
      ContextMutexLock lock(context);
      if (plan->state_bit_count != 0 &&
          !handBackNativeStatePlanesUnlocked(context, plan) &&
          transientStatus == TALOS_RT_OK)
        transientStatus = TALOS_RT_LAYOUT_MISMATCH;
      // The fine scheduler has reached a canonical quiescent handback. Let the
      // generated plan perform its one promotion scan now, after the hand-back
      // and before its Tier-1 entry is invoked again. Promotion is a
      // routing choice, so a false result does not delay the handback.
      if (transientStatus == TALOS_RT_OK && reachedBoundary &&
          plan->promotion_ready)
        (void)plan->promotion_ready();
      context->nativeScheduleRunning = false;
    }
    return transientStatus;
  };

  // IEEE 1800-2023 20.2, 20.10: generated code requested the end of the
  // simulation ($finish, or $fatal's implicit $finish) and the coordinator,
  // the generated loop or a fine executor handed back TIER_UNAVAILABLE. As for
  // a checkpoint that finishes, that is no evidence against the generated
  // schedule: take over its state as every runtime handoff does and run the
  // final procedures (9.2.3) on the runtime side without snapshot
  // deoptimization. The slot's pending NBAs stay uncommitted. The request may
  // still be pending, or the final phase may already have begun (a fine
  // executor enters it); the scheduler then continues it. Empty without a
  // request.
  auto finishOnRuntimeSide = [&]() -> std::optional<talos_rt_status> {
    {
      ContextMutexLock lock(context);
      if (!context->schedulerFinishRequested.load(std::memory_order_relaxed))
        return std::nullopt;
      if (plan->state_bit_count != 0 &&
          (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
           !importNativeStatePlanesUnlocked(context, plan->state_value,
                                            plan->state_unknown,
                                            plan->state_bit_count)))
        return TALOS_RT_LAYOUT_MISMATCH;
    }
    talos_rt_status finished = runScheduler(context);
    if (finished != TALOS_RT_OK)
      return finished;
    ContextMutexLock lock(context);
    if (plan->state_bit_count != 0 &&
        !handBackNativeStatePlanesUnlocked(context, plan))
      return TALOS_RT_LAYOUT_MISMATCH;
    return finished;
  };

  // The rest of an interrupted body runs before the plan is given up. A pass
  // for that ends at a clean boundary, where the plan is left, or at a
  // checkpoint, whose callback can keep the time step going without end, as any
  // process can. The passes of one time step end at the same limit as the runs
  // of a process.
  uint64_t giveUpTime = UINT64_MAX, giveUpPasses = 0;
  auto anotherGiveUpPassUnlocked = [&] {
    if (std::exchange(giveUpTime, context->schedulerTime) !=
        context->schedulerTime)
      giveUpPasses = 0;
    return !context->convergeLimit || ++giveUpPasses < context->convergeLimit;
  };

  // The plan stopped at a synchronization point of the current time step, which
  // a value change callback asked for inside a step (IEEE 1800-2023 38.36.2).
  // The runtime runs it, and the plan goes on at the next clean boundary.
  bool synchronizationHandoff = false;
  auto synchronizationDue = [&] {
    ContextMutexLock lock(context);
    return context->nextVPISyncCallback &&
           *context->nextVPISyncCallback <= context->schedulerTime;
  };

retryNativeSchedule:;
  bool transientHandoff;
  {
    // The generated main calls this run, which no generated writer does, so
    // none runs between its steps: every writer from here on is counted.
    ContextMutexLock lock(context);
    if (context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed) &&
        !anotherGiveUpPassUnlocked()) {
      context->nativeScheduleRunning = false;
      return context->schedulerStatus = TALOS_RT_NOT_CONVERGED;
    }
    installDeferredNativeRangeSyncUnlocked(context);
    // A requested deoptimization waits for the end of an interrupted body: the
    // runtime's loop calls the coordinator up to the clean boundary.
    transientHandoff = std::exchange(synchronizationHandoff, false) ||
                       needsTransientHandoffUnlocked() ||
                       (context->nativeScheduleDeoptRequested.load(
                            std::memory_order_relaxed) &&
                        giveUpMustWaitUnlocked());
  }
  talos_rt_status status = TALOS_RT_OK;
  if (transientHandoff) {
    bool reachedBoundary = false;
    status = runTransientHandoff(reachedBoundary);
    // Priority work and generated continuations both retain the current
    // slot (IEEE 1800-2023 4.5, build/lrm-2023.txt:3759). A checkpoint from
    // the fine scheduler needs the same dispatch as one from the plan.
    if (status == TALOS_RT_AOT_CHECKPOINT ||
        status == TALOS_RT_AOT_GENERATED_CHECKPOINT)
      goto nativeCheckpoint;
    // A transient handoff's runtime scheduler can call the coordinator, whose
    // owner may request termination inline.
    if (status == TALOS_RT_TIER_UNAVAILABLE)
      if (std::optional<talos_rt_status> finished = finishOnRuntimeSide())
        return *finished;
    if (status != TALOS_RT_OK || !reachedBoundary)
      return status;
    {
      ContextMutexLock lock(context);
      guardedFanout =
          (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT) != 0 &&
          !context->vpiObservationDemand &&
          !context->nativeScheduleDirtyRootsPresent &&
          nativeStaticSpecializationEnvironmentClean(context);
      specializationFast =
          plan->specialization_fast && !hasDesignTask(context) &&
          !context->observedWriters && !context->vpiObservationDemand &&
          nativeStaticSpecializationEnvironmentClean(context);
      if (plan->specialization_fast)
        *plan->specialization_fast = specializationFast ? 1 : 0;
      context->nativeScheduleGuardedFanoutActive = guardedFanout;
      context->nativeScheduleRunning = true;
    }
  }
  // A requested deoptimization (VPIGateDelays.cpp) leaves the plan here,
  // from the entry, a checkpoint or a transient handoff alike. The request is
  // stored under the context lock, which the deoptimization takes.
  if (context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed)) {
    {
      ContextMutexLock lock(context);
      context->nativeScheduleRunning = false;
    }
    status = TALOS_RT_TIER_UNAVAILABLE;
    goto deoptimizeNativeSchedule;
  }
  {
    if (context->nativeStateSharingAllowed && !context->stateValue.shared()) {
      ContextMutexLock lock(context);
      refreshNativeStaticSpecializationFastUnlocked(context);
      if (context->schedulerStatus != TALOS_RT_OK)
        return context->schedulerStatus;
    }
    NativeAOTContextScope aotScope(context);
    // The coordinator's write footprint is open (NativeRangeSync.h).
    NativeWriterScope writer(context, NativeWriter::Open, UINT32_MAX,
                             /*generated=*/true);
    auto invoke = [&] {
      TALOS_RT_TRY { return plan->run(plan->mutable_state, context); }
      TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
      TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
    };
    if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT) != 0 ||
        guardedFanout || specializationFast) {
      NativeAOTMutexScope mutexScope(context);
      status = invoke();
    } else {
      status = invoke();
    }
  }
  {
    ContextMutexLock lock(context);
    if (plan->specialization_fast)
      *plan->specialization_fast = 0;
    context->nativeScheduleGuardedFanoutActive = false;
    if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND) != 0)
      context->nativeStaticEvalIslandCertified = false;
    if (specializationFast && status != TALOS_RT_TIER_UNAVAILABLE &&
        plan->state_bit_count != 0) {
      bool synchronized =
          (!context->nativeScheduleExternalWritePending ||
           reconcileNativeDirtyRootsToPlanesUnlocked(context, plan)) &&
          importNativeStatePlanesUnlocked(context, plan->state_value,
                                          plan->state_unknown,
                                          plan->state_bit_count);
      if (!synchronized)
        status = TALOS_RT_LAYOUT_MISMATCH;
    }
    context->nativeScheduleRunning = false;
  }
nativeCheckpoint:
  if (status == TALOS_RT_AOT_CHECKPOINT ||
      status == TALOS_RT_AOT_GENERATED_CHECKPOINT ||
      status == TALOS_RT_AOT_TIMED_CHECKPOINT) {
    bool timedCheckpoint = status == TALOS_RT_AOT_TIMED_CHECKPOINT;
    bool generatedBranchCheckpoint = false;
    talos_rt_native_checkpoint_callback checkpointCallback = nullptr;
    auto takeGeneratedCheckpointUnlocked = [&]() -> talos_rt_status {
      uint32_t actorSlot = context->nativeScheduleCheckpointActorSlot;
      talos_rt_process_instance_v1 *actor =
          actorSlot < context->nativeScheduleActors.size()
              ? context->nativeScheduleActors[actorSlot]
              : nullptr;
      if (!actor || !context->nativeScheduleCheckpointCallback ||
          !actor->descriptor || !actor->descriptor->frame_layout ||
          !validContinuation(*actor->descriptor->frame_layout,
                             context->nativeScheduleCheckpointContinuation) ||
          actor->continuation !=
              context->nativeScheduleCheckpointContinuation) {
        context->nativeScheduleCheckpointCallback = nullptr;
        context->nativeScheduleCheckpointActorSlot = UINT32_MAX;
        context->nativeScheduleCheckpointContinuation = 0;
        return TALOS_RT_INVALID_CONTINUATION;
      }
      checkpointCallback = context->nativeScheduleCheckpointCallback;
      context->nativeScheduleCheckpointCallback = nullptr;
      context->nativeScheduleCheckpointActorSlot = UINT32_MAX;
      context->nativeScheduleCheckpointContinuation = 0;
      return TALOS_RT_OK;
    };
    status = TALOS_RT_OK;
    uint64_t checkpointProgressBefore = 0;
    uint64_t checkpointTimeBefore = 0;
    {
      ContextMutexLock lock(context);
      if (plan->state_bit_count != 0 &&
          (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
           !importNativeStatePlanesUnlocked(context, plan->state_value,
                                            plan->state_unknown,
                                            plan->state_bit_count)))
        return TALOS_RT_LAYOUT_MISMATCH;
      // The generated loop may have advanced time without entering runtime
      // control. Initialize the slot before recording progress or executing
      // its callback: a later mixed drain must not reset completed work and
      // mistake a successful checkpoint for a stalled continuation.
      status = enterSchedulerTimeSlotUnlocked(context);
      if (status != TALOS_RT_OK)
        return status;
      // run_until has already advanced schedulerTime to the checkpoint. Make
      // framed AOT continuations due at that exact time visible before the
      // one-step runtime action. Without this refresh an unsupported timed
      // continuation is absent from the generic poll index, so the step can
      // advance to the next periodic clock and retry the same checkpoint
      // forever (most visibly with two independent generated clocks).
      if (!markDueNativeAOTDeadlinesUnlocked(context))
        return TALOS_RT_INVALID_CONTINUATION;
      generatedBranchCheckpoint =
          context->nativeScheduleCheckpointActorSlot != UINT32_MAX &&
          context->nativeScheduleCheckpointCallback;
      if (generatedBranchCheckpoint) {
        talos_rt_status checkpointStatus = takeGeneratedCheckpointUnlocked();
        if (checkpointStatus != TALOS_RT_OK)
          return checkpointStatus;
      }
      checkpointProgressBefore = context->schedulerSlotProgress;
      checkpointTimeBefore = context->schedulerTime;
      refreshNativeStaticSpecializationFastUnlocked(context);
    }
    // run_until stops on the last periodic edge preceding the runtime
    // deadline. Advance directly to that proven checkpoint and execute only
    // continuations due there. Polling all generic design evaluators would
    // duplicate Tier-1 ownership and can recreate the preceding slot forever.
    bool finishing = false;
    {
      NativeAOTContextScope aotScope(context);
      NativeAOTMutexScope mutexScope(context);
      if (!timedCheckpoint) {
        if (generatedBranchCheckpoint) {
          // The callback runs the rest of the coordinator's step, NBA commit
          // included. Runtime work of this slot below that commit runs first
          // (IEEE 1800-2023 4.4.2, 4.5): the activation may have been
          // runtime-driven, and the callback runs foreign code that can wake
          // runtime processes (35.5.3, 38.34). So the continuation asks at
          // its cuts, as a runtime-driven coordinator call does, and a yield
          // leaves its ready bits and staging to the coordinator call that
          // the ingress raised below makes.
          uint32_t *runtimeYield = plan->runtime_yield;
          do {
            {
              // Outlined cold leaves may also query transient managed values.
              ManagedExecutionScope managedExecution(context);
              status = managedExecution.getStatus();
              if (status == TALOS_RT_OK) {
                if (runtimeYield) {
                  // A wait that began before this call can have left marks
                  // for a call that passes its cuts.
                  context->vpiNBACapture &=
                      ~(kVPINBACaptureFirstCut | kVPINBACaptureNoYield);
                  *runtimeYield = TALOS_RT_RUNTIME_YIELD_ALLOWED;
                }
                // A leaf of the coordinator's code, which queued it.
                NativeWriterScope writer(context, NativeWriter::Open,
                                         UINT32_MAX,
                                         /*generated=*/true);
                status = checkpointCallback(context);
                if (runtimeYield)
                  *runtimeYield = TALOS_RT_RUNTIME_YIELD_COMMIT;
              }
            }
            {
              ContextMutexLock lock(context);
              if (context->schedulerSlotProgress == UINT64_MAX) {
                status = TALOS_RT_OUT_OF_RESOURCES;
                break;
              }
              ++context->schedulerSlotProgress;
              finishing |= context->schedulerFinishRequested.load(
                  std::memory_order_relaxed);
              if (context->signalDiagnosticsEnabled) {
                ++context->signalDiagnostics.aotCheckpoints;
                if (context->schedulerFinishRequested.load(
                        std::memory_order_relaxed))
                  ++context->signalDiagnostics.aotTerminalCheckpoints;
              }
            }
            if (status != TALOS_RT_AOT_GENERATED_CHECKPOINT)
              break;
            ContextMutexLock lock(context);
            status = takeGeneratedCheckpointUnlocked();
          } while (status == TALOS_RT_OK);
          if (status != TALOS_RT_OK)
            goto checkpointDone;
          if (plan->timeslot_coordinator) {
            // A checkpoint consumes only its own owner bit. Other generated
            // owners may remain ready even if this callback publishes no
            // change. Resume that closure before advancing the calendar or
            // crossing the NBA barrier (IEEE 1800-2023 4.4-4.5, 10.4.2).
            ContextMutexLock lock(context);
            context->nativeScheduleClockIngressPending = true;
          }
          // IEEE 1800-2017 Clauses 31.7 and 31.9.1 require work exposed by a
          // primary publication, and a delayed transport child created by a
          // source monitor, to enter the same time-slot ordering cohort. The
          // checkpoint callback is intentionally only one actor activation;
          // the newly enabled runtime work runs before the generated island
          // can advance to another periodic edge. With a coordinator the
          // ingress raised above makes this drain return at once: every plan
          // entry, which retryNativeSchedule re-invokes, starts with an
          // ordinary current-slot drain (prepare_periodic_aot or
          // run_aot_nodes) that runs the coordinator, then this work, before
          // run_until resumes (any Active order, 4.7).
          //
          // A callback that ended the simulation ($finish, or $stop in batch
          // mode) leaves no ordinary work to run: the runtime scheduler runs
          // the final procedures (IEEE 1800-2023 20.2, 9.2.3), as it does
          // after any generated request to finish.
          status = finishing ? runScheduler(context)
                             : drainNativeAOTCurrentSlotUnlocked(
                                   context, /*returnGeneratedIngress=*/true);
          if (status != TALOS_RT_OK)
            goto checkpointDone;
        } else {
          const bool resumeAfterSignal =
              plan->timeslot_coordinator &&
              talos_rt_v1_scheduler_priority_signal_pending(context);
          NativeScheduleStepScope step(context, UINT32_MAX, false);
          status = runScheduler(context);
          // A priority signal interrupts the coordinator between owners. The
          // remaining ready bits still belong to this slot even if the
          // cancellation itself wakes no generated process (4.5, 16.12).
          if (status == TALOS_RT_OK && resumeAfterSignal)
            context->nativeScheduleClockIngressPending = true;
        }
        if (status == TALOS_RT_OK && plan->state_bit_count != 0) {
          ContextMutexLock lock(context);
          if (!handBackNativeStatePlanesUnlocked(context, plan))
            status = TALOS_RT_LAYOUT_MISMATCH;
        }
        goto checkpointDone;
      }
      {
        ContextMutexLock lock(context);
        uint64_t deadline = context->nativePeriodicRuntimeDeadline;
        if (deadline == UINT64_MAX || deadline <= context->schedulerTime)
          status = TALOS_RT_TIER_UNAVAILABLE;
        else {
          talos_rt_dump_slot_unlocked(context);
          if (context->wakeupCheck && !talos_rt_check_wakeups_unlocked(context))
            status = context->schedulerStatus;
          context->schedulerTime = deadline;
          if (status == TALOS_RT_OK)
            status = enterSchedulerTimeSlotUnlocked(context);
        }
      }
      if (status != TALOS_RT_OK)
        goto checkpointDone;
      {
        ContextMutexLock lock(context);
        // A shared loop takes a timed checkpoint on a tie. The clock
        // sources, the delayed processes and every process the edge wakes
        // compete in the ordinary Active order for this entire slot
        // (IEEE 1800-2023 4.5, 4.7, 9.4.1-2). No coordinator may take a
        // ready bit out of that order before the next slot.
        if (plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) {
          if (auto status = endReadyBitsUnlocked(context); status != TALOS_RT_OK)
            return status;
        } else {
          // An exclusive loop retains its clocks across the checkpoint.
          for (uint32_t actorSlot : context->nativePeriodicClockActorSlots)
            removeNativeAOTDeadlineUnlocked(context, actorSlot);
        }
        if (!markDueNativeAOTDeadlinesUnlocked(context))
          return TALOS_RT_INVALID_CONTINUATION;
      }
      // Drain the checkpoint slot's runtime work with generic ordering
      // arbitration. Once generated ingress is pending the drain returns and
      // the plan entry's opening current-slot drain runs the coordinator and
      // the rest of the slot. Future calendar entries remain owned by
      // run_until.
      status = drainNativeAOTCurrentSlotUnlocked(
          context, /*returnGeneratedIngress=*/true);
      if (status == TALOS_RT_AOT_CHECKPOINT ||
          status == TALOS_RT_AOT_GENERATED_CHECKPOINT)
        goto nativeCheckpoint;
      if (status != TALOS_RT_OK)
        return status;
      {
        ContextMutexLock lock(context);
        finishing =
            context->schedulerFinishRequested.load(std::memory_order_relaxed);
      }
      if (finishing) {
        // Finish/final callbacks are an enabled synchronization checkpoint,
        // not evidence that the generated schedule is invalid. Run them on
        // the runtime side and return without snapshot deoptimization.
        status = runScheduler(context);
        if (status != TALOS_RT_OK)
          return status;
      }
      {
        ContextMutexLock lock(context);
        if (plan->state_bit_count != 0 &&
            !handBackNativeStatePlanesUnlocked(context, plan))
          return TALOS_RT_LAYOUT_MISMATCH;
      }
    }
  checkpointDone:
    // The work of a checkpoint can end at the next one in the same slot: it
    // calls the coordinator, which returns when an owner needs the runtime or
    // when a signal must resume a process before the next owner, as the end of
    // disable iff does (IEEE 1800-2023 4.5, 16.12). The remaining ready bits
    // and the staged NBAs stay where they are.
    if (status == TALOS_RT_AOT_CHECKPOINT ||
        status == TALOS_RT_AOT_GENERATED_CHECKPOINT)
      goto nativeCheckpoint;
    if (status != TALOS_RT_OK && status != TALOS_RT_TIER_UNAVAILABLE)
      return status;
    if (finishing && status == TALOS_RT_OK)
      return status;
    bool checkpointProgress = false;
    {
      ContextMutexLock lock(context);
      checkpointProgress =
          status == TALOS_RT_OK &&
          (context->schedulerSlotProgress != checkpointProgressBefore ||
           context->schedulerTime != checkpointTimeBefore ||
           context->schedulerFinishRequested.load(std::memory_order_relaxed));
      if (!checkpointProgress) {
        // A checkpointed continuation that is not directly runnable by either
        // current-slot drain must deopt transactionally. Retrying run_until
        // without observable progress would rediscover the same deadline.
        status = TALOS_RT_TIER_UNAVAILABLE;
      }
      guardedFanout =
          (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT) != 0 &&
          !context->vpiObservationDemand &&
          !context->nativeScheduleExternalWritePending &&
          !context->nativeScheduleDirtyRootsPresent &&
          nativeStaticSpecializationEnvironmentClean(context);
      specializationFast =
          plan->specialization_fast && !hasDesignTask(context) &&
          !context->observedWriters && !context->vpiObservationDemand &&
          !context->nativeScheduleExternalWritePending &&
          !context->nativeScheduleDirtyRootsPresent &&
          nativeStaticSpecializationEnvironmentClean(context);
      if (plan->specialization_fast)
        *plan->specialization_fast = specializationFast ? 1 : 0;
      context->nativeScheduleGuardedFanoutActive =
          checkpointProgress ? guardedFanout : false;
      context->nativeScheduleRunning = checkpointProgress;
    }
    if (checkpointProgress)
      goto retryNativeSchedule;
  }
  if (status == TALOS_RT_TIER_UNAVAILABLE)
    if (std::optional<talos_rt_status> finished = finishOnRuntimeSide())
      return *finished;
  // A plan is not given up in the middle of a body, whose rest only generated
  // code can run: the give-up becomes a requested one.
  if (status == TALOS_RT_TIER_UNAVAILABLE) {
    ContextMutexLock lock(context);
    if (giveUpMustWaitUnlocked()) {
      context->nativeScheduleDeoptRequested.store(true,
                                                  std::memory_order_relaxed);
      goto retryNativeSchedule;
    }
  }
  if (status == TALOS_RT_TIER_UNAVAILABLE) {
    synchronizationHandoff = synchronizationDue();
    if (synchronizationHandoff || needsTransientHandoff())
      goto retryNativeSchedule;
  }
  if (status != TALOS_RT_TIER_UNAVAILABLE)
    return status;

deoptimizeNativeSchedule:
  {
    ContextMutexLock lock(context);
    if (plan->state_bit_count != 0 &&
        (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
         !importNativeStatePlanesUnlocked(context, plan->state_value,
                                          plan->state_unknown,
                                          plan->state_bit_count)))
      return TALOS_RT_LAYOUT_MISMATCH;
  }
  {
    // The next step of the scheduler turns all ready bits into marks, those of
    // the Inactive region too.
    ContextMutexLock lock(context);
    if (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL)
      context->nativeScheduleClockIngressPending = true;
  }
  status = handOverNBAs();
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_aot_deopt_snapshot snapshot{};
  {
    NativeWriterScope writer(context, NativeWriter::Open);
    status = plan->fallback_snapshot(plan->mutable_state, context, &snapshot);
  }
  if (status != TALOS_RT_OK)
    return status;
  {
    ContextMutexLock lock(context);
    uint32_t liveActors = 0;
    for (talos_rt_process_instance_v1 *actor : context->nativeScheduleActors)
      liveActors += actor != nullptr;
    uint64_t pendingNBAs = context->scheduledNBAs.size();
    pendingNBAs += context->scheduledInertialPathNBAs.size();
    pendingNBAs += context->scheduledManagedNBAs.size();
    pendingNBAs += context->scheduledDesignNBAs.size();
    pendingNBAs += context->scheduledDesignEvents.size();
    if (const ReplaceableEventFeatureState *replaceable =
            talos_rt_replaceable_events(context))
      pendingNBAs += replaceable->calendar.size();
    pendingNBAs += context->scheduledPassSwitchEvents.size();
    pendingNBAs += context->staticNBAPendingAccumulatorCount;
    bool valid = snapshot.size == sizeof(talos_rt_aot_deopt_snapshot) &&
                 snapshot.current_time == context->schedulerTime &&
                 snapshot.actor_count == liveActors &&
                 (snapshot.actor_count == 0 || snapshot.actors) &&
                 pendingNBAs <= UINT32_MAX &&
                 snapshot.nba_count == pendingNBAs &&
                 (snapshot.nba_count == 0 || snapshot.nbas) &&
                 snapshot.ready_count <= snapshot.actor_count &&
                 snapshot.reserved == 0 &&
                 snapshot.next_sequence == context->nextSchedulerSequence;
    uint32_t readyCount = 0;
    uint32_t previousSlot = UINT32_MAX;
    for (uint32_t index = 0; valid && index != snapshot.actor_count; ++index) {
      const talos_rt_aot_deopt_actor &actor = snapshot.actors[index];
      if (actor.slot >= context->nativeScheduleActors.size() ||
          (index != 0 && actor.slot <= previousSlot)) {
        valid = false;
        break;
      }
      previousSlot = actor.slot;
      size_t processIndex = context->nativeScheduleActorIndices[actor.slot];
      talos_rt_process_instance_v1 *instance =
          context->nativeScheduleActors[actor.slot];
      if (!instance || processIndex >= context->scheduledProcesses.size()) {
        valid = false;
        break;
      }
      const ScheduledProcess &scheduled =
          context->scheduledProcesses[processIndex];
      bool ready = !scheduled.started ||
                   scheduled.suspendKind == TALOS_RT_SUSPEND_NONE ||
                   (scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY
                        ? scheduled.wakeTime <= context->schedulerTime
                        : scheduled.signalTriggered);
      readyCount += ready;
      valid =
          scheduled.instance == instance &&
          scheduled.aotActorSlot == actor.slot &&
          actor.flags == scheduled.phase &&
          actor.schedule_rank ==
              nativeAOTContinuationRank(scheduled, instance->continuation) &&
          actor.queued_region == scheduled.queuedRegion &&
          actor.insertion_sequence == scheduled.insertionSequence &&
          actor.wake_time == scheduled.wakeTime &&
          actor.wait_offset == scheduled.waitOffset &&
          actor.wait_size == scheduled.waitSize &&
          actor.started == (scheduled.started ? 1u : 0u) &&
          actor.ready == (ready ? 1u : 0u) &&
          actor.action.kind == (scheduled.suspendKind == TALOS_RT_SUSPEND_NONE
                                    ? TALOS_RT_FRAGMENT_CONTINUE
                                    : TALOS_RT_FRAGMENT_SUSPEND) &&
          actor.action.suspend_kind == scheduled.suspendKind &&
          actor.action.continuation == instance->continuation &&
          actor.action.payload == scheduled.waitOffset &&
          actor.action.auxiliary == scheduled.waitSize;
    }
    valid &= readyCount == snapshot.ready_count;
    uint32_t nbaIndex = 0;
    auto validateNBA = [&](uint32_t region, uint64_t sequence,
                           uint64_t dueTime) {
      if (!valid || nbaIndex >= snapshot.nba_count)
        return;
      const talos_rt_aot_deopt_nba &nba = snapshot.nbas[nbaIndex];
      valid = nba.slot == nbaIndex && nba.exec_region == region &&
              nba.sequence == sequence && nba.due_time == dueTime;
      ++nbaIndex;
    };
    for (const ScheduledNBA &nba : context->scheduledNBAs)
      validateNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const auto &entry : context->scheduledInertialPathNBAs) {
      const ScheduledNBA &nba = entry.second;
      validateNBA(nba.execRegion, nba.sequence, nba.dueTime);
    }
    for (const ScheduledManagedNBA &nba : context->scheduledManagedNBAs)
      validateNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const ScheduledDesignNBA &nba : context->scheduledDesignNBAs)
      validateNBA(nba.execRegion, nba.sequence, nba.dueTime);
    for (const ScheduledDesignEvent &event : context->scheduledDesignEvents)
      validateNBA(event.execRegion, event.sequence, event.dueTime);
    if (const ReplaceableEventFeatureState *replaceable =
            talos_rt_replaceable_events(context))
      for (const auto &entry : replaceable->calendar) {
        const ScheduledDesignEvent &event = entry.second;
        validateNBA(event.execRegion, event.sequence, event.dueTime);
      }
    for (const auto &entry : context->scheduledPassSwitchEvents)
      validateNBA(TALOS_RT_REGION_ACTIVE, entry.first.second,
                  entry.first.first);
    for (const StaticNBAAccumulator &accumulator :
         context->staticNBAAccumulators)
      if (accumulator.valid)
        validateNBA(accumulator.execRegion, accumulator.sequence,
                    context->schedulerTime);
    valid &= nbaIndex == snapshot.nba_count;
    if (!valid)
      return TALOS_RT_INVALID_ARGUMENT;
    // From here on static fanout owns no wait, and every assignment goes
    // through the runtime's queue.
    context->nativeScheduleDeoptimized = true;
    if (context->nativeRangeSync)
      context->nativeRangeSync->disable();
    beginOrderedNBAsUnlocked(context);
    if (talos_rt_status handOver = takeOverGeneratedNBAsUnlocked(context);
        handOver != TALOS_RT_OK)
      return handOver;
    for (uint32_t index = 0; index != snapshot.actor_count; ++index) {
      const talos_rt_aot_deopt_actor &actor = snapshot.actors[index];
      size_t processIndex = context->nativeScheduleActorIndices[actor.slot];
      ScheduledProcess &scheduled = context->scheduledProcesses[processIndex];
      scheduled.scheduleRank = actor.schedule_rank;
      // Direct AOT change/edge waits use static fanout instead of runtime
      // subscriptions. A different actor can force whole-plan fallback while
      // such a wait remains blocked; rehydrate it before pending NBAs are
      // committed by the generic scheduler so the publication cannot be
      // lost across the handoff.
      bool directSignalWait =
          actor.action.kind == TALOS_RT_FRAGMENT_SUSPEND &&
          (actor.action.suspend_kind == TALOS_RT_SUSPEND_CHANGE ||
           actor.action.suspend_kind == TALOS_RT_SUSPEND_EDGE);
      if (!actor.ready && directSignalWait &&
          scheduled.signalSubscriptions.empty()) {
        // The process keeps its wait, and so the place where it resumes, which
        // the action does not say: `@(edge) #0` in the Inactive region, or
        // after Observed, where it is already listed (IEEE 1800-2023 4.4.2).
        const uint32_t region = scheduled.queuedRegion;
        const ObservedResumption observed = scheduled.observedResumption;
        status =
            adoptScheduledSuspendUnlocked(context, scheduled, actor.action);
        if (status != TALOS_RT_OK)
          return status;
        scheduled.queuedRegion = region;
        scheduled.observedResumption = observed;
      }
    }
    context->nativeScheduleDeoptRequested.store(false,
                                                std::memory_order_relaxed);
    talos_rt_owner_revocation_refresh_unlocked(context, "deoptimize");
    refreshStateSlowRootsUnlocked(context);
    invalidateNativeStaticSpecializationFastUnlocked(context);
    rebuildNativeSchedulerIndexUnlocked(context);
    ++context->signalDiagnostics.aotFallbacks;
  }
  return runScheduler(context);
}

void talos_rt_release_native_schedule_plan(talos_rt_context *context) noexcept {
  if (context)
    talos_rt_release_eval_nba_queues(context);
  if (!context || !context->nativeSchedulePlan)
    return;
  talos_rt_owner_revocation_release_unlocked(context);
  releaseStateSlowRootsUnlocked(context);
  TALOS_RT_TRY {
    invalidateNativeStaticSpecializationFastUnlocked(context);
    if (context->nativeSchedulePlan->promotion_invalidate)
      context->nativeSchedulePlan->promotion_invalidate();
    for (uint32_t root = 0; root != context->nativeScheduleNBARootCount;
         ++root) {
      const auto &entry = context->nativeScheduleNBARoots[root];
      if (entry.generated_accumulator)
        GeneratedNBAStorage(entry.generated_accumulator, context->twoState())
            .clear();
      for (uint64_t slot = 0; slot != entry.generated_slot_count; ++slot)
        *entry.generated_slots[slot].valid = 0;
    }
    for (uint32_t slot = 0; slot != context->nativeScheduleActors.size();
         ++slot)
      if (context->nativeScheduleActors[slot])
        (void)context->nativeSchedulePlan->bind(
            context->nativeSchedulePlan->mutable_state, context, slot, nullptr);
    std::lock_guard<std::mutex> lock(nativeScheduleRegistryMutex);
    installedNativeScheduleStates.erase(
        context->nativeSchedulePlan->mutable_state);
  }
  TALOS_RT_CATCH_ALL {}
  if (context->nativeRangeSync)
    context->nativeRangeSync->disable();
  context->nativeSchedulePlan = nullptr;
  context->nativeScheduleActiveSets.clear();
  context->readyBits.clear();
  context->nativeScheduleExecutableFragments = false;
  context->nativeScheduleIngressMask = TALOS_RT_FANOUT_ROUTE_MASK;
  context->nativeScheduleNBARoots = nullptr;
  context->nativeScheduleNBARootCount = 0;
  context->nativeScheduleNBASites = nullptr;
  context->nativeScheduleNBASiteCount = 0;
  context->nativeScheduleFanoutEntries = nullptr;
  context->nativeScheduleFanoutEntryCount = 0;
  context->nativeScheduleActorRoots = nullptr;
  context->nativeScheduleActorRootCount = 0;
  context->nativeScheduleActorRootRanges.clear();
  context->nativeScopedWrite.reset();
  context->nativePeriodicGeneratedWrites.clear();
  context->nativeScheduleNBASiteIndex.clear();
  context->nativeScheduleNBARootIndex.clear();
  context->nativeScheduleActors.clear();
  context->nativeScheduleActorTokens.clear();
  context->nativeScheduleActorIndices.clear();
  context->nativeScheduleStartedPending.clear();
  clearNativeAOTMergedFragmentIndexUnlocked(context);
  context->nativeScheduleNodes.clear();
  context->nativeScheduleNodeSource = nullptr;
  context->nativeScheduleActorNodes.clear();
  context->nativeScheduleFanoutNodes.clear();
  context->nativeScheduleFanoutRanges.clear();
  context->nativeScheduleOwnedWaitStarts.clear();
  context->nativeScheduleOwnedWaits.clear();
  context->nativeFanoutWindows.clear();
  if (!context->scalarNBAFanoutMasks.empty())
    for (auto &update : context->scheduledNBAs)
      update.packedStaticState = 0;
  context->scalarNBAFanoutMasks.clear();
  context->packedNBAChanges.reset();
  context->nativeScheduleRuntimeFanoutIndices.clear();
  context->nativePeriodicOwnedFanoutIndices.clear();
  context->nativePeriodicFanoutByActor.clear();
  context->nativePeriodicRuntimeFanoutRanges.clear();
  context->nativeScheduleReadyNodes.resize(0);
  context->nativeScheduleDeadlines.clear();
  context->nativeScheduleDeadlineHeap.clear();
  context->nativeScheduleDeadlinePositions.clear();
  context->nativeScheduleStaticStateIndex.clear();
  context->nativeScheduleStaticStateFanoutEdges.clear();
  context->nativeScheduleSnapshotActors.clear();
  context->nativeScheduleSnapshotNBAs.clear();
  context->staticNBAAccumulators.clear();
  context->staticNBAStorage.assignZero(0);
  context->staticNBAAccumulatorsPending = false;
  context->staticNBAPendingAccumulatorCount = 0;
  context->staticNBASlowRoots.clear();
  context->staticNBASeparateRoots.clear();
  context->staticNBASlowRootsPresent = false;
  context->staticNBARootHasFanout.clear();
  context->nativeScheduleGeneratedNBAStageCounts.clear();
  context->nativeScheduleGeneratedNBAOffsets.clear();
  context->nativeScheduleGeneratedBatchEligible = false;
  context->nativeScheduleHasGeneratedNBAAccumulators = false;
  context->nativeScheduleTransientDirtyRoots.clear();
  context->nativeSchedulePersistentDirtyRoots.clear();
  context->nativeScheduleTransientDirtyMask.clear();
  context->nativeSchedulePersistentDirtyMask.clear();
  context->nativeScheduleTransientDirtySummary.clear();
  context->nativeSchedulePersistentDirtySummary.clear();
  context->nativeScheduleDirtyRootsPresent = false;
  context->nativeScheduleAVX2 = false;
  context->nativeScheduleGuardedFanoutActive = false;
  context->nativeStaticEvalIslandCertified = false;
  context->nativeScheduleForcedSlot = UINT32_MAX;
  context->nativeScheduleSingleStep = false;
  context->nativeScheduleForcedExecuted = false;
  context->nativeScheduleControlOnly = false;
  context->nativeScheduleProcessFilterActive = false;
  context->nativeScheduleForcedProcessToken = 0;
  context->nativeScheduleStopAtCleanBoundary = false;
  context->nativeScheduleCleanBoundaryReached = false;
  talos_rt_set_design_task_filter_unlocked(context, false, 0);
  context->nativePeriodicRuntimeDeadline = UINT64_MAX;
  context->nativePeriodicControl = nullptr;
  context->nativePeriodicClockActorSlots.clear();
  context->nativePeriodicAliasContinuations.clear();
  context->nativePeriodicAliasSlots.clear();
  if (context->wakeupCheck) [[unlikely]]
    context->wakeupCheck->aliasCount = 0;
  context->nativeScheduleClockIngressPending = false;
  context->nativeScheduleCoordinatorYielded = false;
  releaseNBAsHeldBehindGeneratedStagingUnlocked(context);
  context->nativeScheduleDirectActorSlot = UINT32_MAX;
  context->nativeScheduleCheckpointActorSlot = UINT32_MAX;
  context->nativeScheduleCheckpointContinuation = 0;
  context->nativeScheduleCheckpointCallback = nullptr;
}

static void disturbNativeScheduleUnlocked(talos_rt_context *context) {
  if (!context || !context->nativeSchedulePlan ||
      context->nativeScheduleDeoptimized)
    return;
  if (context->nativeSchedulePlan->specialization_fast)
    *context->nativeSchedulePlan->specialization_fast = 0;
  context->nativeScheduleExternalWritePending = true;
  talos_rt_owner_revocation_refresh_unlocked(context, "unscoped-write");
}

void talos_rt_request_native_deopt_unlocked(talos_rt_context *context) {
  if (!context->nativeSchedulePlan || context->nativeScheduleDeoptimized ||
      context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed))
    return;
  context->nativeScheduleDeoptRequested.store(true, std::memory_order_relaxed);
  // The plan returns at its next runtime boundary; run_aot then
  // deoptimizes instead of handing back.
  disturbNativeScheduleUnlocked(context);
}

talos_rt_status talos_rt_bind_observed_net_writer_unlocked(
    talos_rt_context *context, uint32_t slot, ScheduledProcess &scheduled,
    const talos_rt_process_instance_v1 &owner) {
  auto *observed = context->observedWriters.get();
  if (!observed)
    return TALOS_RT_OK;
  auto found = observed->netWriters.find(slot);
  if (found == observed->netWriters.end() ||
      found->second.token == scheduled.token)
    return TALOS_RT_OK;
  // Only a root initializer that never suspends has no bytecode body: it runs
  // once, natively, before any other process (IEEE 1800-2023 6.8). It drives a
  // net only to give a delayed driver its unknown start value, and publishes
  // the complete resolved value through the runtime.
  if (!(owner.descriptor->available_tiers & TALOS_RT_TIER_MASK_BYTECODE))
    return TALOS_RT_OK;
  // The bytecode resolver commits a drive's complete resolved value before
  // notifying any subscriber (IEEE 1800-2023 38.36.1, lines 74040–74048).
  // Set the existing continuation route before the actor can execute.
  const auto &layout = *owner.descriptor->frame_layout;
  std::vector<uint32_t> publishing(
      layout.continuations, layout.continuations + layout.continuation_count);
  auto &writer = found->second;
  writer.originalContinuations = std::move(scheduled.bytecodeContinuations);
  scheduled.bytecodeContinuations = std::move(publishing);
  writer.token = scheduled.token;
  return TALOS_RT_OK;
}

// A first watch can arrive after an NBA was staged. Its writer will
// publish future updates, but the pending accumulator already belongs to
// the barrier. Include this subscriber in the existing transition decision
// (staticNBARootNeedsTransitions) so it receives the change at commit
// (IEEE 1800-2023 4.4.2.4, lrm-2023.txt:3534-3538 and 38.36.1, 74042-74048).
static void setNBARootFanout(talos_rt_context *context, uint32_t root,
                             uint8_t reason) {
  context->staticNBARootHasFanout[root] |= reason;
  // A staged generated scalar can otherwise bypass the transition decision
  // via the static-only commit. The barrier releases this slow route.
  if (generatedNBAStagePending(context, root)) {
    context->staticNBASlowRoots[root] = 1;
    context->staticNBASlowRootsPresent = true;
  }
}

static void setObservedNBAFanout(talos_rt_context *context, uint32_t state,
                                 bool observed) {
  uint32_t root = StaticNBARootLookup{context, state}.find();
  if (root >= context->nativeScheduleNBARootCount)
    return;
  // Only the last observer releases the bit.
  if (observed)
    setNBARootFanout(context, root, kWatchedNBARoot);
  else
    context->staticNBARootHasFanout[root] &= ~kWatchedNBARoot;
}

void talos_rt_note_event_index_unlocked(talos_rt_context *context,
                                        uint32_t kind, uint32_t id,
                                        bool tracked) {
  const uint32_t count =
      std::min<uint64_t>(context->nativeScheduleNBARootCount,
                         context->staticNBARootHasFanout.size());
  uint32_t first = 0, last = 0;
  if (kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    first = StaticNBARootLookup{context, id}.find();
    last = first < count ? first + 1 : first;
  } else if (kind == TALOS_RT_STABLE_HANDLE_GLOBAL) {
    // The whole state image is one object: any variable can be meant.
    last = count;
  }
  for (uint32_t root = first; root != last; ++root) {
    if (!(context->staticNBARootHasFanout[root] & kEventIndexedNBARoot))
      setNBARootFanout(context, root, kEventIndexedNBARoot);
    context->clockingEventOnNBARoot |= tracked;
  }
}

void talos_rt_note_event_indexes_unlocked(talos_rt_context *context) {
  context->clockingEventOnNBARoot = false;
  if (context->clockOccurrences)
    for (const auto &[key, bucket] :
         context->clockOccurrences->subscriptionBuckets)
      talos_rt_note_event_index_unlocked(
          context, key.kind, key.id,
          std::any_of(bucket.begin(), bucket.end(), [](const auto &entry) {
            return entry.subscription->waiterToken == 0;
          }));
  if (context->exactEvents)
    for (const auto &[key, bucket] : context->exactEvents->subscriptionBuckets)
      talos_rt_note_event_index_unlocked(context, key.kind, key.id, false);
  if (context->proceduralSpecifyPaths)
    for (uint32_t staticID : context->proceduralSpecifyPaths->sourceStaticIDs)
      talos_rt_note_event_index_unlocked(context, TALOS_RT_STABLE_HANDLE_STATIC,
                                         staticID, false);
}

talos_rt_status
talos_rt_observe_writers_unlocked(talos_rt_context *context, uint64_t offset,
                                  uint64_t width, bool resolvedNet,
                                  std::vector<uint32_t> &roots,
                                  std::vector<uint32_t> &actors) {
  if (!context || !width || offset > UINT64_MAX - width)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *plan = context->nativeSchedulePlan;
  if (plan && plan->timeslot_coordinator &&
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
      !context->nativeScopedWrite)
    return TALOS_RT_TIER_UNAVAILABLE;
  // A watched declaration can overlap several static handles (port aliases
  // and packed views). Use the interval index already built by the scheduler.
  if (context->nativeStaticStateRangesValid) {
    const auto &ranges = context->nativeStaticStateRanges;
    auto end = std::lower_bound(ranges.begin(), ranges.end(), offset + width,
                                [](const NativeStaticStateRange &r,
                                   uint64_t bit) { return r.bitOffset < bit; });
    while (end != ranges.begin()) {
      const auto &range = *--end;
      if (range.prefixEnd <= offset)
        break;
      if (range.bitEnd > offset)
        roots.push_back(range.id);
    }
  } else {
    for (const auto &[id, storage] : context->nativeStaticStates)
      if (storage.bitOffset < offset + width &&
          offset < storage.bitOffset + storage.bitWidth)
        roots.push_back(id);
  }
  if (roots.empty())
    return TALOS_RT_TIER_UNAVAILABLE;
  std::sort(roots.begin(), roots.end());
  if (plan) {
    const auto *scope = context->nativeScopedWrite.get();
    if (scope) {
      // HDL driver effects name their resolved roots, expanded across port
      // aliases by the compiler. Runtime-owned net updates already publish.
      if (!resolvedNet)
        actors = scope->unscopedActors;
      for (uint32_t root : roots) {
        auto found = scope->rootDependentActors.find(root);
        if (found == scope->rootDependentActors.end())
          continue;
        for (uint32_t slot : found->second) {
          const auto [first, end] =
              context->nativeScheduleActorRootRanges[slot];
          const auto *rows = context->nativeScheduleActorRoots;
          auto row =
              std::lower_bound(rows + first, rows + end, root,
                               [](const talos_rt_static_actor_root &r,
                                  uint32_t id) { return r.static_state < id; });
          for (; row != rows + end && row->static_state == root; ++row)
            if (row->flags & TALOS_RT_STATIC_ROOT_WRITE) {
              actors.push_back(slot);
              break;
            }
        }
      }
      std::sort(actors.begin(), actors.end());
      actors.erase(std::unique(actors.begin(), actors.end()), actors.end());
    }
  }
  if (!context->observedWriters)
    context->observedWriters = std::make_unique<NativeObservedWriters>();
  context->nbaOrderUsed = true;
  auto &observed = *context->observedWriters;
  size_t acquired = 0, acquiredActors = 0;
  TALOS_RT_TRY {
    if (plan)
      observed.actorUsers.resize(plan->actor_capacity);
    for (uint32_t root : roots) {
      if (++observed.rootUsers[root] == 1)
        setObservedNBAFanout(context, root, true);
      ++acquired;
      if (!context->nativeScopedWrite)
        markNativeDirtyRootUnlocked(context, root, true);
      // A watched writer must publish each change (IEEE 1800-2023 38.36.1,
      // lrm-2023.txt:74046).
      talos_rt_owner_revocation_root_changed_unlocked(context, root, "watch");
      refreshStateSlowRootUnlocked(context, root);
    }
    talos_rt_owner_revocation_refresh_unlocked(context, "watch");
    invalidateNativeStaticSpecializationFastUnlocked(context);
    if (!context->nativeScopedWrite)
      disturbNativeScheduleUnlocked(context);
    else {
      bool clockHandoff = watchesPeriodicOutput(context);
      if (clockHandoff && !observed.clockHandoff) {
        context->postponedHooksDisarmed = true;
        if (context->nativeScheduleRunning && plan &&
            !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC))
          context->postponedSlotHooks |= kVPIWriterSlotHook;
      }
      observed.clockHandoff = clockHandoff;
      refreshHandoffHook(context);
    }
    for (uint32_t slot : actors) {
      if (resolvedNet)
        ++observed.netWriters[slot].users;
      if (!observed.actorUsers[slot]++) {
        ++observed.activeActorCount;
        observed.activeActorXor ^= slot;
      }
      ++acquiredActors;
      if (!resolvedNet)
        continue;
      auto *scheduled = findScheduledProcess(
          context, context->nativeScheduleActorTokens[slot]);
      if (!scheduled)
        continue; // Bind at actor creation if the source has yet to spawn.
      const auto *owner = context->nativeScheduleActors[slot];
      if (!owner && scheduled->suspendedAOTActorSlot == slot &&
          !scheduled->callers.empty())
        owner = scheduled->callers.front();
      if (owner) {
        auto status = talos_rt_bind_observed_net_writer_unlocked(
            context, slot, *scheduled, *owner);
        if (status != TALOS_RT_OK) {
          roots.resize(acquired);
          actors.resize(acquiredActors);
          talos_rt_unobserve_writers_unlocked(context, resolvedNet, roots,
                                              actors);
          return status;
        }
      }
    }
  }
  TALOS_RT_CATCH_ALL {
    roots.resize(acquired);
    actors.resize(acquiredActors);
    talos_rt_unobserve_writers_unlocked(context, resolvedNet, roots, actors);
    TALOS_RT_RETHROW;
  }
  return TALOS_RT_OK;
}

void talos_rt_unobserve_writers_unlocked(talos_rt_context *context,
                                         bool resolvedNet,
                                         std::vector<uint32_t> &roots,
                                         std::vector<uint32_t> &actors) {
  auto &observed = *context->observedWriters;
  observed.revokeOwnerGuard();
  for (uint32_t actor : actors) {
    if (!--observed.actorUsers[actor]) {
      --observed.activeActorCount;
      observed.activeActorXor ^= actor;
    }
    if (resolvedNet) {
      auto found = observed.netWriters.find(actor);
      auto &route = found->second;
      if (!--route.users) {
        if (auto *scheduled = findScheduledProcess(context, route.token))
          scheduled->bytecodeContinuations =
              std::move(route.originalContinuations);
        observed.netWriters.erase(found);
      }
    }
  }
  for (uint32_t root : roots) {
    auto it = observed.rootUsers.find(root);
    if (--it->second != 0)
      continue;
    observed.rootUsers.erase(it);
    setObservedNBAFanout(context, root, false);
    talos_rt_owner_revocation_root_changed_unlocked(context, root, "unwatch");
    refreshStateSlowRootUnlocked(context, root);
    if (context->nativeScopedWrite)
      continue;
    // An override keeps the root dirty: a force, a procedural assign, or a
    // held VPI put on a net (IEEE 1800-2023 38.34).
    const auto *state = findNativeStaticState(context, root);
    if (!state ||
        nativeMaskIntersectsRange(context->forceMask, state->bitOffset,
                                  state->bitWidth) ||
        nativeMaskIntersectsRange(context->assignMask, state->bitOffset,
                                  state->bitWidth) ||
        nativeMaskIntersectsRange(context->netDepositWatchMask,
                                  state->bitOffset, state->bitWidth))
      continue;
    if (context->nativeSchedulePlan && !context->nativeScheduleDeoptimized &&
        !context->stateValue.shared() &&
        !reconcileNativeRootToPlanesUnlocked(
            context, context->nativeSchedulePlan, root)) {
      context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
      continue;
    }
    clearNativeDirtyRootUnlocked(context, root, true);
  }
  roots.clear();
  actors.clear();
  if (observed.rootUsers.empty()) {
    if (auto *scope = context->nativeScopedWrite.get())
      if (scope->readAliasLease && scope->sourceClockPublishing)
        scope->aliasReprepare = true;
    context->observedWriters.reset();
  } else if (context->nativeScopedWrite)
    observed.clockHandoff = watchesPeriodicOutput(context);
  refreshHandoffHook(context);
  context->nativeScheduleDirtyRootsPresent =
      !context->nativeScheduleTransientDirtyRoots.empty() ||
      !context->nativeSchedulePersistentDirtyRoots.empty();
  talos_rt_owner_revocation_refresh_unlocked(context, "unwatch");
  refreshNativeStaticSpecializationFastUnlocked(context);
}

void talos_rt_aot_external_write_unlocked(talos_rt_context *context) {
  // The write's footprint is unknown: any root may now hold X/Z.
  markNativeUnknownAllUnlocked(context);
  invalidateNativeStaticSpecializationFastUnlocked(context);
  if (!context || !context->nativeSchedulePlan ||
      context->nativeScheduleDeoptimized)
    return;
  invalidateNativeTwoStatePromotionUnlocked(context);
  if (context->nativeScopedWrite)
    context->nativeScopedWrite->unscopedWritePending = true;
  disturbNativeScheduleUnlocked(context);
}

void talos_rt_aot_external_write_range_unlocked(talos_rt_context *context,
                                                uint64_t bitOffset,
                                                uint64_t bitWidth,
                                                bool persistent) {
  if (!context || bitWidth == 0)
    return;
  markNativeUnknownRangeUnlocked(context, bitOffset, bitWidth);
  invalidateNativeStaticSpecializationFastUnlocked(context);
  __int128 dirtyEnd = static_cast<__int128>(bitOffset) + bitWidth;
  for (const auto &[id, state] : context->nativeStaticStates)
    if (static_cast<__int128>(state.bitOffset) < dirtyEnd &&
        static_cast<__int128>(bitOffset) <
            static_cast<__int128>(state.bitOffset) + state.bitWidth) {
      markNativeDirtyRootUnlocked(context, id, persistent);
    }
  invalidateNativeTwoStatePromotionRangeUnlocked(context, bitOffset, bitWidth);
  disturbNativeScheduleUnlocked(context);
}

void talos_rt_aot_external_write_handle_unlocked(talos_rt_context *context,
                                                 uint64_t stableID,
                                                 uint64_t bitOffset,
                                                 uint64_t bitWidth,
                                                 bool persistent) {
  if (!context || bitWidth == 0)
    return;
  markNativeUnknownRangeUnlocked(context, bitOffset, bitWidth);
  invalidateNativeStaticSpecializationFastUnlocked(context);
  if (!context->nativeStaticStateRangesValid) {
    talos_rt_aot_external_write_range_unlocked(context, bitOffset, bitWidth,
                                               persistent);
    return;
  }
  auto mark = [&](uint32_t id) {
    markNativeDirtyRootUnlocked(context, id, persistent);
  };

  uint32_t selectedID = 0;
  int64_t selectedOffset = 0;
  if (decodeNativeStatic(stableID, selectedID, selectedOffset))
    mark(selectedID);

  uint64_t bitEnd =
      bitWidth <= UINT64_MAX - bitOffset ? bitOffset + bitWidth : UINT64_MAX;
  const auto &ranges = context->nativeStaticStateRanges;
  auto upper =
      std::lower_bound(ranges.begin(), ranges.end(), bitEnd,
                       [](const NativeStaticStateRange &range, uint64_t end) {
                         return range.bitOffset < end;
                       });
  size_t index = static_cast<size_t>(upper - ranges.begin());
  while (index != 0) {
    const NativeStaticStateRange &range = ranges[--index];
    if (range.bitEnd > bitOffset && range.id != selectedID)
      mark(range.id);
    if (index == 0 || ranges[index - 1].prefixEnd <= bitOffset)
      break;
  }
  invalidateNativeTwoStatePromotionRangeUnlocked(context, bitOffset, bitWidth);
  disturbNativeScheduleUnlocked(context);
}

bool talos_rt_aot_external_deposit_unlocked(talos_rt_context *context,
                                            uint64_t stableID,
                                            uint64_t bitOffset,
                                            uint64_t bitWidth) {
  if (!context || bitWidth == 0 || bitOffset > UINT64_MAX - bitWidth)
    return false;
  // Even a synchronized deposit can invalidate a shared loop's known
  // source. Request a fresh clock plan before the next generated toggle.
  if (auto *scope = context->nativeScopedWrite.get())
    for (uint32_t i = 0; i < scope->clockCount; ++i) {
      uint64_t bit = scope->clocks[i].bit_offset;
      if (bit >= bitOffset && bit - bitOffset < bitWidth &&
          (context->stateUnknown[bit / 64] & (uint64_t{1} << (bit % 64))))
        scope->aliasReprepare = true;
    }
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan || !context->execution || context->nativeScheduleDeoptimized ||
      context->nativeScheduleExternalWritePending ||
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) == 0 ||
      plan->state_bit_count != context->execution->state_bit_count ||
      !context->nativeStaticStateRangesValid)
    return false;

  uint32_t selectedID = 0;
  int64_t selectedOffset = 0;
  bool hasSelected = decodeNativeStatic(stableID, selectedID, selectedOffset);
  if (!hasSelected)
    return false;
  uint64_t bitEnd = bitOffset + bitWidth;
  const auto &ranges = context->nativeStaticStateRanges;
  auto upper =
      std::lower_bound(ranges.begin(), ranges.end(), bitEnd,
                       [](const NativeStaticStateRange &range, uint64_t end) {
                         return range.bitOffset < end;
                       });
  auto visitRoots = [&](auto &&visitor) {
    if (hasSelected && !visitor(selectedID))
      return false;
    size_t index = static_cast<size_t>(upper - ranges.begin());
    while (index != 0) {
      const NativeStaticStateRange &range = ranges[--index];
      if (range.bitEnd > bitOffset &&
          (!hasSelected || range.id != selectedID) && !visitor(range.id))
        return false;
      if (index == 0 || ranges[index - 1].prefixEnd <= bitOffset)
        break;
    }
    return true;
  };
  // A watched root's current value is the runtime's copy, which its writers
  // keep current: each publishes every change (IEEE 1800-2023 38.36.1,
  // lrm-2023.txt:74046; talos_rt_observe_writers_unlocked). On a scoped plan a
  // watch leaves the root unmarked, so the deposit hands that copy to the
  // planes as it does a clean root's, and the caller publishes the change as
  // for any deposit. Without a scoped plan a watch marks the root dirty.
  bool scoped = context->nativeScopedWrite != nullptr;
  bool synchronized =
      visitRoots([&](uint32_t id) {
        return scoped ? !nativeStaticRootMarkedDirty(context, id)
                      : !nativeStaticRootDirty(context, id);
      }) &&
      visitRoots([&](uint32_t id) {
        return reconcileNativeRootToPlanesUnlocked(context, plan, id);
      });
  if (!synchronized)
    return false;
  return true;
}

void talos_rt_aot_release_range_unlocked(talos_rt_context *context,
                                         uint64_t bitOffset,
                                         uint64_t bitWidth) {
  if (!context || bitWidth == 0)
    return;
  __int128 releasedEnd = static_cast<__int128>(bitOffset) + bitWidth;
  for (const auto &[id, state] : context->nativeStaticStates)
    if (static_cast<__int128>(state.bitOffset) < releasedEnd &&
        static_cast<__int128>(bitOffset) <
            static_cast<__int128>(state.bitOffset) + state.bitWidth) {
      if ((!context->nativeScopedWrite && context->observedWriters &&
           context->observedWriters->rootUsers.count(id)) ||
          nativeMaskIntersectsRange(context->forceMask, state.bitOffset,
                                    state.bitWidth) ||
          nativeMaskIntersectsRange(context->assignMask, state.bitOffset,
                                    state.bitWidth) ||
          nativeMaskIntersectsRange(context->netDepositWatchMask,
                                    state.bitOffset, state.bitWidth))
        continue;
      if (context->nativeSchedulePlan && !context->nativeScheduleDeoptimized &&
          !reconcileNativeRootToPlanesUnlocked(
              context, context->nativeSchedulePlan, id)) {
        if (context->schedulerStatus == TALOS_RT_OK)
          context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
        continue;
      }
      clearNativeDirtyRootUnlocked(context, id, true);
    }
  context->nativeScheduleDirtyRootsPresent =
      !context->nativeScheduleTransientDirtyRoots.empty() ||
      !context->nativeSchedulePersistentDirtyRoots.empty();
  talos_rt_owner_revocation_refresh_unlocked(context, "release");
  refreshNativeStaticSpecializationFastUnlocked(context);
}

extern "C" uint32_t
talos_rt_v1_static_specialization_guard(talos_rt_context *context,
                                        uint32_t actorSlot,
                                        uint32_t staticState, uint32_t flags) {
  return staticSpecializationRootGuard(context, actorSlot, staticState, flags);
}

extern "C" uint32_t
talos_rt_v1_static_nba_specialization_guard(talos_rt_context *context,
                                            uint32_t rootIndex) {
  if (!context || activeNativeAOTContext != context ||
      !context->nativeSchedulePlan || context->nativeScheduleDeoptimized ||
      rootIndex >= context->nativeScheduleNBARootCount ||
      rootIndex >= context->staticNBASlowRoots.size())
    return 0;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  return context->staticNBASlowRoots[rootIndex] == 0 &&
                 !nativeStaticRootDirty(context, root.static_state)
             ? 1
             : 0;
}

extern "C" uint32_t
talos_rt_v1_static_nba_specialization_guard_write(talos_rt_context *context,
                                                  uint32_t rootIndex) {
  // LRM 38.36.1/4.6(b): a live callback observes update order. A dormant
  // capability does not. Only the full executor requests this separate check.
  if (!context || context->vpiObservationDemand)
    return 0;
  return talos_rt_v1_static_nba_specialization_guard(context, rootIndex);
}
