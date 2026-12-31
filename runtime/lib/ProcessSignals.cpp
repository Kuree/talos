//===- ProcessSignals.cpp - Signal subscription indexing ----------------===//

#include "ProcessSignals.h"
#include "ComputedWaits.h"
#include "MonitorWaits.h"
#include "OverrideWords.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessShared.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "VPIValueChange.h"
#include "talos/Runtime/StableHandle.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

using namespace talos::process;
using namespace talos::runtime;

#if defined(__clang__) || defined(__GNUC__)
__attribute__((weak))
#endif
bool talos_rt_expand_recursive_watch_group(talos_rt_context *context,
                                           uint64_t token,
                                           RecursiveWatchGroupVisit visit,
                                           void *environment);
#if defined(__clang__) || defined(__GNUC__)
__attribute__((weak))
#endif
bool talos_rt_expand_class_watch_group(talos_rt_context *context,
                                       uint64_t token,
                                       RecursiveWatchGroupVisit visit,
                                       void *environment);

#if defined(__APPLE__)
// Mach-O extracts archive members even for weak references. Define the
// absent-feature result here; the bit-stream feature objects' strong
// definitions replace it when a design links them.
bool talos_rt_expand_recursive_watch_group(talos_rt_context *context, uint64_t,
                                           RecursiveWatchGroupVisit, void *) {
  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
  return false;
}
bool talos_rt_expand_class_watch_group(talos_rt_context *context, uint64_t,
                                       RecursiveWatchGroupVisit, void *) {
  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
  return false;
}
#endif

namespace {

/// Limit the spare subscriptions and empty bucket nodes, except for a
/// monitor that rearms its full list after each display (21.2.3).
constexpr size_t kPooledSignalSubscriptions = 256;

bool appendSignalSubscriptionUnlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    uint32_t edge, SignalSubscription::Target target, uint64_t waiterToken,
    bool suppressActiveSelf, SignalWaitLatch *latch,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  uint32_t kind = 0;
  uint32_t objectID = 0;
  int64_t firstPage = 0;
  int64_t lastPage = 0;
  if (!signalSubscriptionBucketRange(stableID, bitWidth, kind, objectID,
                                     firstPage, lastPage)) {
    context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    return false;
  }
  __int128 pageCount = static_cast<__int128>(lastPage) - firstPage + 1;
  if (pageCount <= 0) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  bool wide = pageCount > kMaximumIndexedSignalPages;

  std::unique_ptr<SignalSubscription> subscription;
  if (!context->signalSubscriptionPool.empty()) {
    subscription = std::move(context->signalSubscriptionPool.back());
    context->signalSubscriptionPool.pop_back();
    std::vector<SignalSubscriptionBucketSlot> slots =
        std::move(subscription->bucketSlots);
    slots.clear();
    *subscription = SignalSubscription();
    subscription->bucketSlots = std::move(slots);
  } else {
    subscription = std::make_unique<SignalSubscription>();
  }
  subscription->stableID = stableID;
  subscription->bitWidth = bitWidth;
  subscription->edge = edge;
  subscription->target = target;
  subscription->waiterToken = waiterToken;
  subscription->suppressActiveSelf = suppressActiveSelf;
  subscription->latch = latch;
  subscription->bucketSlots.reserve(wide ? 1 : static_cast<size_t>(pageCount));
  subscriptions.push_back(std::move(subscription));
  SignalSubscription &stored = *subscriptions.back();
  ++context->liveSignalSubscriptions;
  if (target == SignalSubscription::NativeDirectWait &&
      context->nativeSchedulePlan) {
    ScheduledProcess *process = findScheduledProcess(context, waiterToken);
    stored.outsideStaticFanout =
        process && process->suspendedAOTActorSlot != UINT32_MAX;
  }
  if (target == SignalSubscription::NativeComputedWait ||
      stored.outsideStaticFanout)
    ++context->nativeDynamicSignalSubscriptions;
  if (target == SignalSubscription::NativeComputedWait)
    ++context->nativeComputedSignalSubscriptions;
  if (stored.outsideStaticFanout && context->nativeSchedulePlan &&
      context->nativeSchedulePlan->specialization_fast)
    *context->nativeSchedulePlan->specialization_fast = 0;
  if (context->signalDiagnosticsEnabled) {
    ++context->signalDiagnostics.subscriptionsCurrent;
    context->signalDiagnostics.subscriptionsHighWater =
        std::max(context->signalDiagnostics.subscriptionsHighWater,
                 context->signalDiagnostics.subscriptionsCurrent);
  }
  int64_t indexedFirst = wide ? kWideSignalSubscriptionPage : firstPage;
  int64_t indexedLast = wide ? kWideSignalSubscriptionPage : lastPage;
  for (int64_t page = indexedFirst;; ++page) {
    SignalSubscriptionBucketKey key{kind, objectID, page};
    bool bucketEntryAppended = false;
    size_t slotIndex = stored.bucketSlots.size();
    TALOS_RT_TRY {
      auto found = context->signalSubscriptionBuckets.find(key);
      bool created = found == context->signalSubscriptionBuckets.end();
      if (created && !context->signalSubscriptionNodes.empty()) {
        auto node = std::move(context->signalSubscriptionNodes.back());
        context->signalSubscriptionNodes.pop_back();
        node.key() = key;
        found =
            context->signalSubscriptionBuckets.insert(std::move(node)).position;
      }
      auto &bucket = found != context->signalSubscriptionBuckets.end()
                         ? found->second
                         : context->signalSubscriptionBuckets[key];
      // A bucket left holding only parked entries is out of the static index;
      // this entry lists it again. Indexing an indexed bucket keeps it once.
      talos_rt_index_static_signal_bucket(context, key, &bucket);
      bucket.push_back({&stored, slotIndex});
      bucketEntryAppended = true;
      ++context->signalSubscriptionObjectFilter
            [signalSubscriptionObjectFilterIndex(kind, objectID)];
      stored.bucketSlots.push_back({key, bucket.size() - 1});
    }
    TALOS_RT_CATCH_ALL {
      auto found = context->signalSubscriptionBuckets.find(key);
      if (found != context->signalSubscriptionBuckets.end()) {
        if (bucketEntryAppended && !found->second.empty() &&
            found->second.back().subscription == &stored &&
            found->second.back().slotIndex == slotIndex) {
          found->second.pop_back();
          --context->signalSubscriptionObjectFilter
                [signalSubscriptionObjectFilterIndex(kind, objectID)];
        }
        if (found->second.empty()) {
          talos_rt_unindex_static_signal_bucket(context, key);
          context->signalSubscriptionBuckets.erase(found);
        }
      }
      TALOS_RT_RETHROW;
    }
    if (page == indexedLast)
      break;
  }
  return true;
}

bool appendClockOccurrenceSubscriptionUnlocked(
    talos_rt_context *context, uint64_t logicalToken, uint64_t stableID,
    uint64_t bitWidth, uint32_t edge, uint64_t waiterToken, bool native,
    uint8_t occurrenceBit) {
  ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
  uint32_t kind = 0;
  uint32_t objectID = 0;
  int64_t firstPage = 0;
  int64_t lastPage = 0;
  if (!signalSubscriptionBucketRange(stableID, bitWidth, kind, objectID,
                                     firstPage, lastPage)) {
    context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    return false;
  }
  __int128 pageCount = static_cast<__int128>(lastPage) - firstPage + 1;
  if (pageCount <= 0) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  bool wide = pageCount > kMaximumIndexedSignalPages;

  auto subscription = std::make_unique<ClockOccurrenceSubscription>();
  subscription->stableID = stableID;
  subscription->bitWidth = bitWidth;
  subscription->edge = edge;
  subscription->waiterToken = waiterToken;
  subscription->occurrenceBit = occurrenceBit;
  subscription->native = native;
  bool customEdge = (edge & ~TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) ==
                        TALOS_RT_WAIT_EDGE_TRANSITION_MASK &&
                    (edge & TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) != 0;
  if (customEdge) {
    if (bitWidth > UINT64_MAX - 7 ||
        (bitWidth + 7) / 8 > std::numeric_limits<size_t>::max()) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return false;
    }
    size_t bytes = static_cast<size_t>((bitWidth + 7) / 8);
    subscription->previousValue.assign(bytes, 0);
    subscription->previousUnknown.assign(bytes, 0);
    subscription->previousInitialized.assign(bytes, 0);
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      bool value = false;
      bool unknown = false;
      if (!talos_rt_read_signal_bit_unlocked(context, stableID, bit, value,
                                             unknown))
        // Native timing coordinators can register before the root initializer
        // has imported its generated plane. Defer only that feature-local
        // snapshot to the first real publication, before its state commit.
        continue;
      setByteBit(subscription->previousValue.data(), bit, value);
      setByteBit(subscription->previousUnknown.data(), bit, unknown);
      setByteBit(subscription->previousInitialized.data(), bit, true);
    }
  }
  subscription->bucketSlots.reserve(wide ? 1 : static_cast<size_t>(pageCount));
  auto [ownedEntry, freshOwner] =
      feature.subscriptions.try_emplace(logicalToken);
  TALOS_RT_TRY { ownedEntry->second.push_back(std::move(subscription)); }
  TALOS_RT_CATCH_ALL {
    if (freshOwner && ownedEntry->second.empty())
      feature.subscriptions.erase(ownedEntry);
    TALOS_RT_RETHROW;
  }
  auto &owned = ownedEntry->second;
  ClockOccurrenceSubscription &stored = *owned.back();
  // A custom native descriptor is not present in the frozen AOT fanout.
  // Reuse its existing dynamic-subscription guard so ordinary publications
  // gain no feature lookup or branch; unregister and failed registration
  // roll this pay-for-play marker back with the subscription.
  if (customEdge && native)
    ++context->nativeDynamicSignalSubscriptions;
  if (context->signalDiagnosticsEnabled) {
    ++context->signalDiagnostics.subscriptionsCurrent;
    context->signalDiagnostics.subscriptionsHighWater =
        std::max(context->signalDiagnostics.subscriptionsHighWater,
                 context->signalDiagnostics.subscriptionsCurrent);
  }
  auto rollback = [&] {
    for (const SignalSubscriptionBucketSlot &slot : stored.bucketSlots) {
      auto bucket = feature.subscriptionBuckets.find(slot.key);
      if (bucket == feature.subscriptionBuckets.end() ||
          slot.bucketIndex >= bucket->second.size())
        continue;
      ClockOccurrenceBucketEntry &entry = bucket->second[slot.bucketIndex];
      if (entry.subscription != &stored)
        continue;
      ClockOccurrenceBucketEntry moved = bucket->second.back();
      entry = moved;
      bucket->second.pop_back();
      if (moved.subscription && moved.subscription != &stored &&
          moved.slotIndex < moved.subscription->bucketSlots.size())
        moved.subscription->bucketSlots[moved.slotIndex].bucketIndex =
            slot.bucketIndex;
      if (bucket->second.empty())
        feature.subscriptionBuckets.erase(bucket);
    }
    if (context->signalDiagnosticsEnabled &&
        context->signalDiagnostics.subscriptionsCurrent != 0)
      --context->signalDiagnostics.subscriptionsCurrent;
    if (customEdge && native && context->nativeDynamicSignalSubscriptions != 0)
      --context->nativeDynamicSignalSubscriptions;
    owned.pop_back();
    if (owned.empty())
      feature.subscriptions.erase(logicalToken);
  };
  int64_t indexedFirst = wide ? kWideSignalSubscriptionPage : firstPage;
  int64_t indexedLast = wide ? kWideSignalSubscriptionPage : lastPage;
  for (int64_t page = indexedFirst;; ++page) {
    SignalSubscriptionBucketKey key{kind, objectID, page};
    bool bucketEntryAppended = false;
    size_t slotIndex = stored.bucketSlots.size();
    TALOS_RT_TRY {
      auto &bucket = feature.subscriptionBuckets[key];
      bucket.push_back({&stored, slotIndex});
      bucketEntryAppended = true;
      stored.bucketSlots.push_back({key, bucket.size() - 1});
    }
    TALOS_RT_CATCH_ALL {
      auto found = feature.subscriptionBuckets.find(key);
      if (found != feature.subscriptionBuckets.end()) {
        if (bucketEntryAppended && !found->second.empty() &&
            found->second.back().subscription == &stored &&
            found->second.back().slotIndex == slotIndex)
          found->second.pop_back();
        if (found->second.empty())
          feature.subscriptionBuckets.erase(found);
      }
      rollback();
      TALOS_RT_RETHROW;
    }
    if (page == indexedLast)
      break;
  }
  talos_rt_note_event_index_unlocked(context, kind, objectID,
                                     /*tracked=*/waiterToken == 0);
  return true;
}

// A clocking event may be any edge of its clock, also `edge` (both), IEEE
// 1800-2023 9.4.2, 14.10.
bool validClockingOutputEdge(uint32_t edge) {
  return edge == TALOS_RT_WAIT_EDGE_CHANGE ||
         edge == TALOS_RT_WAIT_EDGE_POSEDGE ||
         edge == TALOS_RT_WAIT_EDGE_NEGEDGE || edge == TALOS_RT_WAIT_EDGE_BOTH;
}

