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

static inline __attribute__((always_inline)) bool
staticSignalHasProceduralPathSource(const talos_rt_context *context,
                                    uint32_t state) {
  return context->proceduralSpecifyPaths &&
         context->proceduralSpecifyPaths->isSource(state);
}

static inline __attribute__((always_inline)) bool
staticHandleHasProceduralPathSource(const talos_rt_context *context,
                                    uint64_t stableID) {
  if (!context->proceduralSpecifyPaths)
    return false;
  talos_rt_stable_handle_v1 decoded{};
  return talos_rt_stable_handle_decode(stableID, &decoded) &&
         decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
         context->proceduralSpecifyPaths->isSource(decoded.id);
}

// An event is now in an index of its own under this object: a clocking event
// that the runtime tracks (`tracked`), a wait that counts clock occurrences or
// an exact event (IEEE 1800-2023 9.4.2.3, 14.13, 19.3). These indexes are apart
// from the subscriptions of ordinary waits, and the plan has no row for them.
// From now on, until the plan is replaced, the commits of the object's NBAs
// have to publish its changes.
void talos_rt_note_event_index_unlocked(talos_rt_context *context,
                                        uint32_t kind, uint32_t id,
                                        bool tracked);
// The same for all that is indexed when a plan is installed.
void talos_rt_note_event_indexes_unlocked(talos_rt_context *context);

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

// A continuous reader needs the next slot only while a watched event
// is high (15.5.3). The ordinary slot entry already checks this mask.
inline constexpr uint8_t kTriggeredSlotHook = 32;

// While a clocked sample is due in Postponed (19.3), the generated
// loop must hand this slot to the runtime. kCoverageSlotHook covers
// the following slot, when waits may observe the sample (4.4.2.9).
inline constexpr uint8_t kPendingStrobeHook = 128;

inline void finishPendingStrobe(talos_rt_context *context) {
  if (--context->exactEvents->pendingStrobeCount == 0)
    context->preponedSlotHooks &= ~kPendingStrobeHook;
}

inline void expireNextSlot(talos_rt_context *context, uint64_t id,
                           EventState &event) {
  if (event.expirationPending)
    return;
  context->activeTriggeredEvents.push_back(id);
  context->preponedSlotHooks |= kTriggeredSlotHook;
  event.expirationPending = true;
}

bool talos_rt_notify_managed_waiters_unlocked(talos_rt_context *context,
                                              uint64_t token, bool urgent,
                                              bool realSignOnly);
bool talos_rt_same_clock_occurrence_wait_unlocked(
    const talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    uint64_t waiterToken, bool designWaiter);
void talos_rt_unregister_exact_events_unlocked(talos_rt_context *context,
                                               uint64_t logicalToken);
talos_rt_status
talos_rt_drain_covergroup_strobes_unlocked(talos_rt_context *context);

#endif // TALOS_RUNTIME_LIB_PROCESSSIGNALS_H
