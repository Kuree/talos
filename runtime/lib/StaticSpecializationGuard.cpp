//===- StaticSpecializationGuard.cpp - Shared cold VPI root scans --------===//
#include "StaticSpecializationGuard.h"
#include "ProcessContext.h"

#include <algorithm>

namespace {

// A root's bit is clear only where the scalar guard grants it with a live
// plan and no diagnostic count to record (the guard's other branch serves
// generic fragments without a plan).
bool stateRootSlow(talos_rt_context *context, uint32_t root) {
  return !context->nativeSchedulePlan || context->signalDiagnosticsEnabled ||
         !staticSpecializationRootGuard(context, UINT32_MAX, root,
                                        TALOS_RT_STATIC_ROOT_READ);
}

} // namespace

void refreshStateSlowRootUnlocked(talos_rt_context *context, uint32_t root) {
  if (!context || !context->nativeStateSlowRoots ||
      root / 64 >= context->nativeStateSlowRootWords)
    return;
  uint64_t bit = uint64_t{1} << (root % 64);
  uint64_t &word = context->nativeStateSlowRoots[root / 64];
  word = stateRootSlow(context, root) ? word | bit : word & ~bit;
}

void refreshStateSlowRootsUnlocked(talos_rt_context *context) {
  if (!context || !context->nativeStateSlowRoots)
    return;
  for (uint64_t root = 0;
       root != uint64_t{64} * context->nativeStateSlowRootWords; ++root)
    refreshStateSlowRootUnlocked(context, static_cast<uint32_t>(root));
}

void releaseStateSlowRootsUnlocked(talos_rt_context *context) {
  if (!context || !context->nativeStateSlowRoots)
    return;
  std::fill(context->nativeStateSlowRoots,
            context->nativeStateSlowRoots + context->nativeStateSlowRootWords,
            UINT64_MAX);
  context->nativeStateSlowRoots = nullptr;
  context->nativeStateSlowRootWords = 0;
}

extern "C" talos_rt_status
talos_rt_v1_native_state_bind_slow_roots(talos_rt_context *context,
                                         uint64_t *words, uint32_t word_count) {
  if (!context || !words || !word_count)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  if (!context->nativeSchedulePlan || context->nativeStateSlowRoots)
    return TALOS_RT_INVALID_LIFECYCLE;
  context->nativeStateSlowRoots = words;
  context->nativeStateSlowRootWords = word_count;
  refreshStateSlowRootsUnlocked(context);
  return TALOS_RT_OK;
}

extern "C" TALOS_RT_FEATURE_HELPER __attribute__((noinline)) uint32_t
talos_rt_v1_static_specialization_guard_roots(talos_rt_context *context,
                                              const uint32_t *roots,
                                              uint64_t count) {
  if (!count)
    return 1;
  if (!context || !roots)
    return 0;
  // With a live plan and no watched, dirty or deoptimized state, the query
  // below grants each root that names a registered static state: no VPI
  // client watches a writer, and a pending put, force or release (38.34,
  // 10.6.2) would have marked its root dirty. Checking registration alone
  // keeps the guard's answer and costs one dense table load per root.
  if (context->nativeSchedulePlan && !context->observedWriters &&
      !context->nativeScheduleDeoptimized &&
      !context->nativeScheduleDirtyRootsPresent &&
      !context->signalDiagnosticsEnabled) {
    const auto &index = context->nativeScheduleStaticStateIndex;
    for (uint64_t i = 0; i != count; ++i) {
      uint32_t root = roots[i];
      if (root == 0)
        return 0;
      if (root < index.size() && index[root].bitWidth != 0)
        continue;
      if (!findNativeStaticState(context, root))
        return 0;
    }
    return 1;
  }
  uint32_t allowed = 1;
  // LRM 38.34/10.6.2: retain each dependency's exact dirty/override query.
  // Inlining the existing scalar implementation removes repeated ABI and
  // constant-argument checks, while all diagnostic visits remain observable.
  for (uint64_t index = 0; index != count; ++index)
    allowed &= staticSpecializationRootGuard(context, UINT32_MAX, roots[index],
                                             TALOS_RT_STATIC_ROOT_READ |
                                                 TALOS_RT_STATIC_ROOT_WRITE);
  return allowed;
}

extern "C" TALOS_RT_FEATURE_HELPER __attribute__((noinline)) uint32_t
talos_rt_v1_observed_writer_guard(talos_rt_context *context,
                                  const uint32_t *actors, uint64_t count) {
  if (!context || (count && !actors) || context->nativeScheduleDeoptimized ||
      !context->nativeScheduleTransientDirtyRoots.empty() ||
      context->overridesActive())
    return 0;
  auto *observed = context->observedWriters.get();
  if (!observed)
    return !context->nativeScheduleDirtyRootsPresent;
  if (!context->nativeSchedulePersistentDirtyRoots.empty())
    return 0;
  // The compiler emits a sorted set of writer slots for each owner/group.
  // For a single subscribed writer compare the slot directly. A group
  // disjoint from it costs two bounds checks independent of its width.
  if (count) {
    uint32_t last = actors[count - 1];
    if (last >= observed->actorUsers.size())
      return 0;
    if (observed->activeActorCount == 1) {
      uint32_t slot = observed->activeActorXor;
      if (actors[0] <= slot && slot <= last &&
          (count == 1 || std::binary_search(actors, actors + count, slot)))
        return 0;
    } else if (observed->activeActorCount) {
      for (uint64_t i = 0; i != count; ++i)
        if (observed->actorUsers[actors[i]])
          return 0;
    }
  }
  if (context->signalDiagnosticsReport)
    ++observed->nativeOwnerChecks;
  return 1;
}

extern "C" TALOS_RT_FEATURE_HELPER uint32_t
talos_rt_v1_observed_writer_guard_cached(talos_rt_context *context,
                                         const uint32_t *actors, uint64_t count,
                                         uint64_t *cacheEntry,
                                         uint64_t *epoch) {
  uint32_t allowed = talos_rt_v1_observed_writer_guard(context, actors, count);
  if (allowed && cacheEntry && epoch && *epoch && *epoch != UINT64_MAX &&
      context->nativeScopedWrite && context->observedWriters &&
      context->execution && context->nativeSchedulePlan &&
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS) &&
      !context->vpiObservationDemand &&
      !context->nativeScheduleDirtyRootsPresent) {
    auto &observed = *context->observedWriters;
    if (observed.modelGuardEpoch != epoch) {
      observed.revokeOwnerGuard();
      observed.modelGuardEpoch = epoch;
    }
    *cacheEntry = *epoch;
  }
  return allowed;
}