void eraseClockOccurrenceSubscriptionsUnlocked(talos_rt_context *context,
                                               uint64_t logicalToken) {
  if (!context->clockOccurrences)
    return;
  ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
  auto owned = feature.subscriptions.find(logicalToken);
  if (owned == feature.subscriptions.end())
    return;
  for (const auto &pointer : owned->second) {
    if (!pointer)
      continue;
    ClockOccurrenceSubscription &subscription = *pointer;
    bool customEdge =
        (subscription.edge & ~TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) ==
            TALOS_RT_WAIT_EDGE_TRANSITION_MASK &&
        (subscription.edge & TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) != 0;
    for (const SignalSubscriptionBucketSlot &slot : subscription.bucketSlots) {
      auto bucket = feature.subscriptionBuckets.find(slot.key);
      if (bucket == feature.subscriptionBuckets.end())
        continue;
      if (slot.bucketIndex < bucket->second.size()) {
        ClockOccurrenceBucketEntry &entry = bucket->second[slot.bucketIndex];
        if (entry.subscription == &subscription) {
          ClockOccurrenceBucketEntry moved = bucket->second.back();
          entry = moved;
          bucket->second.pop_back();
          if (moved.subscription && moved.subscription != &subscription &&
              moved.slotIndex < moved.subscription->bucketSlots.size())
            moved.subscription->bucketSlots[moved.slotIndex].bucketIndex =
                slot.bucketIndex;
        }
      }
      if (bucket->second.empty())
        feature.subscriptionBuckets.erase(bucket);
    }
    if (context->signalDiagnosticsEnabled &&
        context->signalDiagnostics.subscriptionsCurrent != 0)
      --context->signalDiagnostics.subscriptionsCurrent;
    if (customEdge && subscription.native &&
        context->nativeDynamicSignalSubscriptions != 0)
      --context->nativeDynamicSignalSubscriptions;
  }
  feature.subscriptions.erase(owned);
}

void eraseReplaceableEventsForOwnerUnlocked(talos_rt_context *context,
                                            uint64_t logicalToken) {
  if (!context || !context->clockOccurrences ||
      !context->clockOccurrences->replaceableEvents)
    return;
  ClockOccurrenceFeatureState &clock = *context->clockOccurrences;
  ReplaceableEventFeatureState &feature = *clock.replaceableEvents;
  auto owned = feature.ownedTimers.find(logicalToken);
  if (owned == feature.ownedTimers.end())
    return;
  for (uint64_t stableID : owned->second) {
    auto pending = feature.pending.find(stableID);
    if (pending == feature.pending.end() ||
        pending->second.ownerToken != logicalToken) {
      context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
      continue;
    }
    if (pending->second.scheduled)
      feature.calendar.erase(pending->second.event);
    feature.pending.erase(pending);
  }
  feature.ownedTimers.erase(owned);
  if (feature.pending.empty() && feature.calendar.empty() &&
      feature.ownedTimers.empty())
    clock.replaceableEvents.reset();
}

bool appendManagedSubscriptionUnlocked(
    talos_rt_context *context, uint64_t token,
    SignalSubscription::Target target, uint64_t waiterToken,
    bool suppressActiveSelf, SignalWaitLatch *latch,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  if (target != SignalSubscription::NativeManagedWait &&
      target != SignalSubscription::DesignManagedWait) {
    context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    return false;
  }
  // A null managed object has no mutation identity. Preserve the positional
  // slot so resuspension can compare the wait identically without rebuilding
  // unchanged subscriptions.
  if (token == 0) {
    subscriptions.emplace_back(nullptr);
    return true;
  }
  if ((token & (kRecursiveWatchGroupBit | kClassWatchGroupBit)) != 0) {
    auto expand = (token & kRecursiveWatchGroupBit) != 0
                      ? talos_rt_expand_recursive_watch_group
                      : talos_rt_expand_class_watch_group;
    if (!expand) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    struct Environment {
      talos_rt_context *context;
      SignalSubscription::Target target;
      uint64_t waiterToken;
      bool suppressActiveSelf;
      SignalWaitLatch *latch;
      std::vector<std::unique_ptr<SignalSubscription>> *subscriptions;
    } environment{context, target,        waiterToken, suppressActiveSelf,
                  latch,   &subscriptions};
    auto append = [](void *opaque, uint64_t member) {
      auto &environment = *static_cast<Environment *>(opaque);
      return appendManagedSubscriptionUnlocked(
          environment.context, member, environment.target,
          environment.waiterToken, environment.suppressActiveSelf,
          environment.latch, *environment.subscriptions);
    };
    if (!expand(context, token, append, &environment)) {
      if (context->schedulerStatus == TALOS_RT_OK)
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    return true;
  }
  auto subscription = std::make_unique<SignalSubscription>();
  subscription->stableID = token;
  subscription->bitWidth = TALOS_RT_WAIT_WIDTH_MANAGED;
  subscription->edge = TALOS_RT_WAIT_EDGE_CHANGE;
  subscription->target = target;
  subscription->waiterToken = waiterToken;
  subscription->suppressActiveSelf = suppressActiveSelf;
  subscription->latch = latch;
  subscriptions.push_back(std::move(subscription));
  SignalSubscription *stored = subscriptions.back().get();
  TALOS_RT_TRY {
    context->managedWatchWaiters[token].insert(stored);
    // IEEE 1800-2023 10.3, 15.5.3: if a direct continuous/port watch starts
    // waiting on a named event that already triggered in this time slot,
    // record it so it reevaluates back to 0 when simulation time advances.
    if (!context->eventWatchTokenEvents.empty()) {
      if (auto eventEntry = context->eventWatchTokenEvents.find(token);
          eventEntry != context->eventWatchTokenEvents.end()) {
        if (auto found = context->events.find(eventEntry->second);
            found != context->events.end() && found->second.generation != 0 &&
            found->second.lastTriggeredTime == context->schedulerTime)
          expireNextSlot(context, eventEntry->second, found->second);
      }
    }
  }
  TALOS_RT_CATCH_ALL {
    auto waiters = context->managedWatchWaiters.find(token);
    if (waiters != context->managedWatchWaiters.end()) {
      waiters->second.erase(stored);
      if (waiters->second.empty())
        context->managedWatchWaiters.erase(waiters);
    }
    subscriptions.pop_back();
    TALOS_RT_RETHROW;
  }
  ++context->liveSignalSubscriptions;
  if (context->nativeSchedulePlan &&
      context->nativeSchedulePlan->specialization_fast)
    *context->nativeSchedulePlan->specialization_fast = 0;
  context->nativeScheduleGuardedFanoutActive = false;
  if (context->signalDiagnosticsEnabled) {
    ++context->signalDiagnostics.subscriptionsCurrent;
    context->signalDiagnostics.subscriptionsHighWater =
        std::max(context->signalDiagnostics.subscriptionsHighWater,
                 context->signalDiagnostics.subscriptionsCurrent);
  }
  return true;
}

} // namespace

bool talos_rt_register_vpi_signal_subscription_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t width,
    uint64_t alias,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  return talos_rt_register_runtime_signal_subscription_unlocked(
      context, stableID, width, SignalSubscription::VPIValueChange, alias,
      subscriptions);
}

bool talos_rt_register_runtime_signal_subscription_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t width,
    uint8_t target, uint64_t alias,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  if (!appendSignalSubscriptionUnlocked(
          context, stableID, width, TALOS_RT_WAIT_EDGE_CHANGE,
          static_cast<SignalSubscription::Target>(target), alias, false,
          nullptr, subscriptions))
    return false;
  // This is a runtime consumer outside the generated fanout. Keep its
  // accounting in this cold adapter so ordinary SV registration is unchanged;
  // the existing outsideStaticFanout cleanup releases the same count.
  if (context->execution &&
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS))
    return true; // The scoped writer route publishes this subscription.
  subscriptions.back()->outsideStaticFanout = true;
  ++context->nativeDynamicSignalSubscriptions;
  if (context->nativeSchedulePlan &&
      context->nativeSchedulePlan->specialization_fast)
    *context->nativeSchedulePlan->specialization_fast = 0;
  return true;
}

extern "C" talos_rt_status
talos_rt_v1_time_step_notify(talos_rt_context *context, uint64_t stableID,
                             uint32_t once) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    EventSnapshotTarget target{};
    talos_rt_status status = validateEventSnapshotTargetUnlocked(
        context, {stableID, /*width=*/1, /*flags=*/0}, target);
    if (status != TALOS_RT_OK)
      return status;
    if (context->timeStepBit != UINT64_MAX &&
        context->timeStepBit != target.bitOffset)
      return TALOS_RT_INVALID_DESIGN;
    context->timeStepBit = target.bitOffset;
    context->timeStepHandle = target.publicationHandle;
    // The current step, or the one of the initialization, has begun.
    context->timeStepPublished = context->schedulerTime;
    context->preponedSlotHooks |=
        once ? kNextStepSlotHook | kHandoffSlotHook : kTimeStepSlotHook;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_clocking_output_track(talos_rt_context *context, uint64_t stableID,
                                  uint64_t bitWidth, uint32_t edge) {
  if (!context || stableID == UINT64_MAX || bitWidth == 0 ||
      !validClockingOutputEdge(edge))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    if (!context->clockOccurrences)
      context->clockOccurrences =
          std::make_unique<ClockOccurrenceFeatureState>();
    ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
    ClockingOutputOccurrenceKey key{stableID, bitWidth, edge};
    if (feature.clockingOutputs.find(key) != feature.clockingOutputs.end())
      return TALOS_RT_OK;
    auto [inserted, fresh] = feature.clockingOutputs.try_emplace(key, nullptr);
    if (!fresh)
      return TALOS_RT_OK;
    TALOS_RT_TRY {
      if (!appendClockOccurrenceSubscriptionUnlocked(
              context, /*logicalToken=*/0, stableID, bitWidth, edge,
              /*waiterToken=*/0, /*native=*/false, /*occurrenceBit=*/0)) {
        feature.clockingOutputs.erase(inserted);
        return context->schedulerStatus == TALOS_RT_OK
                   ? TALOS_RT_INVALID_ARGUMENT
                   : context->schedulerStatus;
      }
      inserted->second = feature.subscriptions[0].back().get();
    }
    TALOS_RT_CATCH_ALL {
      feature.clockingOutputs.erase(key);
      TALOS_RT_RETHROW;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" uint32_t
talos_rt_v1_clocking_output_current(talos_rt_context *context,
                                    uint64_t stableID, uint64_t bitWidth,
                                    uint32_t edge) {
  if (!context || stableID == UINT64_MAX || bitWidth == 0 ||
      !validClockingOutputEdge(edge))
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->clockOccurrences)
      return 0;
    ClockingOutputOccurrenceKey key{stableID, bitWidth, edge};
    auto found = context->clockOccurrences->clockingOutputs.find(key);
    return found != context->clockOccurrences->clockingOutputs.end() &&
           found->second && found->second->clockingOutputSeen &&
           found->second->lastClockingOutputTime == context->schedulerTime;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" uint32_t
talos_rt_v1_clocking_block_event_pending(talos_rt_context *context,
                                         uint64_t stableID, uint64_t bitWidth,
                                         uint32_t edge) {
  if (!context || stableID == UINT64_MAX || bitWidth == 0 ||
      !validClockingOutputEdge(edge))
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->clockOccurrences)
      return 0;
    ClockingOutputOccurrenceKey key{stableID, bitWidth, edge};
    auto found = context->clockOccurrences->clockingOutputs.find(key);
    return found != context->clockOccurrences->clockingOutputs.end() &&
           found->second && found->second->clockingOutputSeen &&
           found->second->lastClockingOutputTime == context->schedulerTime &&
           found->second->lastClockingOutputEpoch ==
               context->observedRegionEpoch;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" uint32_t
talos_rt_v1_clocking_block_event_occurred(talos_rt_context *context,
                                          uint64_t stableID, uint64_t bitWidth,
                                          uint32_t edge) {
  if (!context || stableID == UINT64_MAX || bitWidth == 0 ||
      !validClockingOutputEdge(edge))
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->clockOccurrences)
      return 0;
    ClockingOutputOccurrenceKey key{stableID, bitWidth, edge};
    auto found = context->clockOccurrences->clockingOutputs.find(key);
    return found != context->clockOccurrences->clockingOutputs.end() &&
           found->second &&
           found->second->blockEventOccurred(context->schedulerTime,
                                             context->observedRegionEpoch);
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

void talos_rt_note_block_event_waiter_unlocked(talos_rt_context *context,
                                               uint64_t logical) {
  if (context->blockEventTime != context->schedulerTime ||
      context->blockEventEpoch != context->observedRegionEpoch) {
    context->blockEventWaiters.clear();
    context->blockEventTime = context->schedulerTime;
    context->blockEventEpoch = context->observedRegionEpoch;
  }
  context->blockEventWaiters.insert(logical);
}

bool talos_rt_block_event_ahead_unlocked(const talos_rt_context *context,
                                         uint64_t logical) {
  return context->blockEventTime == context->schedulerTime &&
         context->blockEventEpoch == context->observedRegionEpoch &&
         context->blockEventWaiters.count(logical) != 0;
}

void talos_rt_index_static_signal_bucket(
    talos_rt_context *context, const SignalSubscriptionBucketKey &key,
    std::vector<SignalSubscriptionBucketEntry> *bucket) {
  if (key.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
      key.id >= kIndexedStaticSignalObjects)
    return;
  auto &objects = context->staticSignalBucketPages;
  if (key.id >= objects.size())
    objects.resize(static_cast<size_t>(key.id) + 1);
  auto &pages = objects[key.id];
  auto position =
      std::lower_bound(pages.begin(), pages.end(), key.page,
                       [](const talos_rt_context::StaticSignalBucketPage &entry,
                          int64_t page) { return entry.page < page; });
  if (position != pages.end() && position->page == key.page)
    position->bucket = bucket;
  else
    pages.insert(position, {key.page, bucket});
}

void talos_rt_unindex_static_signal_bucket(
    talos_rt_context *context,
    const SignalSubscriptionBucketKey &key) noexcept {
  if (key.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
      key.id >= context->staticSignalBucketPages.size())
    return;
  auto &pages = context->staticSignalBucketPages[key.id];
  auto position =
      std::lower_bound(pages.begin(), pages.end(), key.page,
                       [](const talos_rt_context::StaticSignalBucketPage &entry,
                          int64_t page) { return entry.page < page; });
  if (position != pages.end() && position->page == key.page)
    pages.erase(position);
}

bool signalSubscriptionBucketRange(uint64_t stableID, uint64_t bitWidth,
                                   uint32_t &kind, uint32_t &id,
                                   int64_t &firstPage, int64_t &lastPage) {
  if (bitWidth == 0)
    return false;
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(stableID, &decoded))
    return false;
  auto page = [](__int128 bit) {
    __int128 result = bit / kSignalSubscriptionPageBits;
    if (bit < 0 && bit % kSignalSubscriptionPageBits != 0)
      --result;
    return result;
  };
  __int128 first = page(decoded.offset);
  __int128 last = page(static_cast<__int128>(decoded.offset) + bitWidth - 1);
  if (first < INT64_MIN || first > INT64_MAX || last < INT64_MIN ||
      last > INT64_MAX)
    return false;
  kind = decoded.kind;
  id = decoded.id;
  firstPage = static_cast<int64_t>(first);
  lastPage = static_cast<int64_t>(last);
  return true;
}

namespace {

bool isStaticCoverageSignal(talos_rt_context *context, uint64_t stableID,
                            uint64_t width) {
  talos_rt_stable_handle_v1 decoded;
  if (!context || width == 0 ||
      !talos_rt_stable_handle_decode(stableID, &decoded) ||
      decoded.offset < 0 ||
      (decoded.kind != TALOS_RT_STABLE_HANDLE_GLOBAL &&
       decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC &&
       decoded.kind != TALOS_RT_STABLE_HANDLE_AUTOMATIC))
    return false;
  uint64_t offset = static_cast<uint64_t>(decoded.offset);
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC) {
    auto state = context->nativeAutomaticStates.find(decoded.id);
    return state != context->nativeAutomaticStates.end() &&
           offset <= state->second.bitWidth &&
           width <= state->second.bitWidth - offset;
  }
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_GLOBAL)
    return context->execution &&
           offset <= context->execution->state_bit_count &&
           width <= context->execution->state_bit_count - offset;
  auto state = context->nativeStaticStates.find(decoded.id);
  return state != context->nativeStaticStates.end() &&
         offset <= state->second.bitWidth &&
         width <= state->second.bitWidth - offset;
}

