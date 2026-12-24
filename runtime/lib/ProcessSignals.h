//===- ProcessSignals.h - Signal subscription indexing ---------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_PROCESSSIGNALS_H
#define TALOS_RUNTIME_LIB_PROCESSSIGNALS_H

#include "RuntimeInternal.h"

#include <cstdint>

constexpr int64_t kSignalSubscriptionPageBits = 256;
constexpr int64_t kWideSignalSubscriptionPage = INT64_MIN;
constexpr __int128 kMaximumIndexedSignalPages = 64;

bool signalSubscriptionBucketRange(uint64_t stableID, uint64_t bitWidth,
                                   uint32_t &kind, uint32_t &id,
                                   int64_t &firstPage, int64_t &lastPage);

// Whether a wait or callback of the runtime can be woken by this static state.
bool staticSignalObjectWatched(const talos_rt_context *context, uint32_t state);

// Independent consumers outside the ordinary per-object signal buckets.
// Both static-only publication and shared deposits must exclude them.
static inline __attribute__((always_inline)) bool
staticOnlyPublicationEnvironment(const talos_rt_context *context) {
  return !context->coverage && !context->saif && !context->clockOccurrences &&
         !context->exactEvents && !context->vpiObservationDemand &&
         !context->observerDepth && !context->observerForcesCanonicalPlane &&
         context->signalValueSnapshots.empty() &&
         context->pendingNativeComputedWaiters.empty() &&
         context->pendingDesignComputedWaiters.empty() &&
         !talos_rt_has_conditional_signal_waiters(context);
}

bool talos_rt_notify_managed_waiters_unlocked(talos_rt_context *context,
                                              uint64_t token);
bool talos_rt_same_clock_occurrence_wait_unlocked(
    const talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    uint64_t waiterToken, bool designWaiter);
void talos_rt_unregister_exact_events_unlocked(talos_rt_context *context,
                                               uint64_t logicalToken);
talos_rt_status
talos_rt_drain_covergroup_strobes_unlocked(talos_rt_context *context);

#endif // TALOS_RUNTIME_LIB_PROCESSSIGNALS_H