bool isPersistentSnapshotSignal(talos_rt_context *context, uint64_t handle,
                                uint64_t width) {
  talos_rt_stable_handle_v1 decoded{};
  return talos_rt_stable_handle_decode(handle, &decoded) &&
         (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC ||
          decoded.kind == TALOS_RT_STABLE_HANDLE_GLOBAL) &&
         isStaticCoverageSignal(context, handle, width);
}

bool isPersistentSnapshotCapture(talos_rt_context *context,
                                 const talos_rt_observer_capture_abi_v1 &abi,
                                 const talos_rt_computed_capture_v1 &capture) {
  return (abi.kind == TALOS_RT_OBSERVER_CAPTURE_STORAGE ||
          abi.kind == TALOS_RT_OBSERVER_CAPTURE_NET) &&
         !capture.payload0 && !capture.payload1 && !capture.payload2 &&
         isPersistentSnapshotSignal(context, capture.stable_id, abi.width);
}

bool isValidArgumentRefCapture(talos_rt_context *context,
                               const talos_rt_observer_capture_abi_v1 &abi,
                               const talos_rt_computed_capture_v1 &capture) {
  if (!context || abi.kind != TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF ||
      abi.width == 0 || capture.payload1 > 2 || capture.payload2 != 0 ||
      (capture.payload1 == 0 && capture.stable_id != 0) ||
      (capture.payload1 != 0 && capture.stable_id == 0))
    return false;
  if (capture.payload1 == 0)
    return isStaticCoverageSignal(context, capture.payload0, abi.width);
  talos_rt_object_v1 *owner =
      talos_rt_object_from_managed_word(capture.stable_id);
  if (!owner || talos_rt_managed_word_from_object(owner) != capture.stable_id ||
      talos_rt_managed_object_context(owner) != context)
    return false;
  talos_rt_managed_kind_v1 expected = capture.payload1 == 1
                                          ? TALOS_RT_MANAGED_CLASS
                                          : TALOS_RT_MANAGED_REFERENCE_PATH;
  if (talos_rt_managed_object_kind(owner) != expected)
    return false;
  if (expected != TALOS_RT_MANAGED_CLASS)
    return true;
  const talos_rt_class_descriptor_v1 *descriptor =
      talos_rt_managed_object_class_descriptor(owner);
  uint64_t byteWidth = (uint64_t{abi.width} + 7) / 8;
  return descriptor && capture.payload0 >= sizeof(void *) &&
         capture.payload0 <= descriptor->instance_size &&
         byteWidth <= descriptor->instance_size - capture.payload0;
}

bool isValidManagedCapture(talos_rt_context *context,
                           const talos_rt_observer_capture_abi_v1 &abi,
                           const talos_rt_computed_capture_v1 &capture) {
  if (!context || abi.kind != TALOS_RT_OBSERVER_CAPTURE_MANAGED ||
      abi.width != 64 || capture.payload0 != 0 || capture.payload1 != 0 ||
      capture.payload2 != 0)
    return false;
  if (capture.stable_id == 0 || (capture.stable_id & UINT64_C(3)) == 1)
    return talos_rt_validate_string(context, capture.stable_id) == TALOS_RT_OK;
  talos_rt_object_v1 *object =
      talos_rt_object_from_managed_word(capture.stable_id);
  return object &&
         talos_rt_managed_word_from_object(object) == capture.stable_id &&
         talos_rt_managed_object_context(object) == context;
}

/// What a computed wait watches for the ref argument `capture` of `width`
/// bits (IEEE 1800-2023 13.5.2): the static signal its actual names, or the
/// managed value that holds it.
bool argumentRefWatch(talos_rt_context *context,
                      const talos_rt_computed_capture_v1 &capture,
                      uint32_t width, talos_rt_computed_dependency_v1 &watch) {
  if (capture.payload1 == 0) {
    if (capture.stable_id != 0 ||
        !isStaticCoverageSignal(context, capture.payload0, width))
      return false;
    watch = {capture.payload0, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL, width};
    return true;
  }
  if ((capture.payload1 != 1 && capture.payload1 != 2) ||
      capture.payload2 != 0)
    return false;
  talos_rt_object_v1 *object =
      talos_rt_object_from_managed_word(capture.stable_id);
  if (!object ||
      talos_rt_managed_word_from_object(object) != capture.stable_id ||
      talos_rt_managed_object_context(object) != context)
    return false;
  uint64_t token = 0;
  if (capture.payload1 == 2) {
    // A ref to an element of a queue, dynamic or associative array, or to
    // a part of one, names it through a reference path.
    talos_rt_reference_path_watch target;
    if (talos_rt_reference_path_watch_target(object, target) != TALOS_RT_OK)
      return false;
    if (!target.container && !target.object) {
      if (!isStaticCoverageSignal(context, target.payload, target.width))
        return false;
      watch = {target.payload, TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL,
               static_cast<uint32_t>(target.width)};
      return true;
    }
    token = target.container
                ? (target.elementRef
                       ? talos_rt_managed_ref_watch(target.container)
                       : talos_rt_v1_managed_watch(
                             target.container,
                             TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0))
                : talos_rt_v1_managed_watch(
                      target.object, TALOS_RT_MANAGED_WATCH_FIELD,
                      target.payload);
  } else if (talos_rt_managed_object_kind(object) == TALOS_RT_MANAGED_CLASS) {
    token = talos_rt_v1_managed_watch(object, TALOS_RT_MANAGED_WATCH_FIELD,
                                      capture.payload0);
  }
  if (token == 0)
    return false;
  watch = {token, TALOS_RT_OBSERVER_DEPENDENCY_MANAGED, 1};
  return true;
}

bool resolveArgumentRefDependenciesUnlocked(
    talos_rt_context *context,
    const talos_rt_execution_descriptor_v1 *execution,
    talos_rt_computed_wait_record_v1 *plan,
    uint32_t observerLimit = UINT32_MAX) {
  if (!context || !plan)
    return false;
  if (plan->dependency_count == 0)
    return true;
  auto *rawDependencies = reinterpret_cast<talos_rt_computed_dependency_v1 *>(
      reinterpret_cast<uint8_t *>(plan) + plan->dependencies_offset);
  if (observerLimit == UINT32_MAX) {
    bool hasArgumentRef = false;
    for (uint32_t index = 0; index != plan->dependency_count; ++index)
      hasArgumentRef |= rawDependencies[index].kind ==
                        TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF;
    if (!hasArgumentRef)
      return true;
  }
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      plan, plan->observers_offset, plan->observer_count);
  auto *captures = computedWaitSpan<talos_rt_computed_capture_v1>(
      plan, plan->captures_offset, plan->capture_count);
  auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      plan, plan->dependencies_offset, plan->dependency_count);
  if (!observers || !captures || !dependencies)
    return false;
  observerLimit = std::min(observerLimit, plan->observer_count);
  bool hasArgumentRef = false;
  for (uint32_t observerIndex = 0; observerIndex != observerLimit;
       ++observerIndex) {
    const talos_rt_computed_observer_v1 &observer = observers[observerIndex];
    for (uint32_t dependencyIndex = 0;
         dependencyIndex != observer.dependency_count; ++dependencyIndex)
      hasArgumentRef |=
          dependencies[observer.dependency_begin + dependencyIndex].kind ==
          TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF;
  }
  if (!hasArgumentRef)
    return true;
  if (!execution)
    return false;
  for (uint32_t observerIndex = 0; observerIndex != observerLimit;
       ++observerIndex) {
    const talos_rt_computed_observer_v1 &observer = observers[observerIndex];
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, observer.code_unit_id);
    if (!descriptor)
      return false;
    for (uint32_t dependencyIndex = 0;
         dependencyIndex != observer.dependency_count; ++dependencyIndex) {
      talos_rt_computed_dependency_v1 &dependency =
          dependencies[observer.dependency_begin + dependencyIndex];
      if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF)
        continue;
      if (dependency.stable_id < observer.capture_begin ||
          dependency.stable_id >=
              uint64_t{observer.capture_begin} + observer.capture_count)
        return false;
      uint32_t localCapture =
          static_cast<uint32_t>(dependency.stable_id - observer.capture_begin);
      if (descriptor->capture_abi[localCapture].kind !=
              TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF ||
          descriptor->capture_abi[localCapture].width != dependency.width)
        return false;
      talos_rt_computed_dependency_v1 watch;
      if (!argumentRefWatch(context, captures[dependency.stable_id],
                            dependency.width, watch))
        return false;
      dependency = watch;
    }
  }
  return true;
}

void eraseExactEventRegistrationUnlocked(talos_rt_context *context,
                                         uint64_t logicalToken) {
  if (!context || !context->exactEvents || logicalToken == 0)
    return;
  ExactEventFeatureState &feature = *context->exactEvents;
  auto owned = feature.registrations.find(logicalToken);
  if (owned == feature.registrations.end())
    return;
  if (owned->second && owned->second->strobePending &&
      feature.pendingStrobeCount != 0)
    finishPendingStrobe(context);
  for (const auto &pointer : owned->second->clauses) {
    if (!pointer)
      continue;
    ExactEventClause &clause = *pointer;
    for (const SignalSubscriptionBucketSlot &slot : clause.bucketSlots) {
      auto bucket = feature.subscriptionBuckets.find(slot.key);
      if (bucket == feature.subscriptionBuckets.end() ||
          slot.bucketIndex >= bucket->second.size())
        continue;
      ExactEventBucketEntry &entry = bucket->second[slot.bucketIndex];
      if (entry.clause != &clause)
        continue;
      ExactEventBucketEntry moved = bucket->second.back();
      size_t movedFrom = bucket->second.size() - 1;
      entry = moved;
      bucket->second.pop_back();
      if (slot.bucketIndex != movedFrom && moved.clause &&
          moved.slotIndex < moved.clause->bucketSlots.size())
        moved.clause->bucketSlots[moved.slotIndex].bucketIndex =
            slot.bucketIndex;
      if (bucket->second.empty())
        feature.subscriptionBuckets.erase(bucket);
    }
    for (uint64_t eventKey : clause.eventKeys) {
      auto bucket = feature.eventBuckets.find(eventKey);
      if (bucket == feature.eventBuckets.end())
        continue;
      auto &entries = bucket->second;
      entries.erase(std::remove(entries.begin(), entries.end(), &clause),
                    entries.end());
      if (entries.empty())
        feature.eventBuckets.erase(bucket);
    }
    if ((!clause.bucketSlots.empty() || !clause.eventKeys.empty()) &&
        context->signalDiagnosticsEnabled &&
        context->signalDiagnostics.subscriptionsCurrent != 0)
      --context->signalDiagnostics.subscriptionsCurrent;
  }
  if (owned->second && owned->second->snapshotIdentity) {
    --feature.snapshotOwnerCount;
    if (!feature.snapshotOwnerCount && feature.snapshots.empty())
      feature.snapshotFlush = nullptr;
  }
  feature.registrations.erase(owned);
  for (auto bucket = feature.subscriptionBuckets.begin();
       bucket != feature.subscriptionBuckets.end();) {
    if (bucket->second.empty())
      bucket = feature.subscriptionBuckets.erase(bucket);
    else
      ++bucket;
  }
  if (feature.registrations.empty() && feature.subscriptionBuckets.empty() &&
      feature.eventBuckets.empty() && feature.snapshots.empty() &&
      !feature.dispatchDepth && !feature.flushingSnapshots &&
      !feature.collectingSnapshotNotifications)
    context->exactEvents.reset();
}

} // namespace

bool talos::runtime::appendArgumentRefReads(
    talos_rt_context *context,
    const talos_rt_observer_descriptor_v1 &descriptor,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    std::vector<uint64_t> &reads) {
  if (captureCount > descriptor.capture_count)
    return false;
  TALOS_RT_TRY {
    for (uint32_t index = 0; index != captureCount; ++index) {
      const talos_rt_observer_capture_abi_v1 &abi = descriptor.capture_abi[index];
      if (abi.kind != TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF)
        continue;
      talos_rt_computed_dependency_v1 watch;
      if (!argumentRefWatch(context, captures[index], abi.width, watch))
        return false;
      if (watch.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED)
        reads.push_back(watch.stable_id);
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

void talos_rt_unregister_exact_events_unlocked(talos_rt_context *context,
                                               uint64_t logicalToken) {
  eraseExactEventRegistrationUnlocked(context, logicalToken);
}

talos_rt_status validateEventSnapshotTargetUnlocked(
    talos_rt_context *context, const talos_rt_event_snapshot_target_v1 &target,
    EventSnapshotTarget &resolved) {
  if (!context || !context->execution || !target.width ||
      (target.flags & ~(TALOS_RT_EVENT_SNAPSHOT_FOUR_STATE |
                        TALOS_RT_EVENT_SNAPSHOT_CANCEL_NBA)) ||
      (context->twoState() &&
       (target.flags & TALOS_RT_EVENT_SNAPSHOT_FOUR_STATE)))
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_stable_handle_v1 decoded{};
  if (!talos_rt_stable_handle_decode(target.stable_id, &decoded) ||
      decoded.offset < 0)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t offset = static_cast<uint64_t>(decoded.offset);
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    const auto *state = findNativeStaticState(context, decoded.id);
    if (!state || offset || state->bitWidth != target.width)
      return TALOS_RT_INVALID_HANDLE;
    offset = state->bitOffset;
  } else if (decoded.kind != TALOS_RT_STABLE_HANDLE_GLOBAL) {
    return TALOS_RT_INVALID_HANDLE;
  }
  uint64_t limit = context->execution->state_bit_count;
  if (offset > limit || target.width > limit - offset)
    return TALOS_RT_INVALID_HANDLE;
  for (uint64_t bit = offset; bit < offset + target.width;) {
    uint64_t width =
        std::min<uint64_t>(64 - bit % 64, offset + target.width - bit);
    uint64_t mask = (UINT64_MAX >> (64 - width)) << (bit % 64);
    uint64_t limb = bit / 64;
    if ((limb < context->forceMask.size() &&
         (context->forceMask[limb] & mask)) ||
        (limb < context->assignMask.size() &&
         (context->assignMask[limb] & mask)))
      return TALOS_RT_INVALID_DESIGN;
    bit += width;
  }
  uint64_t publication =
      talos_rt_canonical_state_handle_unlocked(context, offset, target.width);
  if (publication == UINT64_MAX)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_stable_handle_v1 published{};
  talos_rt_stable_handle_decode(publication, &published);
  if (published.kind == TALOS_RT_STABLE_HANDLE_GLOBAL) {
    // One destination is one packed object's notification identity. Reject a
    // global range that crosses registered objects instead of silently losing
    // their static subscribers. Disjoint objects use distinct target records.
    if (context->nativeStaticStateRangesValid) {
      const auto &ranges = context->nativeStaticStateRanges;
      auto after =
          std::lower_bound(ranges.begin(), ranges.end(), offset + target.width,
                           [](const auto &range, uint64_t end) {
                             return range.bitOffset < end;
                           });
      if (after != ranges.begin() && (after - 1)->prefixEnd > offset)
        return TALOS_RT_INVALID_HANDLE;
    } else {
      for (const auto &[id, state] : context->nativeStaticStates) {
        (void)id;
        if (offset < state.bitOffset + state.bitWidth &&
            state.bitOffset < offset + target.width)
          return TALOS_RT_INVALID_HANDLE;
      }
    }
  }
  resolved = {target, offset, publication};
  return TALOS_RT_OK;
}

talos_rt_status registerExactEvent(
    talos_rt_context *context,
    const talos_rt_computed_wait_record_v1 *eventPlan, uint64_t eventPlanSize,
    uint32_t expectedStrobe, uint64_t observerCodeUnit,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    const talos_rt_event_snapshot_target_v1 *targets, uint32_t targetCount,
    decltype(&talos_rt_v1_event_snapshot_flush) snapshotFlush) {
  bool snapshot = targetCount != 0;
  if (!context || !eventPlan ||
      eventPlanSize < sizeof(talos_rt_computed_wait_record_v1) ||
      expectedStrobe > 1 || observerCodeUnit == 0 ||
      (captureCount != 0 && !captures) ||
      (snapshot && (!targets || !snapshotFlush)) || eventPlanSize > SIZE_MAX ||
      eventPlanSize > UINT64_MAX - 7 ||
      uint64_t{captureCount} * sizeof(*captures) > SIZE_MAX ||
      uint64_t{targetCount} * sizeof(*targets) > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  uint64_t insertedLogicalToken = 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    if (snapshot &&
        (context->observerDepth || context->exactEventEvaluationDepth))
      return TALOS_RT_INVALID_LIFECYCLE;
    uint64_t logicalToken = context->activeLogicalProcessToken;
    if (logicalToken == 0)
      return TALOS_RT_INVALID_LIFECYCLE;
    bool native = (logicalToken & kNativeLogicalProcessTag) != 0;
    const talos_rt_execution_descriptor_v1 *execution = nullptr;
    if (native) {
      uint64_t token = logicalToken & ~kNativeLogicalProcessTag;
      ScheduledProcess *process = findScheduledProcess(context, token);
      if (!process || !process->instance ||
          process->instance != context->activeNativeProcess ||
          !process->instance->descriptor)
        return TALOS_RT_INVALID_LIFECYCLE;
      execution = process->instance->descriptor->execution;
    } else {
      if (!context->activeDesignTask ||
          context->activeDesignTaskID != logicalToken ||
          !context->designTaskExecuting)
        return TALOS_RT_INVALID_LIFECYCLE;
      execution = context->execution;
    }
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, observerCodeUnit);
    if (!descriptor || descriptor->capture_count != captureCount ||
        (captureCount && !descriptor->capture_abi) ||
        (snapshot ? (descriptor->flags & ~TALOS_RT_OBSERVER_FOUR_STATE) != 0
                  : (descriptor->result_width != 1 || descriptor->flags != 0 ||
                     captureCount == 0 ||
                     descriptor->capture_abi[0].kind !=
                         TALOS_RT_OBSERVER_CAPTURE_COVERGROUP)))
      return TALOS_RT_INVALID_DESIGN;
    if (snapshot && (context->nativeSchedulePlan || expectedStrobe))
      return TALOS_RT_TIER_UNAVAILABLE;
    if (snapshot && native &&
        (execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) &&
        context->activeNativeProcess->tier != TALOS_RT_TIER_BYTECODE)
      return TALOS_RT_TIER_UNAVAILABLE;
    if (snapshot && context->publicationBatch.depth)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto availableSampler = [&](const talos_rt_observer_descriptor_v1 *value) {
      bool bytecode =
          !native ||
          context->activeNativeProcess->tier == TALOS_RT_TIER_BYTECODE ||
          (execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE);
      return value && (bytecode ? value->bytecode_function !=
                                      TALOS_RT_OBSERVER_NO_BYTECODE
                                : (value->native_evaluator ||
                                   value->bytecode_function !=
                                       TALOS_RT_OBSERVER_NO_BYTECODE));
    };
    if (snapshot && !availableSampler(descriptor))
      return TALOS_RT_TIER_UNAVAILABLE;
    if (!talos_rt_validate_computed_wait_record(execution, eventPlan,
                                                eventPlanSize) ||
        eventPlan->clause_count > 64 || eventPlan->total_size != eventPlanSize)
      return TALOS_RT_INVALID_DESIGN;

    uint64_t covergroupHandle = 0;
    for (uint32_t index = 0; index != captureCount; ++index) {
      const talos_rt_observer_capture_abi_v1 &abi =
          descriptor->capture_abi[index];
      const talos_rt_computed_capture_v1 &capture = captures[index];
      if (snapshot) {
        if (!isPersistentSnapshotCapture(context, abi, capture))
          return TALOS_RT_INVALID_DESIGN;
        continue;
      }
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF) {
        if (!isValidArgumentRefCapture(context, abi, capture))
          return TALOS_RT_INVALID_DESIGN;
        continue;
      }
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_MANAGED) {
        if (!isValidManagedCapture(context, abi, capture))
          return TALOS_RT_INVALID_DESIGN;
        continue;
      }
      if (capture.payload0 != 0 || capture.payload1 != 0 ||
          capture.payload2 != 0 || abi.kind == TALOS_RT_OBSERVER_CAPTURE_VALUE)
        return TALOS_RT_INVALID_DESIGN;
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_COVERGROUP) {
        if (index != 0 || covergroupHandle != 0 || capture.stable_id == 0 ||
            abi.width != 64)
          return TALOS_RT_INVALID_DESIGN;
        covergroupHandle = capture.stable_id;
        continue;
      }
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_EVENT) {
        if (capture.stable_id == UINT64_MAX ||
            talos_rt_stable_handle_is_dynamic_event(capture.stable_id))
          continue;
        talos_rt_stable_handle_v1 decoded;
        if (!talos_rt_stable_handle_decode(capture.stable_id, &decoded))
          return TALOS_RT_INVALID_DESIGN;
        continue;
      }
      talos_rt_stable_handle_v1 decoded;
      if (!talos_rt_stable_handle_decode(capture.stable_id, &decoded))
        return TALOS_RT_INVALID_DESIGN;
    }
    bool strobe = false;
    if (!snapshot) {
      if (covergroupHandle == 0)
        return TALOS_RT_INVALID_DESIGN;
      talos_rt_status status = talos_rt_covergroup_strobe_unlocked(
          context, covergroupHandle, strobe);
      if (status != TALOS_RT_OK)
        return status;
      if (strobe != (expectedStrobe != 0))
        return TALOS_RT_INVALID_DESIGN;
    }
    std::vector<EventSnapshotTarget> snapshotTargets;
    uint64_t snapshotWidth = 0;
    for (uint32_t index = 0; index != targetCount; ++index) {
      EventSnapshotTarget target{};
      auto status =
          validateEventSnapshotTargetUnlocked(context, targets[index], target);
      if (status != TALOS_RT_OK)
        return status;
      snapshotWidth += target.abi.width;
      if (snapshotWidth > UINT32_MAX)
        return TALOS_RT_INVALID_DESIGN;
      snapshotTargets.push_back(target);
    }
    if (snapshot && descriptor->result_width != snapshotWidth)
      return TALOS_RT_INVALID_DESIGN;
    if (snapshot) {
      std::vector<std::pair<uint64_t, uint64_t>> occupied;
      auto append = [&](const auto &values) {
        for (const auto &target : values)
          occupied.emplace_back(target.bitOffset,
                                target.bitOffset + target.abi.width);
      };
      append(snapshotTargets);
      if (context->exactEvents)
        for (const auto &[owner, registration] :
             context->exactEvents->registrations) {
          (void)owner;
          append(registration->snapshotTargets);
        }
      std::sort(occupied.begin(), occupied.end());
      for (size_t index = 1; index < occupied.size(); ++index)
        if (occupied[index - 1].second > occupied[index].first)
          return TALOS_RT_INVALID_DESIGN;
      const auto *clauses = computedWaitSpan<talos_rt_computed_clause_v1>(
          eventPlan, eventPlan->clauses_offset, eventPlan->clause_count);
      if (!clauses)
        return TALOS_RT_INVALID_DESIGN;
      for (uint32_t index = 0; index < eventPlan->clause_count; ++index)
        if (clauses[index].flags)
          return TALOS_RT_INVALID_DESIGN;
    }

    const auto *eventObservers =
        computedWaitSpan<talos_rt_computed_observer_v1>(
            eventPlan, eventPlan->observers_offset, eventPlan->observer_count);
    const auto *eventCaptures = computedWaitSpan<talos_rt_computed_capture_v1>(
        eventPlan, eventPlan->captures_offset, eventPlan->capture_count);
    const auto *eventDependencies =
        computedWaitSpan<talos_rt_computed_dependency_v1>(
            eventPlan, eventPlan->dependencies_offset,
            eventPlan->dependency_count);
    if (!eventObservers || !eventCaptures || !eventDependencies)
      return TALOS_RT_INVALID_DESIGN;
    for (uint32_t observerIndex = 0; observerIndex != eventPlan->observer_count;
         ++observerIndex) {
      const auto &observer = eventObservers[observerIndex];
      const auto *eventDescriptor =
          findObserverDescriptor(execution, observer.code_unit_id);
      if (!eventDescriptor)
        return TALOS_RT_INVALID_DESIGN;
      if (snapshot && !availableSampler(eventDescriptor))
        return TALOS_RT_TIER_UNAVAILABLE;
      for (uint32_t captureIndex = 0; captureIndex != observer.capture_count;
           ++captureIndex) {
        const auto &abi = eventDescriptor->capture_abi[captureIndex];
        const auto &capture =
            eventCaptures[observer.capture_begin + captureIndex];
        if (snapshot) {
          if (!isPersistentSnapshotCapture(context, abi, capture))
            return TALOS_RT_INVALID_DESIGN;
          continue;
        }
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF) {
          if (!isValidArgumentRefCapture(context, abi, capture))
            return TALOS_RT_INVALID_DESIGN;
          continue;
        }
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_MANAGED) {
          if (!isValidManagedCapture(context, abi, capture))
            return TALOS_RT_INVALID_DESIGN;
          continue;
        }
        if (capture.payload0 != 0 || capture.payload1 != 0 ||
            capture.payload2 != 0)
          return TALOS_RT_INVALID_DESIGN;
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_COVERGROUP ||
            abi.kind == TALOS_RT_OBSERVER_CAPTURE_VALUE)
          return TALOS_RT_INVALID_DESIGN;
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_EVENT) {
          if (capture.stable_id == UINT64_MAX ||
              talos_rt_stable_handle_is_dynamic_event(capture.stable_id))
            continue;
          talos_rt_stable_handle_v1 decoded;
          if (!talos_rt_stable_handle_decode(capture.stable_id, &decoded))
            return TALOS_RT_INVALID_DESIGN;
          continue;
        }
        talos_rt_stable_handle_v1 decoded;
        if (!talos_rt_stable_handle_decode(capture.stable_id, &decoded))
          return TALOS_RT_INVALID_DESIGN;
      }
      if (observerIndex < eventPlan->clause_count)
        for (uint32_t dependencyIndex = 0;
             dependencyIndex != observer.dependency_count; ++dependencyIndex) {
          const auto &dependency =
              eventDependencies[observer.dependency_begin + dependencyIndex];
          if (snapshot &&
              (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL ||
               !isPersistentSnapshotSignal(context, dependency.stable_id,
                                           dependency.width)))
            return TALOS_RT_INVALID_DESIGN;
          if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF)
            continue;
          if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED) {
            if (dependency.stable_id == 0 || dependency.width != 1)
              return TALOS_RT_INVALID_DESIGN;
            continue;
          }
          if (!snapshot &&
              dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT) {
            if (dependency.width != 1)
              return TALOS_RT_INVALID_DESIGN;
            if (dependency.stable_id != UINT64_MAX &&
                !talos_rt_stable_handle_is_dynamic_event(
                    dependency.stable_id)) {
              talos_rt_stable_handle_v1 decoded;
              if (!talos_rt_stable_handle_decode(dependency.stable_id,
                                                 &decoded))
                return TALOS_RT_INVALID_DESIGN;
            }
            continue;
          }
          if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL ||
              !isStaticCoverageSignal(context, dependency.stable_id,
                                      dependency.width))
            return TALOS_RT_INVALID_DESIGN;
        }
    }
    if (context->exactEvents &&
        context->exactEvents->registrations.count(logicalToken) != 0)
      return TALOS_RT_INVALID_LIFECYCLE;

    auto registration = std::make_unique<ExactEventRegistration>();
    registration->ownerLogicalToken = logicalToken;
    registration->observerCodeUnitID = observerCodeUnit;
    registration->covergroupHandle = covergroupHandle;
    registration->native = native;
    registration->strobe = strobe;
    if (snapshot) {
      registration->snapshotIdentity =
          std::make_shared<EventSnapshotIdentity>();
      registration->snapshotTargets = std::move(snapshotTargets);
    }
    registration->eventPlan.resize((eventPlanSize + 7) / 8);
    std::memcpy(registration->eventPlan.data(), eventPlan, eventPlanSize);
    if (captureCount)
      registration->captures.assign(captures, captures + captureCount);
    registration->clauses.reserve(eventPlan->clause_count);
    auto *resolvedPlan = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
        registration->eventPlan.data());
    if (!resolveArgumentRefDependenciesUnlocked(
            context, execution, resolvedPlan, resolvedPlan->clause_count))
      return TALOS_RT_INVALID_DESIGN;
    if (snapshot) {
      auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
          resolvedPlan, resolvedPlan->dependencies_offset,
          resolvedPlan->dependency_count);
      for (uint32_t index = 0; index < resolvedPlan->dependency_count;
           ++index) {
        auto &dependency = dependencies[index];
        talos_rt_stable_handle_v1 decoded{};
        if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL ||
            !isPersistentSnapshotSignal(context, dependency.stable_id,
                                        dependency.width) ||
            !talos_rt_stable_handle_decode(dependency.stable_id, &decoded))
          return TALOS_RT_INVALID_DESIGN;
        uint64_t offset = static_cast<uint64_t>(decoded.offset);
        if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
          const auto *state = findNativeStaticState(context, decoded.id);
          if (!state)
            return TALOS_RT_INVALID_HANDLE;
          offset += state->bitOffset;
        }
        dependency.stable_id = talos_rt_canonical_state_handle_unlocked(
            context, offset, dependency.width);
        if (dependency.stable_id == UINT64_MAX)
          return TALOS_RT_INVALID_HANDLE;
      }
    }
    if (!context->exactEvents)
      context->exactEvents = std::make_unique<ExactEventFeatureState>();
    ExactEventFeatureState &feature = *context->exactEvents;
    if (snapshot && feature.snapshotOwnerCount == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    ExactEventRegistration *stored = registration.get();
    feature.registrations.emplace(logicalToken, std::move(registration));
    if (snapshot)
      ++feature.snapshotOwnerCount;
    insertedLogicalToken = logicalToken;
    auto rollback = [&] {
      eraseExactEventRegistrationUnlocked(context, logicalToken);
    };
    auto *storedPlan = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
        stored->eventPlan.data());
    auto *storedObservers = computedWaitSpan<talos_rt_computed_observer_v1>(
        storedPlan, storedPlan->observers_offset, storedPlan->observer_count);
    auto *storedDependencies =
        computedWaitSpan<talos_rt_computed_dependency_v1>(
            storedPlan, storedPlan->dependencies_offset,
            storedPlan->dependency_count);
    for (uint32_t index = 0; index != storedPlan->clause_count; ++index) {
      auto clause = std::make_unique<ExactEventClause>();
      clause->registration = stored;
      clause->clauseIndex = index;
      const auto &primary = storedObservers[index];
      clause->bucketSlots.reserve(primary.dependency_count);
      ExactEventClause *storedClause = clause.get();
      stored->clauses.push_back(std::move(clause));
      std::unordered_set<SignalSubscriptionBucketKey,
                         SignalSubscriptionBucketKeyHash>
          indexedAliases;
      for (uint32_t dependencyIndex = 0;
           dependencyIndex != primary.dependency_count; ++dependencyIndex) {
        const auto &dependency =
            storedDependencies[primary.dependency_begin + dependencyIndex];
        if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED)
          continue;
        if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT) {
          // IEEE 1800-2023 15.5.5.2: a null event never triggers.
          if (dependency.stable_id == UINT64_MAX)
            continue;
          if (std::find(storedClause->eventKeys.begin(),
                        storedClause->eventKeys.end(),
                        dependency.stable_id) == storedClause->eventKeys.end()) {
            storedClause->eventKeys.push_back(dependency.stable_id);
            feature.eventBuckets[dependency.stable_id].push_back(storedClause);
          }
          continue;
        }
        if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL) {
          rollback();
          return TALOS_RT_INVALID_DESIGN;
        }
        std::vector<std::pair<uint64_t, uint64_t>> aliases{
            {dependency.stable_id, dependency.width}};
        if (snapshot) {
          talos_rt_stable_handle_v1 decoded{};
          talos_rt_stable_handle_decode(dependency.stable_id, &decoded);
          uint64_t begin = static_cast<uint64_t>(decoded.offset);
          if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
            begin += findNativeStaticState(context, decoded.id)->bitOffset;
          uint64_t end = begin + dependency.width;
          aliases.emplace_back(
              talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_GLOBAL, 0,
                                            static_cast<int64_t>(begin)),
              dependency.width);
          auto appendAlias = [&](uint32_t id, uint64_t low, uint64_t high) {
            uint64_t first = std::max(begin, low), last = std::min(end, high);
            if (first < last)
              aliases.emplace_back(talos_rt_stable_handle_encode(
                                       TALOS_RT_STABLE_HANDLE_STATIC, id,
                                       static_cast<int64_t>(first - low)),
                                   last - first);
          };
          // Canonicalization primed the sorted range cache. Prefix maxima
          // skip declarations that cannot overlap this physical dependency;
          // retain the allocation-free fallback under memory pressure.
          if (context->nativeStaticStateRangesValid) {
            const auto &ranges = context->nativeStaticStateRanges;
            auto first = std::upper_bound(ranges.begin(), ranges.end(), begin,
                                          [](uint64_t low, const auto &range) {
                                            return low < range.prefixEnd;
                                          });
            for (auto current = first;
                 current != ranges.end() && current->bitOffset < end; ++current)
              appendAlias(current->id, current->bitOffset, current->bitEnd);
          } else {
            for (const auto &[id, state] : context->nativeStaticStates)
              appendAlias(id, state.bitOffset,
                          state.bitOffset + state.bitWidth);
          }
        }
        for (const auto &alias : aliases) {
          uint32_t kind = 0;
          uint32_t id = 0;
          int64_t firstPage = 0;
          int64_t lastPage = 0;
          if (!signalSubscriptionBucketRange(alias.first, alias.second, kind,
                                             id, firstPage, lastPage)) {
            rollback();
            return TALOS_RT_INVALID_DESIGN;
          }
          __int128 pageCount = static_cast<__int128>(lastPage) - firstPage + 1;
          if (pageCount <= 0) {
            rollback();
            return TALOS_RT_OUT_OF_RESOURCES;
          }
          bool wide = pageCount > kMaximumIndexedSignalPages;
          int64_t indexedFirst = wide ? kWideSignalSubscriptionPage : firstPage;
          int64_t indexedLast = wide ? kWideSignalSubscriptionPage : lastPage;
          for (int64_t page = indexedFirst;; ++page) {
            SignalSubscriptionBucketKey key{kind, id, page};
            bool alreadyIndexed =
                snapshot ? !indexedAliases.insert(key).second
                         : std::any_of(storedClause->bucketSlots.begin(),
                                       storedClause->bucketSlots.end(),
                                       [&](const auto &slot) {
                                         return slot.key == key;
                                       });
            if (!alreadyIndexed) {
              auto &bucket = feature.subscriptionBuckets[key];
              size_t slot = storedClause->bucketSlots.size();
              // Record the reverse edge first. If growing the forward bucket
              // then fails, registration rollback sees the provisional
              // out-of-range index and safely discards this clause without
              // leaving a dangling bucket pointer.
              storedClause->bucketSlots.push_back(
                  {key, std::numeric_limits<size_t>::max()});
              bucket.push_back({storedClause, slot});
              storedClause->bucketSlots.back().bucketIndex = bucket.size() - 1;
            }
            if (page == indexedLast)
              break;
          }
          talos_rt_note_event_index_unlocked(context, kind, id,
                                             /*tracked=*/false);
        }
      }
      if ((!storedClause->bucketSlots.empty() ||
           !storedClause->eventKeys.empty()) &&
          context->signalDiagnosticsEnabled) {
        ++context->signalDiagnostics.subscriptionsCurrent;
        context->signalDiagnostics.subscriptionsHighWater =
            std::max(context->signalDiagnostics.subscriptionsHighWater,
                     context->signalDiagnostics.subscriptionsCurrent);
      }
    }
    if (snapshot)
      context->exactEvents->snapshotFlush = snapshotFlush;
    insertedLogicalToken = 0;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    if (insertedLogicalToken != 0) {
      ContextMutexLock lock(context);
      eraseExactEventRegistrationUnlocked(context, insertedLogicalToken);
    }
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH(const std::length_error &) {
    if (insertedLogicalToken != 0) {
      ContextMutexLock lock(context);
      eraseExactEventRegistrationUnlocked(context, insertedLogicalToken);
    }
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  TALOS_RT_CATCH_ALL {
    if (insertedLogicalToken != 0) {
      ContextMutexLock lock(context);
      eraseExactEventRegistrationUnlocked(context, insertedLogicalToken);
    }
    return TALOS_RT_INVALID_DESIGN;
  }
}

extern "C" talos_rt_status talos_rt_v1_covergroup_clock_event_register(
    talos_rt_context *context,
    const talos_rt_computed_wait_record_v1 *eventPlan, uint64_t eventPlanSize,
    uint32_t expectedStrobe, uint64_t observerCodeUnit,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount) {
  return registerExactEvent(context, eventPlan, eventPlanSize, expectedStrobe,
                            observerCodeUnit, captures, captureCount, nullptr,
                            0);
}


void talos_rt_unregister_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    uint64_t waiterToken, bool designWaiter) {
  if (!context) {
    subscriptions.clear();
    return;
  }
  size_t poolLimit = kPooledSignalSubscriptions;
  if (waiterToken != 0) {
    bool *computedRegistered = nullptr;
    bool *postponedWait = nullptr;
    if (designWaiter) {
      // Generic computed waits may depend only on events or managed objects.
      // Such a wait has no signal subscription, and a dequeued design task is
      // owner-addressable only through the active-task slot until finalization
      // reindexes it.
      ScheduledDesignTask *task = nullptr;
      if (context->activeDesignTaskID == waiterToken &&
          context->activeDesignTask)
        task = context->activeDesignTask;
      else {
        auto indexed = context->scheduledDesignTaskIndices.find(waiterToken);
        if (indexed != context->scheduledDesignTaskIndices.end() &&
            indexed->second < context->scheduledDesignTasks.size())
          task = &context->scheduledDesignTasks[indexed->second];
      }
      if (task) {
        computedRegistered = &task->computedObserverWaitRegistered;
        postponedWait = &task->postponedObserverWait;
      }
    } else if (ScheduledProcess *process =
                   findScheduledProcess(context, waiterToken)) {
      computedRegistered = &process->computedObserverWaitRegistered;
      postponedWait = &process->postponedObserverWait;
    }
    if (postponedWait && *postponedWait) {
      poolLimit = std::max(poolLimit, subscriptions.size());
      *postponedWait = false;
      // A monitor without subscriptions was never counted as a computed waiter.
      if (!talos_rt_end_monitor_wait_unlocked(
              context, designWaiter ? waiterToken
                                    : kNativeLogicalProcessTag | waiterToken))
        *computedRegistered = false;
    }
    if (computedRegistered && *computedRegistered) {
      *computedRegistered = false;
      if (context->activeComputedObserverWaiterCount != 0)
        --context->activeComputedObserverWaiterCount;
    }
    uint64_t logicalToken =
        designWaiter ? waiterToken : kNativeLogicalProcessTag | waiterToken;
    bool terminated =
        designWaiter
            ? context->terminatedDesignTasks.count(waiterToken) != 0 ||
                  context->killedDesignTasks.count(waiterToken) != 0
            : context->terminatedNativeProcesses.count(waiterToken) != 0 ||
                  context->killedNativeProcesses.count(waiterToken) != 0;
    if (terminated)
      eraseExactEventRegistrationUnlocked(context, logicalToken);
    if (context->noChangeChecks) {
      auto &checks = context->noChangeChecks->checks;
      for (auto current = checks.begin(); current != checks.end();) {
        if (current->first.logicalToken == logicalToken)
          current = checks.erase(current);
        else
          ++current;
      }
      if (checks.empty())
        context->noChangeChecks.reset();
    }
    if (context->clockOccurrences) {
      ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
      if (auto occurrence = feature.waits.find(logicalToken);
          occurrence != feature.waits.end()) {
        if (occurrence->second.conditionMask != 0 &&
            feature.conditionalWaitCount != 0)
          --feature.conditionalWaitCount;
        feature.waits.erase(occurrence);
        // Compiler-private Clause 31 timers have the same lifetime as their
        // coordinator's clock-occurrence wait. Remove only this token's live
        // calendar nodes even when other timing coordinators remain
        // registered. Ordinary signal-wait unregister never enters this cold
        // owner index.
        eraseReplaceableEventsForOwnerUnlocked(context, logicalToken);
      }
      eraseClockOccurrenceSubscriptionsUnlocked(context, logicalToken);
      if (feature.waits.empty() && feature.subscriptions.empty() &&
          feature.subscriptionBuckets.empty())
        context->clockOccurrences.reset();
    }
  }
  for (const std::unique_ptr<SignalSubscription> &owned : subscriptions) {
    if (!owned)
      continue;
    SignalSubscription &subscription = *owned;
    if (!subscription.parked)
      --context->liveSignalSubscriptions;
    if (subscription.target == SignalSubscription::NativeManagedWait ||
        subscription.target == SignalSubscription::DesignManagedWait) {
      auto waiters = context->managedWatchWaiters.find(subscription.stableID);
      if (waiters != context->managedWatchWaiters.end()) {
        waiters->second.erase(&subscription);
        if (waiters->second.empty())
          context->managedWatchWaiters.erase(waiters);
      }
    }
    if ((subscription.target == SignalSubscription::NativeComputedWait ||
         subscription.outsideStaticFanout) &&
        context->nativeDynamicSignalSubscriptions != 0)
      --context->nativeDynamicSignalSubscriptions;
    if (subscription.target == SignalSubscription::NativeComputedWait)
      --context->nativeComputedSignalSubscriptions;
    if (subscription.conditional())
      --context->conditionalSignalSubscriptions;
    for (const SignalSubscriptionBucketSlot &slot : subscription.bucketSlots) {
      auto bucket = context->signalSubscriptionBuckets.find(slot.key);
      if (bucket == context->signalSubscriptionBuckets.end())
        continue;
      if (slot.bucketIndex < bucket->second.size()) {
        SignalSubscriptionBucketEntry &entry = bucket->second[slot.bucketIndex];
        if (entry.subscription == &subscription) {
          SignalSubscriptionBucketEntry moved = bucket->second.back();
          entry = moved;
          bucket->second.pop_back();
          --context->signalSubscriptionObjectFilter
                [signalSubscriptionObjectFilterIndex(slot.key.kind,
                                                     slot.key.id)];
          if (moved.subscription && moved.subscription != &subscription &&
              moved.slotIndex < moved.subscription->bucketSlots.size())
            moved.subscription->bucketSlots[moved.slotIndex].bucketIndex =
                slot.bucketIndex;
        }
      }
      if (bucket->second.empty()) {
        talos_rt_unindex_static_signal_bucket(context, slot.key);
        // Keep the emptied node for the next bucket when there is room; the
        // reservation makes the push below unable to throw.
        bool kept = false;
        if (context->signalSubscriptionNodes.size() < poolLimit) {
          TALOS_RT_TRY {
            context->signalSubscriptionNodes.reserve(poolLimit);
            kept = true;
          }
          TALOS_RT_CATCH_ALL {}
        }
        if (kept)
          context->signalSubscriptionNodes.push_back(
              context->signalSubscriptionBuckets.extract(bucket));
        else
          context->signalSubscriptionBuckets.erase(bucket);
      }
    }
    if (context->signalDiagnosticsEnabled &&
        context->signalDiagnostics.subscriptionsCurrent != 0)
      --context->signalDiagnostics.subscriptionsCurrent;
  }
  for (std::unique_ptr<SignalSubscription> &owned : subscriptions)
    if (owned && context->signalSubscriptionPool.size() < poolLimit) {
      TALOS_RT_TRY {
        context->signalSubscriptionPool.push_back(std::move(owned));
      }
      TALOS_RT_CATCH_ALL {}
    }
  subscriptions.clear();
}

/// Parking takes a bucket out of the static index only when a bounded scan
/// finds every entry parked. A larger bucket stays listed, which is only
/// slower: the walk passes over its disarmed entries.
constexpr size_t kParkedBucketScanLimit = 8;

void talos_rt_park_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  for (const std::unique_ptr<SignalSubscription> &owned : subscriptions)
    if (owned && !owned->parked) {
      owned->parked = true;
      --context->liveSignalSubscriptions;
    }
  auto onlyParked =
      [](const std::vector<SignalSubscriptionBucketEntry> &bucket) {
        return bucket.size() <= kParkedBucketScanLimit &&
               std::all_of(bucket.begin(), bucket.end(), [](const auto &entry) {
                 return !entry.subscription || entry.subscription->parked;
               });
      };
  for (const std::unique_ptr<SignalSubscription> &owned : subscriptions) {
    if (!owned)
      continue;
    for (const SignalSubscriptionBucketSlot &slot : owned->bucketSlots) {
      auto bucket = context->signalSubscriptionBuckets.find(slot.key);
      if (bucket != context->signalSubscriptionBuckets.end() &&
          onlyParked(bucket->second))
        talos_rt_unindex_static_signal_bucket(context, slot.key);
    }
  }
}

void talos_rt_unpark_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions) {
  for (const std::unique_ptr<SignalSubscription> &owned : subscriptions) {
    if (!owned || !owned->parked)
      continue;
    // List every bucket before the entry counts as unparked: indexing may
    // throw, and a parked entry may sit in an unlisted bucket.
    for (const SignalSubscriptionBucketSlot &slot : owned->bucketSlots) {
      auto bucket = context->signalSubscriptionBuckets.find(slot.key);
      if (bucket != context->signalSubscriptionBuckets.end())
        talos_rt_index_static_signal_bucket(context, slot.key, &bucket->second);
    }
    owned->parked = false;
    ++context->liveSignalSubscriptions;
  }
}

void talos_rt_signal_wait_begins_unlocked(talos_rt_context *context,
                                          const talos_rt_wait_record_v1 *wait) {
  if (!waitMayMissGeneratedNBA(context)) [[likely]]
    return;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  for (uint32_t index = 0; index != wait->count; ++index)
    if (entries[index].reserved != TALOS_RT_WAIT_WIDTH_MANAGED)
      talos_rt_await_nba_root_unlocked(context, entries[index].stable_id,
                                       entries[index].reserved);
}

bool talos_rt_register_signal_wait_unlocked(
    talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    std::unique_ptr<SignalWaitLatch> &latch, uint64_t waiterToken,
    bool designWaiter) {
  if (!context || !wait)
    return false;
  talos_rt_unregister_signal_wait_unlocked(context, subscriptions, waiterToken,
                                           designWaiter);
  if (latch) {
    latch->triggered = false;
    latch->affected = false;
    latch->monitorChange = MonitorChange::Unused;
    latch->armed = true;
    latch->disarmWhileRunning =
        (wait->flags & TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) != 0;
    latch->suppressOwnUpdates = false;
    latch->takesClientChanges = false;
    latch->parked = false;
    latch->conditionWidth = 0;
  }
  if (wait->kind != TALOS_RT_SUSPEND_CHANGE &&
      wait->kind != TALOS_RT_SUSPEND_EDGE)
    return true;
  talos_rt_signal_wait_begins_unlocked(context, wait);
  uint32_t behaviorFlags =
      wait->flags &
      ~(TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF |
        TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES | TALOS_RT_WAIT_CONDITION |
        TALOS_RT_WAIT_STATE_ONLY | TALOS_RT_WAIT_TAKE_READS |
        TALOS_RT_WAIT_TAKE_CLIENT_CHANGES |
        TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL |
        TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS);
  if (behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE) {
    if (waiterToken == 0 || wait->payload == 0 || wait->count == 0 ||
        wait->count > 128)
      return false;
    uint32_t conditionCount =
        static_cast<uint32_t>(__builtin_popcountll(wait->auxiliary));
    if (conditionCount >= wait->count)
      return false;
    uint32_t primaryCount = wait->count - conditionCount;
    if (primaryCount == 0 || primaryCount > 64 ||
        (primaryCount != 64 && (wait->auxiliary >> primaryCount) != 0))
      return false;
    uint64_t logicalToken =
        designWaiter ? waiterToken : kNativeLogicalProcessTag | waiterToken;
    const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
    TALOS_RT_TRY {
      if (!context->clockOccurrences)
        context->clockOccurrences =
            std::make_unique<ClockOccurrenceFeatureState>();
      ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
      ClockOccurrenceWaitState state;
      state.occurrenceSite = wait->payload;
      state.conditionMask = wait->auxiliary;
      state.conditions.resize(primaryCount);
      uint32_t conditionEntry = primaryCount;
      const auto *captures =
          reinterpret_cast<const talos_rt_computed_capture_v1 *>(entries +
                                                                 wait->count);
      uint64_t captureCursor = 0;
      for (uint32_t index = 0; index != primaryCount; ++index) {
        if ((wait->auxiliary & (uint64_t{1} << index)) == 0)
          continue;
        const talos_rt_wait_entry_v1 &condition = entries[conditionEntry++];
        ClockOccurrenceCondition &stored = state.conditions[index];
        bool observer = condition.edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
                        condition.edge <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST;
        stored.predicate =
            condition.edge == TALOS_RT_WAIT_EDGE_NONE
                ? static_cast<uint32_t>(TALOS_RT_WAIT_CONDITION_KNOWN_ONE)
            : observer ? TALOS_RT_WAIT_CONDITION_PREDICATE +
                             (condition.edge - TALOS_RT_WAIT_CONDITION_OBSERVER)
                       : condition.edge;
        if (observer) {
          if (condition.reserved > UINT64_MAX - captureCursor)
            return false;
          stored.observerCodeUnitID = condition.stable_id;
          stored.observerCaptures.assign(captures + captureCursor,
                                         captures + captureCursor +
                                             condition.reserved);
          captureCursor += condition.reserved;
        } else {
          stored.stableID = condition.stable_id;
          stored.width = condition.reserved;
        }
      }
      feature.waits.insert_or_assign(logicalToken, std::move(state));
      if (conditionCount != 0)
        ++feature.conditionalWaitCount;
      for (uint32_t index = 0; index != primaryCount; ++index)
        if (!appendClockOccurrenceSubscriptionUnlocked(
                context, logicalToken, entries[index].stable_id,
                entries[index].reserved, entries[index].edge, waiterToken,
                !designWaiter, static_cast<uint8_t>(index))) {
          talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                                   waiterToken, designWaiter);
          return false;
        }
      // Cohort subscriptions live in the feature-local index above, but a
      // null sentinel keeps the existing wait-exit ownership guard exact.
      // Ordinary actors retain their original vector layout and hot cleanup
      // branches; feature actors alone pay for this one pointer.
      subscriptions.emplace_back(nullptr);
      return true;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    }
    TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT; }
    talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                             waiterToken, designWaiter);
    return false;
  }
  const bool conditional = behaviorFlags == TALOS_RT_WAIT_EDGE_IFF;
  if (behaviorFlags != TALOS_RT_WAIT_FLAGS_NONE && !conditional)
    return true;
  bool suppressActiveSelf =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) != 0;
  TALOS_RT_TRY {
    if (!latch)
      latch = std::make_unique<SignalWaitLatch>();
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return false;
  }
  latch->disarmWhileRunning = suppressActiveSelf;
  latch->suppressOwnUpdates =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES) != 0;
  latch->takesClientChanges =
      (wait->flags & TALOS_RT_WAIT_TAKE_CLIENT_CHANGES) != 0;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  if (conditional && (wait->count != 2 || entries[1].reserved == 0)) {
    context->schedulerStatus = TALOS_RT_INVALID_FRAME;
    return false;
  }
  // The condition of an `iff` is no event: a change of it wakes nobody (IEEE
  // 1800-2023 9.4.2.3).
  const uint32_t events = conditional ? 1 : wait->count;
  TALOS_RT_TRY {
    subscriptions.reserve(wait->count);
    // Consume one collection per wait, even when several entries or the
    // members of a watch group need subscriptions (4.9.2, 15.5.3).
    bool takeReads =
        (wait->flags & TALOS_RT_WAIT_TAKE_READS) && context->readFrame;
    for (uint32_t index = 0; index != events; ++index) {
      if (entries[index].reserved == TALOS_RT_WAIT_WIDTH_MANAGED) {
        auto append = [&](uint64_t token) {
          return appendManagedSubscriptionUnlocked(
              context, token,
              designWaiter ? SignalSubscription::DesignManagedWait
                           : SignalSubscription::NativeManagedWait,
              waiterToken, suppressActiveSelf, latch.get(), subscriptions);
        };
        uint64_t token = entries[index].stable_id;
        bool ok = entries[index].edge == TALOS_RT_WAIT_EDGE_CHANGE;
        if (takeReads) {
          for (uint64_t member : context->readFrame->take())
            if (member != token && ok)
              ok = append(member);
          takeReads = false;
        }
        if (!ok || !append(token)) {
          talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                                   waiterToken, designWaiter);
          return false;
        }
        continue;
      }
      // A dynamic selection can be temporarily invalid while another entry
      // in the same implicit event expression (for example, its index)
      // remains watchable.  Preserve the positional slot so resuspension can
      // compare the wait exactly, but do not try to subscribe the sentinel.
      if (entries[index].stable_id == UINT64_MAX) {
        subscriptions.emplace_back(nullptr);
        continue;
      }
      if (!appendSignalSubscriptionUnlocked(
              context, entries[index].stable_id, entries[index].reserved,
              entries[index].edge,
              designWaiter ? SignalSubscription::DesignDirectWait
                           : SignalSubscription::NativeDirectWait,
              waiterToken, suppressActiveSelf, latch.get(), subscriptions)) {
        talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                                 waiterToken, designWaiter);
        return false;
      }
    }
    if (conditional) {
      // The subscriptions become conditional with their latch, so a wait that
      // is given up above has none to take back.
      for (const auto &subscription : subscriptions)
        context->conditionalSignalSubscriptions += subscription != nullptr;
      latch->conditionID = entries[1].stable_id;
      latch->conditionWidth = entries[1].reserved;
      subscriptions.emplace_back(nullptr);
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT; }
  talos_rt_unregister_signal_wait_unlocked(context, subscriptions, waiterToken,
                                           designWaiter);
  return false;
}

bool talos_rt_same_clock_occurrence_wait_unlocked(
    const talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    uint64_t waiterToken, bool designWaiter) {
  if (!context || !context->clockOccurrences || !wait || waiterToken == 0)
    return false;
  if ((wait->kind != TALOS_RT_SUSPEND_CHANGE &&
       wait->kind != TALOS_RT_SUSPEND_EDGE) ||
      !talos_rt_is_clock_occurrence_wait_flags(wait->flags) ||
      wait->payload == 0 || wait->count == 0 || wait->count > 128)
    return false;
  uint32_t conditionCount =
      static_cast<uint32_t>(__builtin_popcountll(wait->auxiliary));
  if (conditionCount >= wait->count)
    return false;
  uint32_t primaryCount = wait->count - conditionCount;
  if (primaryCount == 0 || primaryCount > 64 ||
      (primaryCount != 64 && (wait->auxiliary >> primaryCount) != 0))
    return false;
  uint64_t logicalToken =
      designWaiter ? waiterToken : kNativeLogicalProcessTag | waiterToken;
  const ClockOccurrenceFeatureState &feature = *context->clockOccurrences;
  auto state = feature.waits.find(logicalToken);
  auto subscriptions = feature.subscriptions.find(logicalToken);
  if (state == feature.waits.end() ||
      subscriptions == feature.subscriptions.end() ||
      state->second.occurrenceSite != wait->payload ||
      state->second.conditionMask != wait->auxiliary ||
      state->second.conditions.size() != primaryCount ||
      subscriptions->second.size() != primaryCount)
    return false;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  const auto *captures = reinterpret_cast<const talos_rt_computed_capture_v1 *>(
      entries + wait->count);
  uint64_t captureCursor = 0;
  uint32_t conditionEntry = primaryCount;
  for (uint32_t index = 0; index != primaryCount; ++index) {
    const ClockOccurrenceSubscription *subscription =
        subscriptions->second[index].get();
    if (!subscription || subscription->stableID != entries[index].stable_id ||
        subscription->bitWidth != entries[index].reserved ||
        subscription->edge != entries[index].edge ||
        subscription->occurrenceBit != index ||
        subscription->native == designWaiter)
      return false;
    ClockOccurrenceCondition expected;
    uint32_t expectedCaptureCount = 0;
    if ((wait->auxiliary & (uint64_t{1} << index)) != 0) {
      const talos_rt_wait_entry_v1 &entry = entries[conditionEntry];
      bool observer = entry.edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
                      entry.edge <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST;
      expected.predicate =
          entry.edge == TALOS_RT_WAIT_EDGE_NONE
              ? static_cast<uint32_t>(TALOS_RT_WAIT_CONDITION_KNOWN_ONE)
          : observer ? TALOS_RT_WAIT_CONDITION_PREDICATE +
                           (entry.edge - TALOS_RT_WAIT_CONDITION_OBSERVER)
                     : entry.edge;
      if (observer) {
        expected.observerCodeUnitID = entry.stable_id;
        expectedCaptureCount = entry.reserved;
      } else {
        expected.stableID = entry.stable_id;
        expected.width = entry.reserved;
      }
      ++conditionEntry;
    }
    const ClockOccurrenceCondition &actual = state->second.conditions[index];
    if (actual.stableID != expected.stableID ||
        actual.width != expected.width ||
        actual.predicate != expected.predicate ||
        actual.observerCodeUnitID != expected.observerCodeUnitID ||
        (actual.isObserver() &&
         actual.observerCaptures.size() != expectedCaptureCount))
      return false;
    if (!actual.isObserver())
      continue;
    if (expectedCaptureCount > UINT64_MAX - captureCursor)
      return false;
    for (uint32_t capture = 0; capture != expectedCaptureCount; ++capture) {
      const talos_rt_computed_capture_v1 &expectedCapture =
          captures[captureCursor + capture];
      const talos_rt_computed_capture_v1 &actualCapture =
          actual.observerCaptures[capture];
      if (actualCapture.stable_id != expectedCapture.stable_id ||
          actualCapture.payload0 != expectedCapture.payload0 ||
          actualCapture.payload1 != expectedCapture.payload1 ||
          actualCapture.payload2 != expectedCapture.payload2)
        return false;
    }
    captureCursor += expectedCaptureCount;
  }
  return conditionEntry == wait->count;
}

bool talos_rt_notify_managed_waiters_unlocked(talos_rt_context *context,
                                              uint64_t token, bool urgent) {
  if (!context || token == 0)
    return context != nullptr;
  auto found = context->managedWatchWaiters.find(token);
  if (found == context->managedWatchWaiters.end())
    return true;
  const bool clientRuns = talos_rt_client_runs_unlocked(context);
  for (SignalSubscription *subscription : found->second) {
    if (!subscription || !subscription->latch || subscription->latch->triggered)
      continue;
    const bool ofClient =
        clientRuns && talos_rt_takes_client_change(subscription->latch);
    if (!subscription->latch->armed && !ofClient)
      continue;
    if ((subscription->suppressActiveSelf ||
         subscription->latch->suppressOwnUpdates) &&
        subscription->waiterToken != 0) {
      uint64_t logicalToken =
          subscription->target == SignalSubscription::NativeManagedWait
              ? kNativeLogicalProcessTag | subscription->waiterToken
              : subscription->waiterToken;
      if ((subscription->suppressActiveSelf && !ofClient &&
           context->activeLogicalProcessToken == logicalToken) ||
          (subscription->latch->suppressOwnUpdates &&
           talos_rt_is_own_suppressed_update_unlocked(context, logicalToken)))
        continue;
    }
    if (subscription->conditional() &&
        !talos_rt_iff_condition_true_unlocked(context, *subscription->latch))
      continue;
    // The initial wait precedes the claim, so check ownership here.
    // An explicit event control must never resume on expiration (15.5.3).
    if (urgent) {
      uint64_t id = subscription->waiterToken;
      if (subscription->target == SignalSubscription::NativeManagedWait) {
        if (auto *process = findScheduledProcess(context, id);
            process && process->suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
          if (ownsOverride(context, kNativeLogicalProcessTag | id) &&
              !talos_rt_wake_direct_native_computed_waiter_unlocked(
                  context, id, *subscription->latch))
            return false;
          continue;
        }
      } else if (auto *task = findDesignTask(context, id);
                 task && task->suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
        if (ownsOverride(context, id) &&
            !talos_rt_wake_direct_design_computed_waiter_unlocked(
                context, id, *subscription->latch))
          return false;
        continue;
      }
    }
    subscription->latch->triggered = true;
    TALOS_RT_TRY {
      if (subscription->target == SignalSubscription::NativeManagedWait) {
        if (urgent) {
          if (ScheduledProcess *process =
                  findScheduledProcess(context, subscription->waiterToken);
              process && !process->explicitlySuspended &&
              process->homeRegion == TALOS_RT_REGION_ACTIVE)
            process->urgent = true;
        }
        context->nativePollCandidates.insert(subscription->waiterToken);
      } else {
        if (urgent) {
          auto indexed = context->scheduledDesignTaskIndices.find(
              subscription->waiterToken);
          if (indexed != context->scheduledDesignTaskIndices.end() &&
              indexed->second < context->scheduledDesignTasks.size()) {
            ScheduledDesignTask &task =
                context->scheduledDesignTasks[indexed->second];
            if (!task.terminated && !task.explicitlySuspended &&
                task.homeRegion == TALOS_RT_REGION_ACTIVE)
              task.urgent = true;
          }
        }
        context->designPollCandidates.insert(subscription->waiterToken);
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
      return false;
    }
    if (++context->schedulerSelectionGeneration == 0)
      context->schedulerSelectionGeneration = 1;
  }
  return true;
}

bool talos_rt_register_computed_signal_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 *wait,
    uint64_t waiterToken, bool designWaiter,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    std::unique_ptr<SignalWaitLatch> &latch,
    std::vector<std::vector<uint64_t>> &extraReads) {
  if (!context || !wait || waiterToken == 0)
    return false;
  // IEEE 1800-2023 21.2.3, 21.3.2: from here on a $monitor or $fmonitor
  // resumes only when the value of an argument changed.
  const uint64_t logicalWaiter =
      designWaiter ? waiterToken
                   : TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | waiterToken;
  const talos_rt_execution_descriptor_v1 *execution = context->execution;
  if (!designWaiter) {
    ScheduledProcess *process = findScheduledProcess(context, waiterToken);
    execution = process && process->instance && process->instance->descriptor
                    ? process->instance->descriptor->execution
                    : nullptr;
  }
  context->waitersEvaluateObservers |= testsConditionWhenRun(execution, *wait);
  if (!resolveArgumentRefDependenciesUnlocked(context, execution, wait)) {
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
    return false;
  }
  ScheduledProcess *indexed =
      designWaiter ? nullptr : findScheduledProcess(context, waiterToken);
  if (indexed &&
      !talos_rt_index_native_observer_wait_unlocked(context, *indexed, *wait))
    return false;
  // IEEE 1800-2023 9.4.2: the waiter watches what the subroutines read that
  // the expressions it evaluated before waiting call.
  if (!armComputedWaitReads(context, *wait, extraReads, indexed))
    return false;
  talos_rt_unregister_signal_wait_unlocked(context, subscriptions, waiterToken,
                                           designWaiter);
  // A monitor compares its arguments at the end of the time slot.
  const MonitorWaitKind monitorWait = talos_rt_begin_monitor_wait_unlocked(
      context, *wait, logicalWaiter, extraReads);
  if (monitorWait != MonitorWaitKind::None) {
    ScheduledDesignTask *task =
        designWaiter ? findDesignTask(context, waiterToken) : nullptr;
    if (indexed)
      indexed->postponedObserverWait = true;
    else if (task)
      task->postponedObserverWait = true;
    if (monitorWait == MonitorWaitKind::Watched) {
      // Keeps every suspend, resume and termination path unregistering it.
      if (indexed)
        indexed->computedObserverWaitRegistered = true;
      else if (task)
        task->computedObserverWaitRegistered = true;
      return true;
    }
  }
  if (context->schedulerStatus != TALOS_RT_OK)
    return false;
  // A computed waiter is outside the exact generated fanout inventory. It can
  // be installed dynamically after AOT startup selected its guarded fast
  // path, so invalidate that cached proof before registering dependencies.
  if (context->nativeSchedulePlan &&
      context->nativeSchedulePlan->specialization_fast)
    *context->nativeSchedulePlan->specialization_fast = 0;
  context->nativeScheduleGuardedFanoutActive = false;
  TALOS_RT_TRY {
    if (!latch)
      latch = std::make_unique<SignalWaitLatch>();
    latch->triggered = false;
    latch->affected = false;
    // A change since the evaluation that a monitor displayed stays noted.
    if (monitorWait != MonitorWaitKind::Subscribed)
      latch->monitorChange = MonitorChange::Unused;
    else
      latch->monitorChange =
          std::max(latch->monitorChange, MonitorChange::None);
    latch->armed = true;
    latch->disarmWhileRunning =
        (wait->flags & TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) != 0;
    latch->suppressOwnUpdates =
        (wait->flags & TALOS_RT_COMPUTED_WAIT_SUPPRESS_OWN_UPDATES) != 0;
    latch->parked = false;
    latch->conditionWidth = 0;
    const auto *dependencies =
        reinterpret_cast<const talos_rt_computed_dependency_v1 *>(
            reinterpret_cast<const uint8_t *>(wait) +
            wait->dependencies_offset);
    // A ref argument can put a procedural continuous assignment on a
    // computed wait. The state of a triggered event must still expire
    // at the next time step, as in a direct wait (4.9.2, 15.5.3).
    auto watchExpiry = [&](uint64_t token) {
      auto event = context->eventWatchTokenEvents.find(token);
      if (event == context->eventWatchTokenEvents.end())
        return true;
      auto found = context->events.find(event->second);
      if (found == context->events.end() || !found->second.generation ||
          found->second.lastTriggeredTime != context->schedulerTime)
        return true;
      return appendManagedSubscriptionUnlocked(
          context, token,
          designWaiter ? SignalSubscription::DesignManagedWait
                       : SignalSubscription::NativeManagedWait,
          waiterToken, false, latch.get(), subscriptions);
    };
    auto rollback = [&] {
      talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                               waiterToken, designWaiter);
      return false;
    };
    for (const auto &reads : extraReads)
      for (uint64_t token : reads)
        if (!watchExpiry(token))
          return rollback();
    subscriptions.reserve(wait->dependency_count);
    for (uint32_t index = 0; index != wait->dependency_count; ++index) {
      const talos_rt_computed_dependency_v1 &dependency = dependencies[index];
      if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
          !watchExpiry(dependency.stable_id))
        return rollback();
      if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT &&
          dependency.stable_id == TALOS_RT_STABLE_HANDLE_PREPONED_EVENT)
        context->preponedSlotHooks |= kPreponedObserverSlotHook;
      const bool isDirectSignal =
          dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL ||
          dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL_TO_BITS;
      if ((dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL &&
           !isDirectSignal) ||
          dependency.stable_id == UINT64_MAX)
        continue;
      if (waitMayMissGeneratedNBA(context)) [[unlikely]]
        talos_rt_await_nba_root_unlocked(context, dependency.stable_id,
                                         dependency.width);
      uint32_t edge =
          dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL
              ? TALOS_RT_WAIT_EDGE_CHANGE
          : dependency.kind ==
                  TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL_TO_BITS
              ? TALOS_RT_WAIT_CHANGE_TO_BITS
              : TALOS_RT_WAIT_EDGE_NONE;
      if (!appendSignalSubscriptionUnlocked(
              context, dependency.stable_id, dependency.width, edge,
              designWaiter ? SignalSubscription::DesignComputedWait
                           : SignalSubscription::NativeComputedWait,
              waiterToken, false, latch.get(), subscriptions)) {
        talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                                 waiterToken, designWaiter);
        return false;
      }
    }
    bool *computedRegistered = nullptr;
    if (designWaiter) {
      if (context->activeDesignTaskID == waiterToken &&
          context->activeDesignTask)
        computedRegistered =
            &context->activeDesignTask->computedObserverWaitRegistered;
      else {
        auto indexed = context->scheduledDesignTaskIndices.find(waiterToken);
        if (indexed != context->scheduledDesignTaskIndices.end() &&
            indexed->second < context->scheduledDesignTasks.size())
          computedRegistered = &context->scheduledDesignTasks[indexed->second]
                                    .computedObserverWaitRegistered;
      }
    } else if (ScheduledProcess *process =
                   findScheduledProcess(context, waiterToken)) {
      computedRegistered = &process->computedObserverWaitRegistered;
    }
    if (computedRegistered && !*computedRegistered) {
      if (context->activeComputedObserverWaiterCount == UINT64_MAX) {
        context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
        talos_rt_unregister_signal_wait_unlocked(context, subscriptions,
                                                 waiterToken, designWaiter);
        return false;
      }
      *computedRegistered = true;
      ++context->activeComputedObserverWaiterCount;
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT; }
  talos_rt_unregister_signal_wait_unlocked(context, subscriptions, waiterToken,
                                           designWaiter);
  return false;
}

bool talos_rt_read_signal_bit_unlocked(const talos_rt_context *context,
                                       uint64_t handle, uint64_t bitIndex,
                                       bool &value, bool &unknown) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) || decoded.offset < 0 ||
      bitIndex > uint64_t{INT64_MAX} ||
      static_cast<uint64_t>(decoded.offset) + bitIndex <
          static_cast<uint64_t>(decoded.offset))
    return false;
  uint64_t relative = static_cast<uint64_t>(decoded.offset) + bitIndex;
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC) {
    auto found = context->nativeAutomaticStates.find(decoded.id);
    if (found == context->nativeAutomaticStates.end() ||
        relative >= found->second.bitWidth)
      return false;
    value = !found->second.value.empty() &&
            ((found->second.value[relative / 8] >> (relative % 8)) & 1) != 0;
    unknown =
        !found->second.unknown.empty() &&
        ((found->second.unknown[relative / 8] >> (relative % 8)) & 1) != 0;
    return true;
  }
  uint64_t absolute = relative;
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    auto found = context->nativeStaticStates.find(decoded.id);
    if (found == context->nativeStaticStates.end() ||
        relative >= found->second.bitWidth)
      return false;
    absolute = found->second.bitOffset + relative;
  } else if (decoded.kind != TALOS_RT_STABLE_HANDLE_GLOBAL) {
    return false;
  }
  if (absolute >= context->stateValue.size() * uint64_t{64} ||
      absolute >= context->stateUnknown.size() * uint64_t{64})
    return false;
  uint64_t mask = uint64_t{1} << (absolute % 64);
  value = (context->stateValue[absolute / 64] & mask) != 0;
  unknown = (context->stateUnknown[absolute / 64] & mask) != 0;
  return true;
}

bool talos_rt_iff_condition_true_unlocked(const talos_rt_context *context,
                                          const SignalWaitLatch &latch) {
  for (uint64_t index = 0; index != latch.conditionWidth; ++index) {
    bool value = false;
    bool unknown = false;
    if (!talos_rt_read_signal_bit_unlocked(context, latch.conditionID, index,
                                           value, unknown))
      return false;
    if (value && !unknown)
      return true;
  }
  return false;
}

bool talos_rt_append_signal_event_unlocked(talos_rt_context *context,
                                           uint64_t bitOffset, bool oldValue,
                                           bool oldUnknown, bool newValue,
                                           bool newUnknown) {
  return talos_rt_append_signal_event_unlocked(
      context, bitOffset, oldValue, oldUnknown, newValue, newUnknown, true);
}

bool talos_rt_append_signal_event_unlocked(talos_rt_context *context,
                                           uint64_t bitOffset, bool oldValue,
                                           bool oldUnknown, bool newValue,
                                           bool newUnknown,
                                           bool evaluateComputedObservers) {
  if (!context)
    return false;
  uint32_t edges = transitionEdges(oldValue, oldUnknown, newValue, newUnknown);
  if (edges == 0)
    return true;
  uint64_t sequence = 0;
  if (context->nativeSchedulePlan && canUseStaticAOTFanout(context)) {
    // The AOT publisher consumes packed byte planes. A scalar transition is
    // represented by one byte per plane, with bit zero populated.
    const uint8_t changedBits = 1;
    const uint8_t posedgeBits = (edges & TALOS_RT_SIGNAL_POSEDGE) != 0 ? 1 : 0;
    const uint8_t negedgeBits = (edges & TALOS_RT_SIGNAL_NEGEDGE) != 0 ? 1 : 0;
    const uint8_t oldValueBits = oldValue ? 1 : 0;
    const uint8_t oldUnknownBits = oldUnknown ? 1 : 0;
    const uint8_t newValueBits = newValue ? 1 : 0;
    const uint8_t newUnknownBits = newUnknown ? 1 : 0;
    if (!talos_rt_publish_signal_transition_batch_unlocked(
            context, bitOffset, 1, &changedBits, &posedgeBits, &negedgeBits, 0,
            &sequence, &oldValueBits, &oldUnknownBits, &newValueBits,
            &newUnknownBits))
      return false;
  } else {
    const uint8_t changedBits = 1;
    const uint8_t newValueBits = newValue ? 1 : 0;
    const uint8_t newUnknownBits = newUnknown ? 1 : 0;
    if (context->coverage)
      talos_rt_coverage_record_transition_unlocked(
          context, bitOffset, 1, &changedBits, &newValueBits, &newUnknownBits);
    if (context->saif)
      talos_rt_saif_record_transition_unlocked(
          context, bitOffset, 1, &changedBits, &newValueBits, &newUnknownBits);
    if ((oldValue && !oldUnknown) != (newValue && !newUnknown))
      edges |= kSignalBitsChanged;
    if (!talos_rt_publish_signal_occurrence_unlocked(context, bitOffset, 1,
                                                     edges, &sequence))
      return false;
  }
  if (talos_rt_keeps_signal_snapshots(context))
    context->signalValueSnapshots[bitOffset] = {sequence, newValue, newUnknown};
  if (evaluateComputedObservers &&
      !talos_rt_notify_observer_signal_unlocked(context, bitOffset, 1))
    return false;
  return true;
}
