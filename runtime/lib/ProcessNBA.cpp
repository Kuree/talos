//===- ProcessNBA.cpp - Non-blocking assignment staging and commit -------===//
//
// Staging and commit of non-blocking assignments: the generic scheduled-NBA
// queues, the packed/wide static NBA fast paths, the generated 256-bit
// accumulators (including their AVX2 kernels), and the inline barrier commit
// used by native AOT plans.  Split out of Process.cpp.
//
//===----------------------------------------------------------------------===//

#include "DesignBytecodeNets.h"
#include "OwnerRevocation.h"
#include "ProcessAllocation.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "WakeupCheck.h"
#include "talos/Runtime/ClockKernelReadySet.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/StrengthResolution.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <tuple>
#include <type_traits>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

using namespace talos::process;
using namespace talos::runtime;

std::optional<uint64_t>
countGeneratedNBAStages(const GeneratedNBAStorage &generated) {
  uint64_t writtenLanes = 0;
  for (uint64_t mask : generated.write_mask)
    for (unsigned shift : {0u, 32u}) {
      uint32_t lane = static_cast<uint32_t>(mask >> shift);
      if (lane == 0)
        continue;
      if (lane != UINT32_MAX)
        return std::nullopt;
      ++writtenLanes;
    }
  if (writtenLanes == 0)
    return std::nullopt;
  return writtenLanes;
}

bool hasGeneratedNBAStages(const GeneratedNBAStorage &generated) {
  return generated.valid != 0;
}

// Whether the generated accumulator of a root holds a write that has not taken
// place. Generated code commits the roots whose bits are written at every
// site by their dirty bit alone and leaves the mask and validity that some of
// its stages keep (evalCompactNBAMetadata). Both stay set after the update
// then, which must not be made a second time (IEEE 1800-2023 4.6(b), 10.4.2).
bool generatedNBAStagePending(const talos_rt_context *context,
                              uint32_t rootIndex) {
  GeneratedNBAStorage generated(
      context->nativeScheduleNBARoots[rootIndex].generated_accumulator,
      context->twoState());
  if (!generated || !hasGeneratedNBAStages(*generated))
    return false;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  uint32_t word = rootIndex / 64;
  if (!plan || !plan->nba_dirty_roots || word >= plan->nba_dirty_word_count)
    return true;
  return plan->nba_dirty_roots[word] >> (rootIndex % 64) & 1;
}

static const talos_rt_generated_nba_slot *
wholeChangeBank(const talos_rt_static_nba_root &root) {
  return root.generated_slot_count == 1 && (root.generated_slots[0].bit_width &
                                            TALOS_RT_NBA_SLOT_WHOLE_CHANGE)
             ? root.generated_slots
             : nullptr;
}

bool hasGeneratedNBASlots(const talos_rt_static_nba_root &root) {
  for (uint64_t index = 0; index != root.generated_slot_count; ++index)
    if (*root.generated_slots[index].valid)
      return true;
  return false;
}

// The source index may select a partially overlapping range. Clip before
// shifting, including INT64_MIN, so an invalid selection never touches state.
template <typename Consume>
static talos_rt_status
consumeGeneratedNBASlots(const talos_rt_static_nba_root &root, Consume consume,
                         bool clearValidity = true) {
  for (uint64_t index = 0; index != root.generated_slot_count; ++index) {
    const auto &slot = root.generated_slots[index];
    if (!*slot.valid)
      continue;
    int64_t requested = *slot.offset;
    uint64_t source = requested < 0 ? uint64_t{0} - uint64_t(requested) : 0;
    uint64_t destination = requested < 0 ? 0 : uint64_t(requested);
    if (source < slot.bit_width && destination < root.bit_width) {
      uint64_t width =
          std::min(slot.bit_width - source, root.bit_width - destination);
      talos_rt_status status = consume(
          destination, width, (*slot.value >> source) & packedWidthMask(width),
          ((slot.unknown ? *slot.unknown : 0) >> source) &
              packedWidthMask(width),
          slot);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (clearValidity)
      *slot.valid = 0;
  }
  return TALOS_RT_OK;
}

// Binds a root accumulator to the planes of a stage, or rejects a stage aimed
// at other planes or another region. Every stage merges its unknown bits into
// the accumulator; the unknown plane only says whether the barrier stores
// them. Known-only stages bind none (wide generated roots, two-state callers),
// so a four-state stage of the same root in the same step adds the plane and a
// later known-only stage keeps it (IEEE 1800-2023 4.9.4, 10.4.2).
static bool bindStaticNBAPlanes(StaticNBAAccumulator &accumulator,
                                uint8_t *valuePlane, uint8_t *unknownPlane,
                                uint64_t planeBitCount, uint32_t execRegion) {
  if (accumulator.valid &&
      (accumulator.valuePlane != valuePlane ||
       accumulator.planeBitCount != planeBitCount ||
       accumulator.execRegion != execRegion ||
       (accumulator.unknownPlane && unknownPlane &&
        accumulator.unknownPlane != unknownPlane)))
    return false;
  accumulator.valuePlane = valuePlane;
  if (!accumulator.valid || unknownPlane)
    accumulator.unknownPlane = unknownPlane;
  accumulator.planeBitCount = planeBitCount;
  accumulator.execRegion = execRegion;
  return true;
}

// Record staged bits that a new write replaces with a different value before
// merging it. `mask`, `value` and `unknown` are positioned within `word`.
static void recordStaticNBATransient(StaticNBAAccumulator &accumulator,
                                     size_t word, uint64_t mask, uint64_t value,
                                     uint64_t unknown) {
  if (word >= accumulator.transient.size())
    return;
  accumulator.transient[word] |= accumulator.writeMask[word] & mask &
                                 ((accumulator.value[word] ^ value) |
                                  (accumulator.unknown[word] ^ unknown));
}

uint32_t nextDueNativeNBABarrierRegionUnlocked(const talos_rt_context *context,
                                               bool includeGenerated) {
  uint32_t region = UINT32_MAX;
  const auto *plan = context->nativeSchedulePlan;
  // A runtime-only schedule has no ordered captures or dirty pages.
  // As in the scan below, only pending accumulators can contribute.
  if (!plan && !context->staticNBAAccumulatorsPending &&
      !context->nativeScheduleHasGeneratedNBAAccumulators)
    return region;
  if (includeGenerated && plan && plan->nba_ordered_count &&
      *plan->nba_ordered_count != 0 &&
      schedulerRegionEligible(context, TALOS_RT_REGION_NBA))
    region = std::min(region, uint32_t{TALOS_RT_REGION_NBA});
  // With one summary word an empty page rules out every staged root.
  // An ordered capture above can still require the NBA barrier (4.4.2.4).
  if (plan && plan->nba_dirty_roots && plan->nba_dirty_summary &&
      plan->nba_dirty_summary_word_count == 1 && !*plan->nba_dirty_summary)
    return region;
  // IEEE 1800-2023 4.4.2.4, 4.4.2.8, 4.5: static accumulators commit
  // only in NBA or Re-NBA. Once the earliest eligible region is found,
  // scanning the rest of a generated batch cannot change the barrier.
  const uint32_t earliest = nativeNBABarrierLowerBound(context);
  auto inspectRoot = [&](uint32_t root) {
    if (root < context->staticNBAAccumulators.size()) {
      const StaticNBAAccumulator &accumulator =
          context->staticNBAAccumulators[root];
      if (accumulator.valid &&
          schedulerRegionEligible(context, accumulator.execRegion))
        region = std::min(region, accumulator.execRegion);
    }
    if (includeGenerated &&
        context->nativeScheduleHasGeneratedNBAAccumulators &&
        root < context->nativeScheduleNBARootCount) {
      if (hasGeneratedNBASlots(context->nativeScheduleNBARoots[root]) &&
          schedulerRegionEligible(context, TALOS_RT_REGION_NBA))
        region = std::min(region, uint32_t{TALOS_RT_REGION_NBA});
      GeneratedNBAStorage generated(
          context->nativeScheduleNBARoots[root].generated_accumulator,
          context->twoState());
      if (generated && hasGeneratedNBAStages(*generated) &&
          schedulerRegionEligible(context, generated->exec_region))
        region = std::min(region, uint32_t(generated->exec_region));
    }
  };
  if (plan && plan->nba_dirty_roots && plan->nba_dirty_summary) {
    // Both runtime staging and generated staging maintain this hierarchy.
    // A consumed fixed-site payload may retain valid/mask fields; only its
    // dirty bit makes it pending (IEEE 1800-2023 10.4.2). Traverse nonempty
    // pages rather than scanning all roots at every executor boundary.
    for (uint32_t page = 0; page < plan->nba_dirty_summary_word_count; ++page) {
      uint64_t summary = plan->nba_dirty_summary[page];
      while (summary != 0) {
        uint32_t bit = static_cast<uint32_t>(__builtin_ctzll(summary));
        summary &= summary - 1;
        uint64_t leaf = uint64_t{page} * 64 + bit;
        if (leaf >= plan->nba_dirty_word_count)
          break;
        uint64_t roots = plan->nba_dirty_roots[leaf];
        while (roots != 0) {
          uint32_t rootBit = static_cast<uint32_t>(__builtin_ctzll(roots));
          roots &= roots - 1;
          uint64_t root = leaf * 64 + rootBit;
          if (root >= plan->nba_root_count)
            break;
          inspectRoot(static_cast<uint32_t>(root));
          if (region == earliest)
            return region;
        }
      }
    }
  } else {
    size_t count = context->staticNBAAccumulatorsPending
                       ? context->staticNBAAccumulators.size()
                       : 0;
    if (includeGenerated && context->nativeScheduleHasGeneratedNBAAccumulators)
      count = std::max(count, size_t{context->nativeScheduleNBARootCount});
    for (size_t root = 0; root < count; ++root) {
      inspectRoot(static_cast<uint32_t>(root));
      if (region == earliest)
        return region;
    }
  }
  return region;
}

static bool validInertialStatePlanesUnlocked(const talos_rt_context *context,
                                             const uint8_t *valuePlane,
                                             const uint8_t * /*unknownPlane*/,
                                             uint64_t planeBitCount) {
  // Generated coroutine, eval, and AOT schedules can each own a distinct
  // long-lived native plane even while the runtime plan points at another
  // tier's plane. As with the native load/store ABI, validate the shared
  // layout rather than pointer identity; the caller-provided plane is the
  // destination that must be reconciled when this delayed write commits.
  if (!context || !valuePlane)
    return false;
  if (context->execution &&
      planeBitCount == context->execution->state_bit_count &&
      context->stateValue.size() == (planeBitCount + 63) / 64 &&
      context->stateUnknown.size() == context->stateValue.size())
    return true;
  // Native planes may include allocation padding beyond the semantic design
  // width passed by the generated operation.
  if (context->nativeSchedulePlan &&
      planeBitCount <= context->nativeSchedulePlan->state_bit_count)
    return true;
  if (context->nativeStateBitCount != 0 &&
      planeBitCount <= context->nativeStateBitCount)
    return true;
  // Coroutine-only native execution has neither a bytecode image nor an AOT
  // plan installed. Its generated global is nevertheless a stable full state
  // plane, and the registered static roots below provide the range checks.
  return planeBitCount != 0;
}

static bool validInertialStrengthPairUnlocked(
    talos_rt_context *context, const NativeStaticState &lowState,
    int64_t lowOffset, const NativeStaticState &highState, int64_t highOffset,
    uint64_t width) {
  if (!context || !context->designBytecodeImage.data || lowOffset < 0 ||
      highOffset < 0)
    return false;
  const auto &image = context->designBytecodeImage;
  uint64_t lowAbsolute = lowState.bitOffset + static_cast<uint64_t>(lowOffset);
  uint64_t highAbsolute =
      highState.bitOffset + static_cast<uint64_t>(highOffset);
  return talos::designbytecode::isComplementaryDriverPair(
      image, context, lowAbsolute, highAbsolute, width);
}

void markStaticNBAAccumulatorPending(talos_rt_context *context,
                                     uint32_t rootIndex,
                                     StaticNBAAccumulator &accumulator) {
  if (!accumulator.valid) {
    accumulator.previousPending = context->staticNBAPendingAccumulatorCount
                                      ? context->lastStaticNBAAccumulator
                                      : UINT32_MAX;
    ++context->staticNBAPendingAccumulatorCount;
    context->lastStaticNBAAccumulator = rootIndex;
  }
  accumulator.valid = true;
  context->staticNBAAccumulatorsPending = true;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (plan && plan->nba_dirty_roots && rootIndex < plan->nba_root_count) {
    uint32_t word = rootIndex / 64;
    if (word < plan->nba_dirty_word_count) {
      plan->nba_dirty_roots[word] |= uint64_t{1} << (rootIndex % 64);
      uint32_t summaryWord = word / 64;
      if (plan->nba_dirty_summary &&
          summaryWord < plan->nba_dirty_summary_word_count)
        plan->nba_dirty_summary[summaryWord] |= uint64_t{1} << (word % 64);
    }
  }
}

// Generated code that writes the same bits of a root at every site keeps no
// mask or validity of its own (evalCompactNBAMetadata): the root's dirty bit
// says that its accumulator holds the pending value. The runtime sets that bit
// for its own stages too. So it puts its value there as well. Otherwise a
// coordinator that stops at a cut or commits through the runtime would hand
// over the value of an earlier time slot as the last write, and a later
// generated stage would compare its value with that one (IEEE 1800-2023
// 4.6(b), 10.4.2). The other roots have a mask, which stays clear, and do not
// look at the value.
static void
shareStageWithGeneratedCode(talos_rt_context *context,
                            const talos_rt_static_nba_root &root,
                            const StaticNBAAccumulator &accumulator) {
  if (!root.generated_accumulator || root.bit_width > 64)
    return;
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  uint64_t mask = accumulator.writeMask[0];
  generated->value[0] =
      (generated->value[0] & ~mask) | (accumulator.value[0] & mask);
  generated->unknown[0] =
      (generated->unknown[0] & ~mask) | (accumulator.unknown[0] & mask);
}

static void releaseStaticNBAAccumulator(talos_rt_context *context,
                                        StaticNBAAccumulator &accumulator) {
  std::fill(accumulator.writeMask.begin(), accumulator.writeMask.end(),
            uint64_t{0});
  std::fill(accumulator.transient.begin(), accumulator.transient.end(),
            uint64_t{0});
  accumulator.valid = false;
  assert(context->staticNBAPendingAccumulatorCount != 0);
  --context->staticNBAPendingAccumulatorCount;
  accumulator.sequence = 0;
}

void refreshStaticNBAAccumulatorsPending(talos_rt_context *context) {
  context->staticNBAAccumulatorsPending =
      context->staticNBAPendingAccumulatorCount != 0;
}

namespace {
/// What an NBA's value holds: packed bits, or one managed word that the queued
/// record keeps as a precise root until its commit (IEEE 1800-2023 4.5, 8.29).
enum class NBAPayload : uint8_t { Packed, String, Object };
} // namespace

static talos_rt_status schedulerNBA(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown,
    NBAPayload payload, uint64_t staticSite = UINT64_MAX, bool driver = false,
    uint64_t clockingOutput = UINT64_MAX, uint64_t sourceBitOffset = 0) {
  const bool stringValue = payload == NBAPayload::String;
  // A managed word never takes a packed fast path: those keep no root.
  const bool managedWord = payload != NBAPayload::Packed;
  if (context && context->saifReferenceModel)
    delay = 0;
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  auto fail = [&](talos_rt_status status) {
    talos_rt_v1_scheduler_fail(context, status);
    return status;
  };
  if (!valuePlane || bitWidth == 0 || (bitWidth + 7) < bitWidth ||
      sourceBitOffset > UINT64_MAX - bitWidth ||
      (managedWord &&
       (bitWidth != 64 || unknownPlane || sourceBitOffset != 0 || driver)))
    return fail(TALOS_RT_INVALID_ARGUMENT);
  if (bitOffset == UINT64_MAX)
    return TALOS_RT_OK;
  ContextTransaction transaction(context);
  uint32_t automaticID = 0;
  uint32_t staticID = 0;
  int64_t offset = 0;
  bool automatic = decodeNativeAutomatic(bitOffset, automaticID, offset);
  bool boundedStatic =
      !automatic && decodeNativeStatic(bitOffset, staticID, offset);
  if (!automatic && !boundedStatic && !decodeNativeGlobal(bitOffset, offset))
    return fail(TALOS_RT_INVALID_ARGUMENT);
  if (!automatic && !boundedStatic &&
      (offset >= static_cast<__int128>(planeBitCount) ||
       static_cast<__int128>(offset) + bitWidth <= 0))
    return fail(TALOS_RT_INVALID_ARGUMENT);
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (!value || (unknownPlane && !unknown) ||
      byteCount > std::numeric_limits<size_t>::max())
    return fail(TALOS_RT_INVALID_ARGUMENT);
  talos_rt_string_v1 queuedString = 0;
  if (stringValue) {
    std::memcpy(&queuedString, value, sizeof(queuedString));
    talos_rt_status status = talos_rt_validate_string(context, queuedString);
    if (status != TALOS_RT_OK)
      return fail(status);
  }
  talos_rt_object_v1 *queuedObject = nullptr;
  if (payload == NBAPayload::Object) {
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, value, sizeof(word));
    queuedObject = talos_rt_object_from_managed_word(word);
    if ((word != 0 && !queuedObject) ||
        (queuedObject &&
         talos_rt_managed_object_context(queuedObject) != context))
      return fail(TALOS_RT_INVALID_HANDLE);
  }
  TALOS_RT_TRY {
    ScheduledNBA update;
    if (context->saif) {
      update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
      update.saifInputTime = context->schedulerTime;
    }
    update.valuePlane = valuePlane;
    update.unknownPlane = unknownPlane;
    update.planeBitCount = planeBitCount;
    update.bitOffset = bitOffset;
    update.bitWidth = bitWidth;
    update.clockingOutput = clockingOutput;
    update.stringValue = stringValue;
    update.driver = driver;
    update.rootedString = queuedString;
    update.managedValue = payload == NBAPayload::Object;
    update.rootedManaged = queuedObject;
    ContextMutexLock lock(context);
    const NativeStaticState *staticState = nullptr;
    if (automatic) {
      auto found = context->nativeAutomaticStates.find(automaticID);
      if (found == context->nativeAutomaticStates.end() ||
          offset >= static_cast<__int128>(found->second.bitWidth) ||
          static_cast<__int128>(offset) + bitWidth <= 0) {
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
        return TALOS_RT_INVALID_HANDLE;
      }
      if (found->second.referenceCount == UINT64_MAX) {
        context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
        return TALOS_RT_OUT_OF_RESOURCES;
      }
      update.retainedAutomaticID = automaticID;
    } else if (boundedStatic) {
      staticState = findNativeStaticState(context, staticID);
      if (!staticState || staticState->bitOffset > planeBitCount ||
          staticState->bitWidth > planeBitCount - staticState->bitOffset ||
          offset >= static_cast<__int128>(staticState->bitWidth) ||
          static_cast<__int128>(offset) + bitWidth <= 0) {
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
        return TALOS_RT_INVALID_HANDLE;
      }
    }
    update.execRegion = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
    if (update.execRegion == UINT32_MAX) {
      context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
      return TALOS_RT_INVALID_LIFECYCLE;
    }
    if (context->nextSchedulerSequence == 0) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    const auto *plan = context->nativeSchedulePlan;
    // Whether the runtime holds all earlier assignments, so that none has to
    // wait for generated code to commit. What generated code has captured moves
    // into the queue below here, or, if the variable has storage of its own,
    // into the runtime's accumulator before this entry is queued
    // (markSlowRoot), which the barrier commits before the queue. What
    // generated code captures from now on moves at the barrier.
    UpdateOrder order;
    const bool watched = boundedStatic && context->observedWriters &&
                         context->observedWriters->rootUsers.count(staticID);
    if (talos_rt_status status =
            UpdateOrder::ask(context, update.execRegion, delay,
                             watched ? UpdateOrder::Target::Watched
                                     : UpdateOrder::Target::Variable,
                             order);
        status != TALOS_RT_OK)
      return fail(status);
    // The accumulators would be committed before the queue.
    if (order.isAsked() && context->generatedNBAsOrdered)
      staticSite = UINT64_MAX;
    if (watched)
      staticSite =
          UINT64_MAX; // Keep a separate ordered event for each source NBA.
    if (boundedStatic && delay == 0 &&
        update.execRegion == TALOS_RT_REGION_NBA && !order.isAsked() &&
        (context->vpiNBACapture & kVPINBACaptureHolding) &&
        talos_rt_owner_revocation_holds_nba_unlocked(context, staticID))
      staticSite = UINT64_MAX;
    // IEEE 1800-2023 4.6(b), 10.4.2: a root first watched in this slot may
    // still have updates its generated owners staged before the watch, which
    // the coordinator commits through its publishing barrier. This update
    // was executed after them, so it commits after them.
    if (watched && !order.isAsked() && delay == 0 &&
        update.execRegion == TALOS_RT_REGION_NBA &&
        (context->vpiNBACapture & kVPINBACapturePending) &&
        context->vpiNBACaptureTime == context->schedulerTime) [[unlikely]] {
      if (plan && plan->runtime_yield &&
          (context->nativeScheduleCoordinatorRunning ||
           context->nativeScheduleCoordinatorYielded) &&
          context->vpiNBAHandoffRoot &&
          context->vpiNBAHandoffRoot(context, staticID))
        context->vpiNBACapture |= kVPINBACaptureHolding;
    }
    // LRM 4.6(b), 10.4.2: capture runtime initializer/fallback writes in the
    // generated batch at their execution point, preserving order even when
    // they share a root with clocked work. The barrier still masks forces and
    // publishes each update (10.6.2, 38.34); staging changes no state value.
    const auto *bridge = plan ? plan->nba_ordered_bridge : nullptr;
    if (bridge && bridge->queue && bridge->roots && !driver && !managedWord &&
        staticSite != UINT64_MAX && boundedStatic && delay == 0 &&
        update.execRegion == TALOS_RT_REGION_NBA) {
      const auto *begin = context->nativeScheduleNBASites;
      const auto *end = begin + context->nativeScheduleNBASiteCount;
      const auto *site = std::lower_bound(
          begin, end, staticSite,
          [](const auto &entry, uint64_t id) { return entry.site < id; });
      if (site != end && site->site == staticSite &&
          site->root < context->nativeScheduleNBARootCount &&
          bridge->roots[site->root]) {
        const auto &root = context->nativeScheduleNBARoots[site->root];
        if (root.static_state != staticID ||
            root.bit_width != staticState->bitWidth ||
            planeBitCount != plan->state_bit_count)
          return fail(TALOS_RT_LAYOUT_MISMATCH);
        auto *queue = static_cast<EvalNBAQueue *>(bridge->queue);
        uint64_t chunks = (bitWidth + 63) / 64;
        if (chunks > 1 && (staticSite >= (uint64_t{1} << 48) ||
                           chunks >= (uint64_t{1} << 15)))
          return fail(TALOS_RT_INVALID_ARGUMENT);
        auto status =
            talos_rt_v1_eval_nba_reserve_records(context, queue, chunks);
        if (status != TALOS_RT_OK) {
          queue->error = status;
          return fail(status);
        }
        for (uint64_t chunk = 0; chunk != chunks; ++chunk) {
          uint64_t width = std::min<uint64_t>(64, bitWidth - chunk * 64);
          uint64_t recordSite =
              chunks == 1 ? staticSite
                          : (uint64_t{1} << 63) | (chunk << 48) | staticSite;
          queue->data[queue->size + chunk] = {
              recordSite, static_cast<uint64_t>(offset + int64_t(chunk * 64)),
              loadPackedBytes(value, sourceBitOffset + chunk * 64, width),
              unknownPlane ? loadPackedBytes(
                                 unknown, sourceBitOffset + chunk * 64, width)
                           : 0};
        }
        queue->size += chunks;
        ++context->nextSchedulerSequence;
        uint32_t word = site->root / 64;
        if (plan->nba_dirty_roots && word < plan->nba_dirty_word_count) {
          plan->nba_dirty_roots[word] |= uint64_t{1} << (site->root % 64);
          if (plan->nba_dirty_summary &&
              word / 64 < plan->nba_dirty_summary_word_count)
            plan->nba_dirty_summary[word / 64] |= uint64_t{1} << (word % 64);
        }
        return TALOS_RT_OK;
      }
    }
    if (!driver && staticSite != UINT64_MAX && boundedStatic && !managedWord &&
        delay == 0 && context->nativeSchedulePlan &&
        !context->nativeScheduleDeoptimized &&
        context->nativeScheduleNBASiteCount != 0) {
      uint32_t staticRoot = UINT32_MAX;
      if (staticSite < context->nativeScheduleNBASiteIndex.size()) {
        staticRoot = context->nativeScheduleNBASiteIndex[staticSite];
      } else {
        const talos_rt_static_nba_site *begin = context->nativeScheduleNBASites;
        const talos_rt_static_nba_site *end =
            begin + context->nativeScheduleNBASiteCount;
        const talos_rt_static_nba_site *found = std::lower_bound(
            begin, end, staticSite,
            [](const auto &entry, uint64_t id) { return entry.site < id; });
        if (found != end && found->site == staticSite)
          staticRoot = found->root;
      }
      if (staticRoot == UINT32_MAX ||
          staticRoot >= context->staticNBAAccumulators.size() ||
          staticRoot >= context->nativeScheduleNBARootCount)
        return fail(TALOS_RT_INVALID_DESIGN);
      const talos_rt_static_nba_root &root =
          context->nativeScheduleNBARoots[staticRoot];
      if (root.static_state != staticID ||
          root.bit_width != staticState->bitWidth)
        return fail(TALOS_RT_LAYOUT_MISMATCH);
      if (root.generated_accumulator || root.generated_slot_count) {
        // A source-ordered generic site may follow generated direct stages for
        // the same root. Materialize first so the generic write remains the
        // last write at the barrier.
        if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
                context, staticRoot, update.execRegion);
            status != TALOS_RT_OK)
          return fail(status);
      }
      if (staticRoot >= context->staticNBASlowRoots.size())
        return fail(TALOS_RT_INVALID_DESIGN);
      bool rootDirty =
          context->nativeScheduleTransientDirtyRoots.find(root.static_state) !=
              context->nativeScheduleTransientDirtyRoots.end() ||
          context->nativeSchedulePersistentDirtyRoots.find(root.static_state) !=
              context->nativeSchedulePersistentDirtyRoots.end();
      if (!rootDirty && context->staticNBASlowRoots[staticRoot] == 0 &&
          !context->staticNBASeparateRoots[staticRoot]) {
        // Both mergeable storage classes are immediate and root-bounded.
        // FixedSlot proves site uniqueness to the compiler; after value capture
        // it can share the root accumulator's ordered last-write merge.
        StaticNBAAccumulator &accumulator =
            context->staticNBAAccumulators[staticRoot];
        if (!bindStaticNBAPlanes(accumulator, valuePlane, unknownPlane,
                                 planeBitCount, update.execRegion)) {
          context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
          return TALOS_RT_INVALID_LIFECYCLE;
        }
        markStaticNBAAccumulatorPending(context, staticRoot, accumulator);
        bool packedStage =
            bitWidth <= 64 && offset >= 0 &&
            static_cast<uint64_t>(offset) <= root.bit_width &&
            bitWidth <= root.bit_width - static_cast<uint64_t>(offset);
        if (packedStage) {
          uint64_t packedValue =
              loadPackedBytes(value, sourceBitOffset, bitWidth);
          uint64_t packedUnknown =
              unknownPlane ? loadPackedBytes(unknown, sourceBitOffset, bitWidth)
                           : 0;
          uint64_t sourceMask = packedWidthMask(bitWidth);
          packedValue &= sourceMask;
          packedUnknown &= sourceMask;
          uint64_t destination = static_cast<uint64_t>(offset);
          size_t word = static_cast<size_t>(destination / 64);
          unsigned shift = static_cast<unsigned>(destination % 64);
          uint64_t lowMask = sourceMask << shift;
          // IEEE 1800-2023 4.4.2.4, 9.4.2: a later NBA from the same region
          // replacing a staged bit is still an update event for change waits.
          recordStaticNBATransient(accumulator, word, lowMask,
                                   packedValue << shift,
                                   packedUnknown << shift);
          accumulator.value[word] =
              (accumulator.value[word] & ~lowMask) | (packedValue << shift);
          accumulator.unknown[word] =
              (accumulator.unknown[word] & ~lowMask) | (packedUnknown << shift);
          accumulator.writeMask[word] |= lowMask;
          if (shift != 0 && bitWidth > 64 - shift) {
            uint64_t highMask = sourceMask >> (64 - shift);
            recordStaticNBATransient(accumulator, word + 1, highMask,
                                     packedValue >> (64 - shift),
                                     packedUnknown >> (64 - shift));
            accumulator.value[word + 1] =
                (accumulator.value[word + 1] & ~highMask) |
                (packedValue >> (64 - shift));
            accumulator.unknown[word + 1] =
                (accumulator.unknown[word + 1] & ~highMask) |
                (packedUnknown >> (64 - shift));
            accumulator.writeMask[word + 1] |= highMask;
          }
        } else {
          __int128 firstWide =
              std::max<__int128>(0, -static_cast<__int128>(offset));
          __int128 lastWide = std::min<__int128>(
              bitWidth, static_cast<__int128>(root.bit_width) - offset);
          if (firstWide >= lastWide) {
            context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
            return TALOS_RT_INVALID_HANDLE;
          }
          uint64_t first = static_cast<uint64_t>(firstWide);
          uint64_t last = static_cast<uint64_t>(lastWide);
          // Capture the RHS in destination-word-sized pieces. This is the
          // same ordered masked merge as the scalar path, including X/Z and
          // overwritten intermediate values (1800-2023 4.6, 9.4.2, 10.4.2).
          // Clip before adding sourceBitOffset: a packed slice can start
          // outside the destination while its surviving RHS starts mid-byte.
          for (uint64_t source = first; source < last;) {
            uint64_t destination =
                static_cast<uint64_t>(static_cast<__int128>(offset) + source);
            size_t word = static_cast<size_t>(destination / 64);
            unsigned shift = static_cast<unsigned>(destination % 64);
            uint64_t width = std::min<uint64_t>(last - source, 64 - shift);
            uint64_t mask = packedWidthMask(width) << shift;
            uint64_t nextValue =
                loadPackedBytes(value, sourceBitOffset + source, width)
                << shift;
            uint64_t nextUnknown =
                unknownPlane
                    ? loadPackedBytes(unknown, sourceBitOffset + source, width)
                          << shift
                    : 0;
            recordStaticNBATransient(accumulator, word, mask, nextValue,
                                     nextUnknown);
            accumulator.value[word] =
                (accumulator.value[word] & ~mask) | nextValue;
            accumulator.unknown[word] =
                (accumulator.unknown[word] & ~mask) | nextUnknown;
            accumulator.writeMask[word] |= mask;
            source += width;
          }
        }
        shareStageWithGeneratedCode(context, root, accumulator);
        accumulator.sequence = context->nextSchedulerSequence++;
        ++context->signalDiagnostics.aotNBAStages;
        return TALOS_RT_OK;
      }
    }
    if (boundedStatic && !managedWord && delay == 0 &&
        context->nativeSchedulePlan) {
      auto markSlowRoot = [&](uint32_t root) -> talos_rt_status {
        if (root >= context->staticNBASlowRoots.size())
          return fail(TALOS_RT_INVALID_DESIGN);
        if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
                context, root, update.execRegion);
            status != TALOS_RT_OK)
          return fail(status);
        context->staticNBASlowRoots[root] = 1;
        context->staticNBASlowRootsPresent = true;
        // IEEE 1800-2023 4.6: staging an ordered NBA changes the commit
        // protocol without changing the current state-addressing proof.
        if (context->nativeSchedulePlan->specialization_fast)
          *context->nativeSchedulePlan->specialization_fast = 0;
        return TALOS_RT_OK;
      };
      // Resolve the destination even when the ordered update has no static
      // site. An earlier generated accumulator can still belong to this root.
      // Keep the indexed hit separate from the sparse search so the common
      // path reaches markSlowRoot directly. Joining the two paths before
      // that call changes register allocation throughout schedulerNBA, which
      // is also linked into executables with VPI off.
      StaticNBARootLookup lookup{context, staticID};
      uint32_t root = lookup.indexed();
      if (root != UINT32_MAX) {
        if (talos_rt_status status = markSlowRoot(root); status != TALOS_RT_OK)
          return status;
      } else if (lookup.findSparse(root)) {
        if (talos_rt_status status = markSlowRoot(root); status != TALOS_RT_OK)
          return status;
      }
    }
    // Payload representation is independent of the scheduling tier and the
    // destination's address class. Capture a scalar in the record itself;
    // delayed and clipped updates retain the same RHS snapshot and ordering.
    update.inlinePacked = !managedWord && bitWidth <= 64;
    if (update.inlinePacked) {
      update.inlineValue = loadPackedBytes(value, sourceBitOffset, bitWidth);
      if (unknownPlane)
        update.inlineUnknown =
            loadPackedBytes(unknown, sourceBitOffset, bitWidth);
      if (!watched && !automatic && boundedStatic && !managedWord &&
          delay == 0 && bitWidth <= 64 && offset >= 0 && staticState &&
          static_cast<uint64_t>(offset) <= staticState->bitWidth &&
          bitWidth <= staticState->bitWidth - static_cast<uint64_t>(offset) &&
          context->nativeSchedulePlan && !context->nativeScheduleDeoptimized &&
          (context->nativeSchedulePlan->flags &
           TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC) != 0)
        ++context->signalDiagnostics.aotNBAStages;
    } else if (sourceBitOffset % 8 == 0) {
      // A zero-delay or delayed NBA owns the sampled RHS. Byte-aligned
      // captures can copy it directly, masking padding in the last byte.
      auto capture = [&](std::vector<uint8_t> &stored, const uint8_t *plane) {
        const uint8_t *begin = plane + sourceBitOffset / 8;
        stored.assign(begin, begin + byteCount);
        if (bitWidth % 8)
          stored.back() &= static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
      };
      capture(update.value, value);
      if (unknownPlane)
        capture(update.unknown, unknown);
    } else {
      update.value.assign(static_cast<size_t>(byteCount), 0);
      if (unknownPlane)
        update.unknown.assign(static_cast<size_t>(byteCount), 0);
      for (uint64_t bit = 0; bit < bitWidth;) {
        uint64_t width = std::min<uint64_t>(64, bitWidth - bit);
        storePackedBytes(update.value.data(), bit, width,
                         loadPackedBytes(value, sourceBitOffset + bit, width));
        if (unknownPlane)
          storePackedBytes(
              update.unknown.data(), bit, width,
              loadPackedBytes(unknown, sourceBitOffset + bit, width));
        bit += width;
      }
    }
    update.sequence = order.next(context);
    update.dueTime = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
    if (context->saif)
      talos_rt_saif_event_issued_unlocked(context, update);
    if (watched && context->nativeSchedulePlan && !delay)
      context->postponedSlotHooks |= kVPIWriterSlotHook;
    context->enqueueNBA(std::move(update));
    if (automatic)
      ++context->nativeAutomaticStates.find(automaticID)->second.referenceCount;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status
talos_rt_v1_power_cancel_nba(talos_rt_context *context, uint64_t target,
                             uint64_t width) {
  // IEEE 1801-2018 9.5.3: pending updates from before CORRUPT must not
  // overwrite corruption, including updates already queued for this NBA slot.
  if (!context || !width)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  ContextMutexLock lock(context);
  using Range = std::pair<__int128, __int128>;
  auto physical = [&](uint64_t handle, uint64_t span) -> std::optional<Range> {
    uint32_t id = 0;
    int64_t offset = 0;
    if (decodeNativeStatic(handle, id, offset)) {
      auto *state = findNativeStaticState(context, id);
      if (!state)
        return std::nullopt;
      __int128 begin = std::max<__int128>(0, offset);
      __int128 end = std::min<__int128>(
          state->bitWidth, static_cast<__int128>(offset) + span);
      return Range{state->bitOffset + begin, state->bitOffset + end};
    }
    if (decodeNativeGlobal(handle, offset))
      return Range{offset, static_cast<__int128>(offset) + span};
    return std::nullopt;
  };
  auto targetRange = physical(target, width);
  if (!targetRange || targetRange->first < 0)
    return TALOS_RT_INVALID_HANDLE;
  if (targetRange->first >= targetRange->second)
    return TALOS_RT_OK;
  auto overlaps = [&](const __int128 begin, const __int128 end) {
    return begin < end && begin < targetRange->second && targetRange->first < end;
  };
  for (ScheduledNBA &update : context->scheduledNBAs) {
    auto at = physical(update.bitOffset, update.bitWidth);
    if (at && overlaps(std::max<__int128>(0, at->first),
                       std::min<__int128>(update.planeBitCount, at->second))) {
      update.cancelled = true;
      if (uint8_t half = update.powerGuardHalf(); half && context->powerNBAs) {
        auto found =
            context->powerNBAs->conditions.find(update.sequence - (half == 2));
        if (found != context->powerNBAs->conditions.end()) {
          // Cancelling either half cancels the atomic register transaction.
          found->second.checked = true;
          found->second.allowed = false;
          found->second.pending &= ~half;
          if (!found->second.pending)
            context->powerNBAs->conditions.erase(found);
        }
      }
    }
  }
  for (auto &update : context->scheduledDesignNBAs) {
    if (!update.sequence || update.stringValue ||
        update.handleKind != TALOS_RT_DESCRIPTOR_STORAGE)
      continue;
    __int128 begin =
        std::max<__int128>(0, std::max(update.begin, update.start));
    __int128 end = std::min<__int128>(
        update.end, static_cast<__int128>(update.start) + update.bitWidth);
    if (begin < end && overlaps(begin, end))
      update.sequence = {}; // Zero is never a live scheduler sequence.
  }
  // Preserve cursor indices during a mixed NBA barrier. Packed design updates
  // own no managed roots and can otherwise be retired immediately.
  if (!context->schedulerDrainingNBAQueues)
    context->scheduledDesignNBAs.erase(
        std::remove_if(context->scheduledDesignNBAs.begin(),
                       context->scheduledDesignNBAs.end(),
                       [](const auto &update) { return !update.sequence; }),
        context->scheduledDesignNBAs.end());
  // A cancelled-only queue never creates an NBA barrier. Retire its tail
  // now, so repeated power/RTC pulses do not accumulate dead payloads. Keep
  // vector positions stable during a barrier or synchronous observer callback.
  if (!context->schedulerDrainingNBAQueues &&
      !context->schedulerApplyingNativeUpdate && !context->observerDepth)
    while (!context->scheduledNBAs.empty() &&
           context->scheduledNBAs.back().cancelled &&
           context->scheduledNBAs.back().retainedAutomaticID == 0)
      context->scheduledNBAs.pop_back();
  return TALOS_RT_OK;
}

void releaseNBAsHeldBehindGeneratedStagingUnlocked(talos_rt_context *context) {
  if (!(context->vpiNBACapture & kVPINBACaptureHolding))
    return;
  context->vpiNBACapture &= ~kVPINBACaptureHolding;
  talos_rt_owner_revocation_release_nba_staging_unlocked(context);
}

bool vpiNBACaptureHasStagingUnlocked(const talos_rt_context *context) {
  return (context->vpiNBACapture & kVPINBACaptureHolding) ||
         (context->vpiNBACapture &&
          (context->nativeScheduleCoordinatorRunning ||
           context->nativeScheduleCoordinatorYielded));
}

void clearVPINBACaptureUnlocked(talos_rt_context *context) {
  releaseNBAsHeldBehindGeneratedStagingUnlocked(context);
  if (nbaWaitRootsCurrent(context))
    return;
  context->nbaWaitRoots.clear();
  // A call armed from COMMIT passes its remaining cuts as before.
  const auto *plan = context->nativeSchedulePlan;
  if ((context->vpiNBACapture & kVPINBACaptureNoYield) && plan &&
      plan->runtime_yield &&
      *plan->runtime_yield == TALOS_RT_RUNTIME_YIELD_ALLOWED)
    *plan->runtime_yield = TALOS_RT_RUNTIME_YIELD_COMMIT;
  context->vpiNBACapture = 0;
}

void armCaptureYieldWordUnlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !plan->runtime_yield)
    return;
  uint32_t &word = *plan->runtime_yield;
  if (word == TALOS_RT_RUNTIME_YIELD_COMMIT)
    context->vpiNBACapture |= kVPINBACaptureNoYield;
  else if (word == TALOS_RT_RUNTIME_YIELD_FIRST_CUT)
    context->vpiNBACapture |= kVPINBACaptureFirstCut;
  else
    return;
  word = TALOS_RT_RUNTIME_YIELD_ALLOWED;
}

/// Whoever commits a staged update publishes it to every wait that began after
/// the staging (IEEE 1800-2023 9.4.2, 10.4.2). The runtime's commits do. A
/// coordinator with its own calendar runs only while no wait of the runtime
/// reads what it writes, so that only a wait that begins in the middle of its
/// slot can miss one of its commits.
void talos_rt_await_nba_root_unlocked(talos_rt_context *context,
                                      uint64_t handle, uint64_t width) {
  uint32_t state = 0;
  int64_t offset = 0;
  if (!decodeNativeStatic(handle, state, offset))
    return;
  const uint32_t root = StaticNBARootLookup{context, state}.find();
  if (root == UINT32_MAX)
    return;
  auto &roots = context->nbaWaitRoots;
  if (context->nbaWaitTime != context->schedulerTime) {
    roots.clear();
    context->nbaWaitTime = context->schedulerTime;
  }
  const uint64_t size = context->nativeScheduleNBARoots[root].bit_width;
  const uint64_t low = offset < 0 ? 0 : std::min<uint64_t>(offset, size);
  const uint64_t high = offset < 0 ? size : low + std::min(width, size - low);
  if (low == high)
    return;
  TALOS_RT_TRY { roots.push_back({root, low, high, {}, {}}); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return;
  }
  context->vpiNBACapture |= kVPINBACapturePending;
  context->vpiNBACaptureTime = context->schedulerTime;
  armCaptureYieldWordUnlocked(context);
}

/// The words of the bits [low, high) of `root` in the generated planes: their
/// value, then their X/Z bits.
static bool readNBARootWords(const talos_rt_context *context, uint32_t root,
                             uint64_t low, uint64_t high, uint64_t *out) {
  const auto *plan = context->nativeSchedulePlan;
  const auto &entry = context->nativeScheduleNBARoots[root];
  const auto *state = findNativeStaticState(context, entry.static_state);
  if (!state || state->bitWidth != entry.bit_width ||
      state->bitOffset > plan->state_bit_count ||
      entry.bit_width > plan->state_bit_count - state->bitOffset ||
      high > entry.bit_width)
    return false;
  const uint64_t words = (high - low + 63) / 64;
  for (uint64_t word = 0; word != words; ++word) {
    const uint64_t from = low + word * 64;
    const uint64_t width = std::min<uint64_t>(64, high - from);
    const uint64_t at = state->bitOffset + from;
    out[word] = loadPackedBytes(plan->state_value, at, width);
    out[words + word] =
        plan->state_unknown ? loadPackedBytes(plan->state_unknown, at, width)
                            : 0;
  }
  return true;
}

/// The bits of `root` that merged staged updates changed and changed back, or
/// null if there are none. The commit clears them.
static const uint64_t *stagedNBAFlips(const talos_rt_context *context,
                                      const talos_rt_static_nba_root &root) {
  if (const talos_rt_generated_nba_slot *bank = wholeChangeBank(root))
    return *bank->valid == TALOS_RT_NBA_WHOLE_REWRITTEN ? bank->transition
                                                        : nullptr;
  if (!root.generated_accumulator ||
      root.bit_width > TALOS_RT_GENERATED_NBA_MAX_BITS)
    return nullptr;
  const uint64_t *flips =
      GeneratedNBAStorage(root.generated_accumulator, context->twoState())
          .transient;
  const bool any = std::any_of(flips, flips + (root.bit_width + 63) / 64,
                               [](uint64_t word) { return word != 0; });
  return any ? flips : nullptr;
}

void snapshotNBAWaitRootsUnlocked(talos_rt_context *context) {
  if (!nbaWaitRootsCurrent(context))
    return;
  TALOS_RT_TRY {
    auto &ranges = context->nbaWaitRoots;
    for (auto &range : ranges)
      range.low &= ~uint64_t{63};
    std::sort(ranges.begin(), ranges.end(), [](const auto &a, const auto &b) {
      return std::tie(a.root, a.low) < std::tie(b.root, b.low);
    });
    auto last = ranges.begin();
    for (auto range = last + 1; range != ranges.end(); ++range) {
      if (range->root == last->root && range->low <= last->high)
        last->high = std::max(last->high, range->high);
      else if (++last != range)
        *last = std::move(*range);
    }
    ranges.erase(last + 1, ranges.end());
    for (auto &range : ranges) {
      const auto &root = context->nativeScheduleNBARoots[range.root];
      const uint64_t words = (range.high - range.low + 63) / 64;
      range.before.resize(2 * words);
      range.flipped.assign(words, 0);
      if (const uint64_t *flips = stagedNBAFlips(context, root))
        std::copy_n(flips + range.low / 64, words, range.flipped.begin());
      if (!readNBARootWords(context, range.root, range.low, range.high,
                            range.before.data()))
        context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
    }
    context->nbaWaitRecord = 0;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

/// Publishes the changes of the words [first, last) of `range` since the last
/// publication.
static talos_rt_status
publishNBAWaitWordsUnlocked(talos_rt_context *context,
                            talos_rt_context::NBAWaitRange &range,
                            uint64_t first, uint64_t last) {
  const auto &root = context->nativeScheduleNBARoots[range.root];
  const uint64_t rangeWords = range.before.size() / 2, words = last - first;
  const uint64_t low = range.low + first * 64;
  const uint64_t high = std::min(range.high, range.low + last * 64);
  std::vector<uint64_t> after(2 * words), before(2 * words);
  if (!readNBARootWords(context, range.root, low, high, after.data()))
    return TALOS_RT_LAYOUT_MISMATCH;
  std::copy_n(range.before.begin() + first, words, before.begin());
  std::copy_n(range.before.begin() + rangeWords + first, words,
              before.begin() + words);
  // Where the merged updates have committed, a bit that is as before but
  // changed in between is published as both of its changes (4.6, 9.4.2).
  std::vector<uint64_t> between = before;
  if (!stagedNBAFlips(context, root))
    for (size_t word = 0; word != words; ++word)
      between[word] ^= std::exchange(range.flipped[first + word], 0) &
                       ~((after[word] ^ before[word]) |
                         (after[words + word] ^ before[words + word]));
  if (after == before && between == before)
    return TALOS_RT_OK;
  // A runtime copy of the planes takes the update before a computed wait
  // reads it.
  const auto *plan = context->nativeSchedulePlan;
  const uint64_t at =
      findNativeStaticState(context, root.static_state)->bitOffset + low;
  if (context->execution &&
      at + (high - low) <= context->execution->state_bit_count)
    refreshCleanStateRangeUnlocked(context, plan->state_value,
                                   plan->state_unknown, at, high - low);
  auto publish = [&](const std::vector<uint64_t> &from,
                     const std::vector<uint64_t> &to) {
    auto bytes = [](const uint64_t *data) {
      return reinterpret_cast<const uint8_t *>(data);
    };
    if (from != to && context->schedulerStatus == TALOS_RT_OK)
      talos_rt_v1_scheduler_wide_transition_projected(
          context, UINT32_MAX,
          talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                        root.static_state,
                                        static_cast<int64_t>(low)),
          high - low, bytes(from.data()), bytes(from.data() + words),
          bytes(to.data()), bytes(to.data() + words));
  };
  publish(before, between);
  publish(between, after);
  std::copy_n(after.begin(), words, range.before.begin() + first);
  std::copy_n(after.begin() + words, words,
              range.before.begin() + rangeWords + first);
  return context->schedulerStatus;
}

/// The NBA root of a record of the generated queue, UINT32_MAX if unknown.
static uint32_t findNBARecordRoot(const talos_rt_context *context,
                                  uint64_t recordSite) {
  const uint64_t site = recordSite & ((uint64_t{1} << 48) - 1);
  const auto *begin = context->nativeScheduleNBASites;
  const auto *end = begin + context->nativeScheduleNBASiteCount;
  const auto *found =
      std::lower_bound(begin, end, site, [](const auto &entry, uint64_t id) {
        return entry.site < id;
      });
  return found != end && found->site == site &&
                 found->root < context->nativeScheduleNBARootCount
             ? found->root
             : UINT32_MAX;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_publish_nba_commit(talos_rt_context *context,
                                         uint32_t next) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  if (!nbaWaitRootsCurrent(context))
    return context->schedulerStatus;
  TALOS_RT_TRY {
    // A publication latches wakes and runs no process, so no wait begins here.
    auto &ranges = context->nbaWaitRoots;
    const uint32_t record =
        std::exchange(context->nbaWaitRecord,
                      next == UINT32_MAX ? context->nbaWaitRecord : next);
    // Within the queue only the assignment of the records [record, next) can
    // have changed a value: compare its destination, or an upper bound of it
    // where the record does not tell the width (a packed wide payload).
    if (next != UINT32_MAX && record < next &&
        context->nativeEvalNBAQueues.size() == 1 &&
        next <= context->nativeEvalNBAQueues.front()->capacity) {
      const auto &staged = context->nativeEvalNBAQueues.front()->data[record];
      const uint32_t root = findNBARecordRoot(context, staged.site);
      if (root != UINT32_MAX) {
        const uint64_t size = context->nativeScheduleNBARoots[root].bit_width;
        const int64_t offset = static_cast<int64_t>(staged.offset);
        uint64_t words = next - record;
        if (talos::runtime::isPackedWideNBASite(staged.site))
          words = 2 * words - 1;
        if (offset >= static_cast<int64_t>(size) ||
            offset <= -static_cast<int64_t>(words * 64))
          return context->schedulerStatus;
        const uint64_t low = std::max<int64_t>(offset, 0);
        const uint64_t high = std::min<uint64_t>(offset + words * 64, size);
        auto range =
            std::lower_bound(ranges.begin(), ranges.end(), std::pair{root, low},
                             [](const auto &range, const auto &begin) {
                               return std::tie(range.root, range.high) <=
                                      std::tie(begin.first, begin.second);
                             });
        for (;
             range != ranges.end() && range->root == root && range->low < high;
             ++range) {
          if (range->before.empty())
            continue;
          const uint64_t from = std::max(low, range->low) - range->low;
          const uint64_t to = std::min(high, range->high) - range->low;
          if (talos_rt_status status = publishNBAWaitWordsUnlocked(
                  context, *range, from / 64, (to + 63) / 64);
              status != TALOS_RT_OK)
            return status;
        }
        return context->schedulerStatus;
      }
    }
    for (auto &range : ranges)
      if (!range.before.empty())
        if (talos_rt_status status = publishNBAWaitWordsUnlocked(
                context, range, 0, range.before.size() / 2);
            status != TALOS_RT_OK)
          return status;
    return context->schedulerStatus;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

static bool hasSharedCalendar(const talos_rt_native_schedule_plan *plan) {
  return plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL;
}

void talos_rt_context::indexGenericNBAEnqueue() {
  // A single queue can include delayed, clipped and part-select records.
  // Bound this conservative membership by the installed static layout.
  if (scheduledNBAs.size() == 1 && scheduledNBARegionLowerBound != UINT32_MAX) {
    // Cancellation can empty the queue outside its normal barrier.
    std::fill(genericPendingNBARoots.begin(), genericPendingNBARoots.end(), 0);
  }
  uint32_t id;
  int64_t offset;
  if (decodeNativeStatic(scheduledNBAs.back().bitOffset, id, offset) &&
      1 + id / 64 < genericPendingNBARoots.size())
    genericPendingNBARoots[1 + id / 64] |= uint64_t{1} << (id % 64);
  else
    genericPendingNBARoots.front() = UINT64_MAX;
}

/// Whether the order of all updates can become visible: a VPI client can begin
/// to watch a variable, or a condition can see it. Without a context import, a
/// client begins with a registration before the simulation runs.
static bool mayNeedOrder(const talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  return (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS) &&
         (context->vpiApplicationsMayRun ||
          (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_CONTEXT_IMPORTS |
                          TALOS_RT_NATIVE_SCHEDULE_NBA_CONDITIONS)));
}

/// Whether an assignment of the NBA region waits outside of the runtime's
/// queue: with the bit of its variable, or in a queue of generated code. Where
/// the order can become visible, no update may enter the queue meanwhile.
static bool hasOlderCaptures(const talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!mayNeedOrder(context))
    return false;
  if (plan->nba_root_count && !plan->nba_dirty_roots)
    return true;
  const uint64_t *dirty = plan->nba_dirty_roots;
  return std::any_of(dirty, dirty + plan->nba_dirty_word_count,
                     [](uint64_t word) { return word != 0; }) ||
         std::any_of(context->nativeEvalNBAQueues.begin(),
                     context->nativeEvalNBAQueues.end(),
                     [](const auto *queue) { return queue->size != 0; });
}

/// With the wake-up check: an update gets a number although an older assignment
/// of generated code has none.
static void checkUpdateOrderUnlocked(talos_rt_context *context) {
  if (!context->nativeSchedulePlan || context->takingOverGeneratedNBAs ||
      context->wakeupCheck->reported || !hasOlderCaptures(context))
    return;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " an update is queued before an older assignment\n",
               context->schedulerTime);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

void talos_rt_context::indexOrderedNBA(const ScheduledNBA &update) {
  const auto *plan = nativeSchedulePlan;
  uint32_t id = 0;
  int64_t offset = 0;
  if (!plan || update.dueTime != schedulerTime ||
      update.execRegion != TALOS_RT_REGION_NBA || update.retainedAutomaticID ||
      !decodeNativeStatic(update.bitOffset, id, offset))
    return;
  if (!generatedNBAsOrdered) {
    // An update with a delay got its number before the captures of this step.
    if ((update.sequence + 1 == nextSchedulerSequence &&
         hasOlderCaptures(this)) ||
        (observedWriters && observedWriters->rootUsers.count(id)))
      wakeupCheck->unorderedUpdate = id;
    nbaOrderUsed = true;
    return;
  }
  if (!plan->nba_queued_roots)
    return;
  const uint32_t root = StaticNBARootLookup{this, id}.find();
  if (root / 64 < plan->nba_dirty_word_count)
    plan->nba_queued_roots[root / 64] |= uint64_t{1} << (root % 64);
}

void clearOrderedNBAsUnlocked(talos_rt_context *context) {
  if (context->wakeupCheck)
    context->wakeupCheck->unorderedUpdate = UINT32_MAX;
  context->nbaOrderUsed =
      context->generatedNBAsOrdered || nbaOrderVisibleUnlocked(context);
  if (const auto *plan = context->nativeSchedulePlan;
      plan && plan->nba_queued_roots)
    std::fill_n(plan->nba_queued_roots, plan->nba_dirty_word_count,
                uint64_t{0});
  // An update that was queued while the queue drained is of the next round.
  if (context->generatedNBAsOrdered)
    for (const ScheduledNBA &update : context->scheduledNBAs)
      context->indexOrderedNBA(update);
}

void beginOrderedNBAsUnlocked(talos_rt_context *context) {
  dropPastNBAOrderUnlocked(context);
  if (std::exchange(context->generatedNBAsOrdered, true))
    return;
  context->nbaOrderUsed = true;
  context->nbaOrderTime = context->schedulerTime;
  // A coordinator with a calendar of its own asks before its next commit, which
  // then has nothing left to do (nbaCutAnswerUnlocked).
  if (const auto *plan = context->nativeSchedulePlan;
      plan && !hasSharedCalendar(plan) &&
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS) &&
      !context->nativeScheduleDeoptimized) {
    if (context->vpiNBACaptureTime != context->schedulerTime)
      clearVPINBACaptureUnlocked(context);
    context->vpiNBACapture |= kVPINBACaptureOrdered;
    context->vpiNBACaptureTime = context->schedulerTime;
    armCaptureYieldWordUnlocked(context);
  }
  // Those which the runtime has queued before in this time step count too.
  for (const ScheduledNBA &update : context->scheduledNBAs)
    context->indexOrderedNBA(update);
}

[[gnu::noinline]] static const uint64_t *
initializeGenericNBAIndex(talos_rt_context *context, uint32_t id) {
  size_t words = (context->nativeScheduleStaticStateIndex.size() + 63) / 64;
  if (id / 64 >= words)
    return nullptr;
  TALOS_RT_TRY { context->genericPendingNBARoots.resize(1 + words); }
  TALOS_RT_CATCH_ALL { return nullptr; }
  // Older events were enqueued before the index was installed.
  context->genericPendingNBARoots.front() =
      context->scheduledNBAs.empty() ? 0 : UINT64_MAX;
  return context->genericPendingNBARoots.data();
}

extern "C" const uint64_t *
talos_rt_v1_scheduler_generic_nba_words(talos_rt_context *context,
                                        uint32_t id) {
  if (!context || lockedNativeAOTContext != context ||
      activeNativeAOTContext != context)
    return nullptr;
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || plan->nba_root_count || context->nativeScheduleDeoptimized ||
      context->nativeScheduleDirtyRootsPresent ||
      context->nativeScheduleExternalWritePending ||
      context->vpiObservationDemand || context->powerNBAs || context->saif ||
      context->coverage || context->overridesActive() ||
      !context->scheduledDesignNBAs.empty() ||
      !context->scheduledInertialPathNBAs.empty() ||
      !context->stateValue.shared() ||
      reinterpret_cast<const uint8_t *>(context->stateValue.data()) !=
          plan->state_value ||
      reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) !=
          plan->state_unknown)
    return nullptr;
  if (context->genericPendingNBARoots.empty())
    return initializeGenericNBAIndex(context, id);
  return 1 + id / 64 < context->genericPendingNBARoots.size()
             ? context->genericPendingNBARoots.data()
             : nullptr;
}

extern "C" uint32_t
talos_rt_v1_eval_nba_runtime_pending(talos_rt_context *context,
                                     uint32_t state) {
  // The generated FIFO tests its own captures. A source-frame NBA, a
  // deferred path event, or an intervention must keep the ordered record.
  return !context || lockedNativeAOTContext != context ||
         activeNativeAOTContext != context || !context->nativeSchedulePlan ||
         context->nativeScheduleDeoptimized ||
         context->nativeScheduleExternalWritePending ||
         !context->scheduledNBAs.empty() ||
         !context->scheduledDesignNBAs.empty() ||
         !context->scheduledInertialPathNBAs.empty() ||
         context->staticNBAAccumulatorsPending || context->powerNBAs ||
         context->overridesActive() ||
         (context->nativeScheduleDirtyRootsPresent &&
          (!context->stateValue.shared() ||
           context->nativeSchedulePersistentDirtyRoots.count(state) ||
           context->nativeScheduleTransientDirtyRoots.count(state)));
}

extern "C" uint32_t
talos_rt_v1_scheduler_generic_nba_pending(talos_rt_context *context,
                                          uint32_t id) {
  const uint64_t *words = talos_rt_v1_scheduler_generic_nba_words(context, id);
  return !words ||
         (!context->scheduledNBAs.empty() &&
          (words[0] || (words[1 + id / 64] & (uint64_t{1} << (id % 64)))));
}

extern "C" talos_rt_status talos_rt_v1_scheduler_nba_if_changed(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t handle, uint64_t width, uint64_t delay,
    const uint8_t *value, const uint8_t *unknown) {
  const auto *plan = context && lockedNativeAOTContext == context &&
                             activeNativeAOTContext == context
                         ? context->nativeSchedulePlan
                         : nullptr;
  auto enqueue = [&] {
    return talos_rt_v1_scheduler_nba(context, valuePlane, unknownPlane,
                                     planeBitCount, handle, width, delay, value,
                                     unknown);
  };
  if (!plan || !value || !valuePlane || !width || width > UINT64_MAX - 7 ||
      (width + 7) / 8 > SIZE_MAX || delay || (unknownPlane && !unknown) ||
      valuePlane != plan->state_value || unknownPlane != plan->state_unknown ||
      planeBitCount != plan->state_bit_count)
    return enqueue();
  uint32_t id;
  int64_t offset;
  if (!decodeNativeStatic(handle, id, offset) || offset < 0)
    return enqueue();
  const NativeStaticState *state = findNativeStaticState(context, id);
  if (!state || uint64_t(offset) > state->bitWidth ||
      width > state->bitWidth - uint64_t(offset) ||
      state->bitOffset > planeBitCount ||
      state->bitWidth > planeBitCount - state->bitOffset)
    return enqueue();
  if (talos_rt_v1_scheduler_generic_nba_pending(context, id))
    return enqueue();
  uint64_t start = state->bitOffset + uint64_t(offset);
  if (start % 8 == 0 && width >= 8) {
    size_t bytes = width / 8;
    if (std::memcmp(valuePlane + start / 8, value, bytes) ||
        (unknownPlane && std::memcmp(unknownPlane + start / 8, unknown, bytes)))
      return enqueue();
    unsigned tail = width % 8;
    if (!tail)
      return TALOS_RT_OK;
    uint8_t delta = valuePlane[start / 8 + bytes] ^ value[bytes];
    if (unknownPlane)
      delta |= unknownPlane[start / 8 + bytes] ^ unknown[bytes];
    return (delta & ((1u << tail) - 1)) ? enqueue() : TALOS_RT_OK;
  }
  for (uint64_t bit = 0; bit < width; bit += 64) {
    uint64_t span = std::min<uint64_t>(64, width - bit);
    if (loadPackedBits(context->stateValue, start + bit, span) !=
            loadPackedBytes(value, bit, span) ||
        (unknownPlane &&
         loadPackedBits(context->stateUnknown, start + bit, span) !=
             loadPackedBytes(unknown, bit, span)))
      return enqueue();
  }
  return TALOS_RT_OK;
}

template <typename Captured>
static std::optional<talos_rt_status>
enqueueGenericScalar(talos_rt_context *context, uint8_t *valuePlane,
                     uint8_t *unknownPlane, uint64_t planeBitCount,
                     uint64_t bitOffset, uint64_t bitWidth, Captured captured) {
  // All ordinary scalar updates use the same ordered queue when there
  // are no generated captures to hand over (IEEE 1800-2023 4.6, 10.4.2).
  // The evaluator already holds the lock. For an ordinary process take
  // the same locks as schedulerNBA before looking up the static bounds.
  if (!context || !valuePlane || !bitWidth || bitWidth > 64)
    return std::nullopt;
  // Keep the capture inline on the locked evaluator path. Passing both
  // closures out of line spills the scalar and its destination on every
  // update, including those that take the ordinary queue below.
  auto enqueue = [&](const talos_rt_native_schedule_plan *plan)
      __attribute__((always_inline))
      -> std::optional<talos_rt_status> {
    if (context->saif || context->powerNBAs)
      return std::nullopt;
    if (plan) {
      if (context->nativeScheduleDeoptimized || plan->nba_root_count ||
          valuePlane != plan->state_value ||
          (unknownPlane && unknownPlane != plan->state_unknown) ||
          planeBitCount != plan->state_bit_count)
        return std::nullopt;
    } else if (context->wakeupCheck) {
      return std::nullopt;
    }
    uint32_t id;
    int64_t offset;
    const auto *state = decodeNativeStatic(bitOffset, id, offset)
                            ? findNativeStaticState(context, id)
                            : nullptr;
    if (!state || offset < 0 || uint64_t(offset) > state->bitWidth ||
        bitWidth > state->bitWidth - uint64_t(offset) ||
        state->bitOffset > planeBitCount ||
        state->bitWidth > planeBitCount - state->bitOffset ||
        !context->nextSchedulerSequence)
      return std::nullopt;
    uint32_t region =
        talos_rt_commit_region(context->activeHomeRegion == UINT32_MAX
                                   ? uint32_t(TALOS_RT_REGION_ACTIVE)
                                   : context->activeHomeRegion);
    if (region == UINT32_MAX)
      return std::nullopt;
    auto [value, unknown] = captured();
    auto &update = context->scheduledNBAs.emplace_back();
    update.sequence = UpdateOrder::withoutCaptures(context);
    update.execRegion = region;
    update.dueTime = context->schedulerTime;
    update.valuePlane = valuePlane;
    update.unknownPlane = unknownPlane;
    update.planeBitCount = planeBitCount;
    update.bitOffset = bitOffset;
    update.bitWidth = bitWidth;
    update.inlinePacked = true;
    update.packedPlaneBit = state->bitOffset + uint64_t(offset);
    if (plan && id < context->scalarNBAFanoutMasks.size() &&
        state == &context->nativeScheduleStaticStateIndex[id])
      update.packedStaticState = id;
    update.inlineValue = value;
    update.inlineUnknown = unknown;
    context->recordNBAEnqueue();
    return TALOS_RT_OK;
  };
  TALOS_RT_TRY {
    if (lockedNativeAOTContext == context && activeNativeAOTContext == context)
      return enqueue(context->nativeSchedulePlan);
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!context->nativeSchedulePlan)
      return enqueue(nullptr);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
  return std::nullopt;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_nba(talos_rt_context *context, uint8_t *valuePlane,
                          uint8_t *unknownPlane, uint64_t planeBitCount,
                          uint64_t bitOffset, uint64_t bitWidth, uint64_t delay,
                          const uint8_t *value, const uint8_t *unknown) {
  if (!delay && value && (!unknownPlane || unknown))
    if (auto status = enqueueGenericScalar(
            context, valuePlane, unknownPlane, planeBitCount, bitOffset,
            bitWidth, [&] {
              return std::pair{
                  loadPackedBytes(value, 0, bitWidth),
                  unknownPlane ? loadPackedBytes(unknown, 0, bitWidth) : 0};
            }))
      return *status;
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      bitOffset, bitWidth, delay, value, unknown,
                      NBAPayload::Packed);
}

extern "C" void
talos_rt_v1_scheduler_nba_scalar(talos_rt_context *context, uint8_t *valuePlane,
                                 uint8_t *unknownPlane, uint64_t planeBitCount,
                                 uint64_t bitOffset, uint64_t bitWidth,
                                 uint64_t value, uint64_t unknown) {
  if (!bitWidth || bitWidth > 64) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return;
  }
  uint64_t mask = packedWidthMask(bitWidth);
  if (auto status = enqueueGenericScalar(
          context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
          [&] {
            return std::pair{value & mask, unknownPlane ? unknown & mask : 0};
          })) {
    // Failures in the capture path are latched at the point of failure.
    return;
  }
  value = packedLittleEndian(value);
  unknown = packedLittleEndian(unknown);
  auto status = schedulerNBA(
      context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth, 0,
      reinterpret_cast<const uint8_t *>(&value),
      reinterpret_cast<const uint8_t *>(&unknown), NBAPayload::Packed);
  if (status != TALOS_RT_OK)
    talos_rt_v1_scheduler_fail(context, status);
}

// Epoch mismatch is permanent: remove those events before choosing a future
// deadline, without testing a temporarily false power/output predicate. This
// replaces per-register queue scans with one feature-local pass and one load
// per distinct epoch/plane, and avoids empty future NBA barriers entirely.
talos_rt_status retireInvalidPowerNBAsUnlocked(talos_rt_context *context) {
  if (!context->powerNBAs || context->powerNBAs->conditions.empty())
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    std::map<std::tuple<uintptr_t, uint64_t, uint64_t>, uint64_t> epochs;
    bool invalid = false;
    for (auto &entry : context->powerNBAs->conditions) {
      auto &condition = entry.second;
      if (!condition.checked) {
        auto &guard = condition.guard;
        for (auto epoch :
             {std::pair{guard.domain_epoch_handle, guard.domain_epoch},
              std::pair{guard.strategy_epoch_handle, guard.strategy_epoch}}) {
          auto known = epochs.try_emplace(std::make_tuple(
              reinterpret_cast<uintptr_t>(condition.globalValue),
              condition.globalBitCount, epoch.first));
          if (known.second) {
            auto status = talos_rt_v1_native_state_load_plane(
                context, condition.globalValue, condition.globalBitCount,
                epoch.first, 64, 0, 0,
                reinterpret_cast<uint8_t *>(&known.first->second));
            if (status != TALOS_RT_OK)
              return status;
          }
          if (known.first->second != epoch.second) {
            condition.checked = true;
            condition.allowed = false;
            break;
          }
        }
      }
      // Once the first half has committed, its cached decision still owns
      // the atomic pair. Never re-evaluate a successful in-flight half.
      invalid |= condition.checked && !condition.allowed;
    }
    if (!invalid)
      return TALOS_RT_OK;
    auto &conditions = context->powerNBAs->conditions;
    for (auto &update : context->scheduledNBAs) {
      uint8_t half = update.powerGuardHalf();
      if (!half || update.cancelled)
        continue;
      auto found = conditions.find(update.sequence - (half == 2));
      if (found == conditions.end() || !found->second.checked ||
          found->second.allowed || !(found->second.pending & half))
        continue;
      update.cancelled = true;
      found->second.pending &= ~half;
      if (!found->second.pending)
        conditions.erase(found);
    }
    // Preserve cursor indices and any currently borrowed queue entry.
    if (!context->schedulerDrainingNBAQueues &&
        !context->schedulerApplyingNativeUpdate && !context->observerDepth)
      while (!context->scheduledNBAs.empty() &&
             context->scheduledNBAs.back().cancelled &&
             !context->scheduledNBAs.back().retainedAutomaticID)
        context->scheduledNBAs.pop_back();
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

bool powerNBAAllowedUnlocked(talos_rt_context *context, uint64_t sequence,
                             uint8_t half) {
  if (!context->powerNBAs) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  auto found = context->powerNBAs->conditions.find(sequence - (half == 2));
  if (found == context->powerNBAs->conditions.end()) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  auto &condition = found->second;
  auto finish = [&]() {
    bool allowed = condition.allowed;
    condition.pending &= ~half;
    if (!condition.pending)
      context->powerNBAs->conditions.erase(found);
    return allowed;
  };
  if (condition.checked)
    return finish();
  condition.checked = true;
  auto &guard = condition.guard;
  for (auto epoch :
       {std::pair{guard.domain_epoch_handle, guard.domain_epoch},
        std::pair{guard.strategy_epoch_handle, guard.strategy_epoch}}) {
    uint64_t current = 0;
    talos_rt_status status = talos_rt_v1_native_state_load_plane(
        context, condition.globalValue, condition.globalBitCount, epoch.first,
        64, 0, 0, reinterpret_cast<uint8_t *>(&current));
    if (status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return finish();
    }
    if (current != epoch.second)
      return finish();
  }
  const auto *descriptor =
      findObserverDescriptor(context->execution, guard.evaluator);
  if (!descriptor || descriptor->capture_count ||
      descriptor->result_width != 1 || descriptor->flags) {
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
    return finish();
  }
  if (context->observerDepth >= 256) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return finish();
  }
  uint64_t value = 0, unknown = 0;
  talos_rt_status status = TALOS_RT_TIER_UNAVAILABLE;
  bool previousCanonicalPlane = context->observerForcesCanonicalPlane;
  context->observerForcesCanonicalPlane = true;
  ++context->observerDepth;
  if (context->nativeStateSpecializationFast)
    *context->nativeStateSpecializationFast = 0;
  {
    ContextCallbackUnlock unlock(context);
    TALOS_RT_TRY {
      if ((context->execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) ||
          !descriptor->native_evaluator) {
        if (descriptor->bytecode_function != TALOS_RT_OBSERVER_NO_BYTECODE)
          status = talos_rt_execute_design_observer(
              *context->execution, context, descriptor->bytecode_function,
              nullptr, 0, &value, &unknown, 1);
      } else {
        NativeWriterScope writer(context, NativeWriter::Open);
        status = descriptor->native_evaluator(context, nullptr, 0, &value,
                                              &unknown, 1);
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  }
  --context->observerDepth;
  context->observerForcesCanonicalPlane = previousCanonicalPlane;
  if (context->nativeStateSpecializationFast)
    refreshNativeStaticSpecializationFastUnlocked(context);
  if (status != TALOS_RT_OK)
    context->schedulerStatus = status;
  condition.allowed = status == TALOS_RT_OK &&
                      context->schedulerStatus == TALOS_RT_OK && (value & 1) &&
                      !(unknown & 1);
  return finish();
}

// Power-only staging leaves the ordinary NBA queue's hot path unchanged.
// A view publishes one entry; a retained pair shares one decision across two.
static talos_rt_status
enqueuePowerNBA(talos_rt_context *context, uint8_t *valuePlane,
                uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t backing,
                uint64_t visible, uint64_t width, uint64_t delay,
                const uint8_t *value, const uint8_t *unknown,
                const talos_rt_power_nba_guard_v1 *guard, uint64_t viewRoot = 0,
                uint64_t viewRootWidth = 0, uint64_t sourceOffset = 0) {
  const size_t count = viewRootWidth ? 1 : 2;
  std::array<uint64_t, 2> offsets{backing, visible};
  if (!context || !guard || !valuePlane || !value || !width ||
      width > UINT64_MAX - 7 || sourceOffset > UINT64_MAX - width ||
      (unknownPlane && !unknown))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->execution)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (planeBitCount != context->execution->state_bit_count)
      return TALOS_RT_LAYOUT_MISMATCH;
    // The compiler rejects this feature before constructing an AOT plan.
    // Public callers must not bypass that ownership boundary either.
    if (context->nativeSchedulePlan)
      return TALOS_RT_TIER_UNAVAILABLE;
    const auto *descriptor =
        findObserverDescriptor(context->execution, guard->evaluator);
    if (!descriptor || descriptor->capture_count ||
        descriptor->result_width != 1 || descriptor->flags)
      return TALOS_RT_INVALID_DESIGN;
    if (((context->execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) ||
         !descriptor->native_evaluator) &&
        descriptor->bytecode_function == TALOS_RT_OBSERVER_NO_BYTECODE)
      return TALOS_RT_TIER_UNAVAILABLE;
    if (context->nextSchedulerSequence == 0 ||
        count > UINT64_MAX - context->nextSchedulerSequence)
      return TALOS_RT_OUT_OF_RESOURCES;
    auto validate = [&](uint64_t handle, uint64_t bits,
                        bool whole) -> talos_rt_status {
      uint32_t id = 0;
      int64_t offset = 0;
      bool bounded = decodeNativeStatic(handle, id, offset);
      if (!bounded && !decodeNativeGlobal(handle, offset))
        return TALOS_RT_INVALID_HANDLE;
      if (bounded) {
        auto *state = findNativeStaticState(context, id);
        if (!state || offset < 0 || uint64_t(offset) > state->bitWidth ||
            bits > state->bitWidth - uint64_t(offset) ||
            (whole && (offset != 0 || state->bitWidth != bits)))
          return TALOS_RT_INVALID_HANDLE;
      }
      return talos_rt_vpi_state_validate(context, handle, bits);
    };
    if (viewRootWidth) {
      auto status = validate(viewRoot, viewRootWidth, true);
      if (status != TALOS_RT_OK)
        return status;
    }
    for (size_t index = 0; index != count; ++index) {
      auto status = validate(offsets[index], width, !viewRootWidth);
      if (status != TALOS_RT_OK)
        return status;
    }
    for (uint64_t epoch :
         {guard->domain_epoch_handle, guard->strategy_epoch_handle}) {
      auto status = validate(epoch, 64, true);
      if (status != TALOS_RT_OK)
        return status;
    }
    uint32_t region = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
    if (region == UINT32_MAX)
      return TALOS_RT_INVALID_LIFECYCLE;
    UpdateOrder order;
    if (auto status = UpdateOrder::ask(context, region, delay,
                                       UpdateOrder::Target::Variable, order);
        status != TALOS_RT_OK)
      return status;
    uint64_t byteCount = (width + 7) / 8;
    if (byteCount > SIZE_MAX)
      return TALOS_RT_INVALID_ARGUMENT;
    // Prepare every payload before publishing any entry. Persistent roots
    // need no automatic-state lifetime bookkeeping.
    std::array<ScheduledNBA, 2> updates;
    for (size_t index = 0; index != count; ++index) {
      auto &update = updates[index];
      update.valuePlane = valuePlane;
      update.unknownPlane = unknownPlane;
      update.planeBitCount = planeBitCount;
      update.bitOffset = offsets[index];
      update.bitWidth = width;
      update.execRegion = region;
      update.dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
      update.commitGuard =
          index == 0 ? NBACommitGuard::PowerFirst : NBACommitGuard::PowerSecond;
      update.inlinePacked = width <= 64;
      if (update.inlinePacked) {
        update.inlineValue = loadPackedBytes(value, sourceOffset, width);
        if (unknownPlane)
          update.inlineUnknown = loadPackedBytes(unknown, sourceOffset, width);
      } else if (sourceOffset == 0) {
        update.value.assign(value, value + static_cast<size_t>(byteCount));
        if (unknownPlane)
          update.unknown.assign(unknown,
                                unknown + static_cast<size_t>(byteCount));
      } else {
        update.value.assign(static_cast<size_t>(byteCount), 0);
        if (unknownPlane)
          update.unknown.assign(static_cast<size_t>(byteCount), 0);
        for (uint64_t bit = 0; bit != width; ++bit) {
          setByteBit(update.value.data(), bit,
                     byteBit(value, sourceOffset + bit));
          if (unknownPlane)
            setByteBit(update.unknown.data(), bit,
                       byteBit(unknown, sourceOffset + bit));
        }
      }
    }
    auto &queue = context->scheduledNBAs;
    if (queue.max_size() - queue.size() < count)
      return TALOS_RT_OUT_OF_RESOURCES;
    size_t required = queue.size() + count;
    if (queue.capacity() < required) {
      // Preserve geometric growth; exact reservation for every pair is
      // quadratic when a clock activation updates many retained registers.
      size_t grown = queue.capacity() <= queue.max_size() / 2
                         ? queue.capacity() * 2
                         : queue.max_size();
      queue.reserve(std::max(required, grown));
    }
    if (!context->powerNBAs)
      context->powerNBAs = std::make_unique<PowerNBAFeatureState>();
    std::array<UpdateNumber, 2> numbers;
    for (size_t index = 0; index != count; ++index)
      numbers[index] = order.next(context);
    auto &conditions = context->powerNBAs->conditions;
    auto [entry, inserted] = conditions.try_emplace(numbers.front());
    if (!inserted)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto &condition = entry->second;
    condition.globalValue = valuePlane;
    condition.globalBitCount = planeBitCount;
    condition.guard = *guard;
    condition.pending = count == 1 ? 1 : 3;
    static_assert(std::is_nothrow_move_constructible_v<ScheduledNBA>);
    for (size_t index = 0; index != count; ++index) {
      updates[index].sequence = numbers[index];
      context->enqueueNBA(std::move(updates[index]));
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status talos_rt_v1_power_nba_after(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t backing, uint64_t visible, uint64_t width,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown,
    const talos_rt_power_nba_guard_v1 *guard) {
  return enqueuePowerNBA(context, valuePlane, unknownPlane, planeBitCount,
                         backing, visible, width, delay, value, unknown, guard);
}

extern "C" talos_rt_status talos_rt_v1_power_nba_view(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t root, uint64_t rootWidth, int64_t start,
    int64_t lower, int64_t upper, uint32_t valid, uint64_t sourceWidth,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown,
    const talos_rt_power_nba_guard_v1 *guard) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!valid)
    return TALOS_RT_OK;
  if (!rootWidth || rootWidth > INT64_MAX || !sourceWidth ||
      sourceWidth > UINT64_MAX - 7 || (sourceWidth + 7) / 8 > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  // IEEE 1800-2023 11.5.1/7.4.5: keep the full ancestor intersection and
  // widened arithmetic. An invalid parent window cannot be revived by a
  // later selection, and negative/huge starts cannot wrap to a valid write.
  __int128 begin = std::max<__int128>({0, lower, start});
  __int128 end = std::min<__int128>(
      {rootWidth, upper, static_cast<__int128>(start) + sourceWidth});
  if (begin >= end)
    return TALOS_RT_OK;
  uint64_t offset = static_cast<uint64_t>(begin - start);
  uint64_t width = static_cast<uint64_t>(end - begin);
  uint64_t target = talos_rt_stable_handle_offset(root, int64_t(begin));
  if (target == UINT64_MAX)
    return TALOS_RT_INVALID_HANDLE;
  return enqueuePowerNBA(context, valuePlane, unknownPlane, planeBitCount,
                         target, target, width, delay, value, unknown, guard,
                         root, rootWidth, offset);
}

extern "C" talos_rt_status
talos_rt_v1_power_nba(talos_rt_context *context, uint8_t *valuePlane,
                      uint8_t *unknownPlane, uint64_t planeBitCount,
                      uint64_t backing, uint64_t visible, uint64_t width,
                      const uint8_t *value, const uint8_t *unknown,
                      const talos_rt_power_nba_guard_v1 *guard) {
  return talos_rt_v1_power_nba_after(context, valuePlane, unknownPlane,
                                     planeBitCount, backing, visible, width, 0,
                                     value, unknown, guard);
}

static talos_rt_status packedSliceNBA(
    talos_rt_context *context, bool driver, uint8_t *valuePlane,
    uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t baseHandle,
    uint64_t baseBitWidth, int64_t lowBit, uint32_t lowBitValid,
    uint64_t sourceBitWidth, uint64_t delay, uint64_t staticSite,
    uint64_t clockingOutput, const uint8_t *value, const uint8_t *unknown) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!lowBitValid || baseHandle == UINT64_MAX)
    return TALOS_RT_OK;
  if (baseBitWidth == 0 || sourceBitWidth == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  __int128 low = lowBit;
  __int128 first = std::max<__int128>(0, -low);
  __int128 last = std::min<__int128>(sourceBitWidth,
                                     static_cast<__int128>(baseBitWidth) - low);
  if (first >= last)
    return TALOS_RT_OK;
  __int128 destinationOffset = low + first;
  if (destinationOffset < 0 || destinationOffset > INT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t selectedWidth = static_cast<uint64_t>(last - first);
  uint64_t sourceOffset = static_cast<uint64_t>(first);
  if (sourceOffset > sourceBitWidth ||
      selectedWidth > sourceBitWidth - sourceOffset)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t destination = talos_rt_stable_handle_offset(
      baseHandle, static_cast<int64_t>(destinationOffset));
  if (destination == UINT64_MAX)
    return TALOS_RT_INVALID_HANDLE;
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      destination, selectedWidth, delay, value, unknown,
                      NBAPayload::Packed, staticSite, driver, clockingOutput,
                      sourceOffset);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_packed_slice_nba(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t baseHandle, uint64_t baseBitWidth,
    int64_t lowBit, uint32_t lowBitValid, uint64_t sourceBitWidth,
    uint64_t delay, uint64_t staticSite, uint64_t clockingOutput,
    const uint8_t *value, const uint8_t *unknown) {
  return packedSliceNBA(context, /*driver=*/false, valuePlane, unknownPlane,
                        planeBitCount, baseHandle, baseBitWidth, lowBit,
                        lowBitValid, sourceBitWidth, delay, staticSite,
                        clockingOutput, value, unknown);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_driver_packed_slice_nba(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t baseHandle, uint64_t baseBitWidth,
    int64_t lowBit, uint32_t lowBitValid, uint64_t sourceBitWidth,
    uint64_t delay, uint64_t staticSite, uint64_t clockingOutput,
    const uint8_t *value, const uint8_t *unknown) {
  if (!context || (!unknownPlane && !context->twoState()))
    return TALOS_RT_INVALID_ARGUMENT;
  std::vector<uint8_t> known;
  if (!unknown) {
    if (sourceBitWidth > UINT64_MAX - 7)
      return TALOS_RT_INVALID_ARGUMENT;
    TALOS_RT_TRY { known.resize((sourceBitWidth + 7) / 8); }
    TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
    unknown = known.data();
  }
  return packedSliceNBA(context, /*driver=*/true, valuePlane, unknownPlane,
                        planeBitCount, baseHandle, baseBitWidth, lowBit,
                        lowBitValid, sourceBitWidth, delay, staticSite,
                        clockingOutput, value, unknown);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_driver_nba(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown) {
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      bitOffset, bitWidth, delay, value, unknown,
                      NBAPayload::Packed, UINT64_MAX, true);
}

// Only a delayed put needs to find overlapping targets. Prepare all splits
// before removing any event, so allocation failure leaves the calendar intact.
void talos_rt_context::cancelContinuousTarget(uint64_t start, uint64_t width,
                                              std::optional<uint64_t> after) {
  if (!width || continuousAssignments.empty())
    return;
  std::vector<std::pair<ContinuousAssignmentState *, std::vector<ScheduledNBA>>>
      edits;
  for (auto &[key, first] : scheduledInertialPathNBAs) {
    if (!first.continuousUpdate || (after && first.dueTime <= *after))
      continue;
    auto &pending = continuousAssignments.at(first.inertialSite);
    auto overlaps = [&](const ScheduledNBA &leaf) {
      return !leaf.driver && leaf.packedPlaneBit < start + width &&
             start < leaf.packedPlaneBit + leaf.bitWidth;
    };
    if (!overlaps(first) && std::none_of(pending.additional.begin(),
                                         pending.additional.end(), overlaps))
      continue;
    auto &remaining =
        edits.emplace_back(&pending, std::vector<ScheduledNBA>{}).second;
    auto keep = [&](const ScheduledNBA &leaf) {
      if (!overlaps(leaf)) {
        remaining.push_back(leaf);
        return;
      }
      auto slice = [&](uint64_t low, uint64_t size) {
        auto &part = remaining.emplace_back(leaf);
        part.bitOffset = nativeHandleOffset(leaf.bitOffset, low);
        part.packedPlaneBit += low;
        part.bitWidth = size;
        part.inlinePacked = size <= 64;
        if (leaf.inlinePacked) {
          part.inlineValue = (leaf.inlineValue >> low) & packedWidthMask(size);
          part.inlineUnknown =
              (leaf.inlineUnknown >> low) & packedWidthMask(size);
        } else {
          auto slicePlane = [&](std::vector<uint8_t> &plane, uint64_t &word) {
            if (plane.empty())
              return;
            if (part.inlinePacked) {
              word = loadPackedBytes(plane.data(), low, size);
              plane.clear();
              return;
            }
            // The surviving interval moves toward bit zero.
            for (uint64_t bit = 0; bit < size; bit += 64) {
              auto n = std::min<uint64_t>(64, size - bit);
              storePackedBytes(plane.data(), bit, n,
                               loadPackedBytes(plane.data(), bit + low, n));
            }
            plane.resize((size + 7) / 8);
          };
          slicePlane(part.value, part.inlineValue);
          slicePlane(part.unknown, part.inlineUnknown);
        }
      };
      if (leaf.packedPlaneBit < start)
        slice(0, start - leaf.packedPlaneBit);
      if (leaf.packedPlaneBit + leaf.bitWidth > start + width) {
        auto low = start + width - leaf.packedPlaneBit;
        slice(low, leaf.bitWidth - low);
      }
    };
    keep(first);
    for (auto &leaf : pending.additional)
      keep(leaf);
  }
  for (auto &[pending, remaining] : edits) {
    if (remaining.empty()) {
      scheduledInertialPathNBAs.erase(*pending->event);
      pending->event.reset();
      pending->additional.clear();
      continue;
    }
    auto &first = (*pending->event)->second;
    auto &replacement = remaining.front();
    replacement.execRegion = first.execRegion;
    replacement.dueTime = first.dueTime;
    replacement.sequence = first.sequence;
    replacement.inertialSite = first.inertialSite;
    first = std::move(replacement);
    remaining.erase(remaining.begin());
    pending->additional = std::move(remaining);
  }
}

// Establish the unforced contribution without touching visible state (a
// startup callback may already have deposited a value or forced the target).
static void seedContinuousHistory(talos_rt_context *context, uint64_t at,
                                  uint64_t width, bool fourState) {
  context->ensureContinuousHistory();
  uint64_t mask = packedWidthMask(width);
  uint64_t retained = loadPackedBits(context->continuousMask, at, width);
  if (retained == mask)
    return;
  if (fourState)
    storePackedBits(context->continuousUnknown, at, width,
                    loadPackedBits(context->continuousUnknown, at, width) |
                        (mask & ~retained));
  storePackedBits(context->continuousMask, at, width, mask);
}

static uint32_t inertialRealWidth(uint32_t flags) {
  return flags & TALOS_RT_INERTIAL_DRIVER_REAL32   ? 32
         : flags & TALOS_RT_INERTIAL_DRIVER_REAL64 ? 64
                                                   : 0;
}

static bool validRealFlags(uint32_t flags, uint64_t width) {
  return (!(flags & TALOS_RT_INERTIAL_DRIVER_REAL32) || width == 32) &&
         (!(flags & TALOS_RT_INERTIAL_DRIVER_REAL64) || width == 64);
}

static const NativeStaticState *inertialState(const talos_rt_context *context,
                                              uint32_t id, uint64_t bits) {
  const auto *state = findNativeStaticState(context, id);
  if (!state || state->bitOffset > bits ||
      state->bitWidth > bits - state->bitOffset)
    return nullptr;
  return state;
}

static uint64_t inertialDeadline(uint64_t now, uint64_t delay) {
  return delay > UINT64_MAX - now ? UINT64_MAX : now + delay;
}

// The last converted RHS survives both delivery and VPI cancellation. A
// release can explicitly invalidate a dormant sample before reevaluation.
extern "C" talos_rt_status talos_rt_v1_scheduler_continuous_update(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t codeUnit, uint32_t component,
    uint32_t homeRegion, uint64_t delay,
    const talos_rt_continuous_leaf_v1 *leaves, uint64_t count) {
  if (!context || !context->execution || !leaves || !count ||
      codeUnit == UINT64_MAX || !valuePlane ||
      (homeRegion != TALOS_RT_REGION_ACTIVE &&
       homeRegion != TALOS_RT_REGION_REACTIVE) ||
      planeBitCount != context->execution->state_bit_count)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    InertialDriverSite site{codeUnit, component};
    auto &assignment = context->continuousAssignments[site];
    auto &sample = assignment.sample;
    bool same = !sample.empty();
    if (!same)
      sample.resize(count);
    if (sample.size() != count)
      return TALOS_RT_INVALID_ARGUMENT;
    bool changed = false;
    uint64_t targets = 0;
    for (uint64_t i = 0; i < count; ++i) {
      const auto &input = leaves[i];
      bool ignored = input.handle == UINT64_MAX;
      if (!ignored)
        ++targets;
      if (!targets || (!ignored && targets != i + 1))
        return TALOS_RT_INVALID_ARGUMENT;
      auto &leaf = sample[i];
      uint32_t flags = input.flags;
      leaf.continuousUpdate = true;
      leaf.driver = flags & TALOS_RT_CONTINUOUS_DRIVER;
      leaf.deferDriverResolution =
          flags & TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION;
      leaf.publishDriverTransition =
          flags & TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW;
      leaf.realWidth = inertialRealWidth(flags);
      if (!input.value || !input.width || (input.unknown && !unknownPlane) ||
          (flags & ~(TALOS_RT_CONTINUOUS_DRIVER |
                     TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION |
                     TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW |
                     TALOS_RT_INERTIAL_DRIVER_REAL32 |
                     TALOS_RT_INERTIAL_DRIVER_REAL64)) ||
          (!leaf.driver &&
           (leaf.deferDriverResolution || leaf.publishDriverTransition)) ||
          (ignored && leaf.driver) || (leaf.realWidth && input.unknown) ||
          !validRealFlags(flags, input.width))
        return TALOS_RT_INVALID_ARGUMENT;
      // Static references have an invariant layout. Resolve and seed each
      // new window once, while refreshing the plane bindings on every call.
      bool known =
          leaf.bitOffset == input.handle && leaf.bitWidth == input.width;
      same &= known;
      uint64_t start = leaf.packedPlaneBit;
      if (ignored) {
        leaf.bitOffset = input.handle;
        leaf.bitWidth = input.width;
      } else if (!known || leaf.driver) {
        uint32_t id;
        int64_t offset;
        if (!decodeNativeStatic(input.handle, id, offset) || offset < 0)
          return TALOS_RT_INVALID_HANDLE;
        const auto *state = inertialState(context, id, planeBitCount);
        if (!state || uint64_t(offset) > state->bitWidth ||
            input.width > state->bitWidth - uint64_t(offset))
          return TALOS_RT_INVALID_HANDLE;
        start = state->bitOffset + offset;
        leaf.bitOffset = input.handle;
        leaf.bitWidth = input.width;
        leaf.packedPlaneBit = start;
      }
      leaf.valuePlane = valuePlane;
      leaf.unknownPlane = unknownPlane;
      leaf.planeBitCount = planeBitCount;
      leaf.inlinePacked = input.width <= 64;
      if (!leaf.inlinePacked) {
        leaf.value.resize((input.width + 7) / 8);
        if (input.unknown)
          leaf.unknown.resize(leaf.value.size());
      }
      for (uint64_t bit = 0; bit < input.width; bit += 64) {
        uint64_t width = std::min<uint64_t>(64, input.width - bit);
        uint64_t at = start + bit;
        uint64_t value = loadPackedBytes(input.value, bit, width);
        uint64_t unknown = loadPackedBytes(input.unknown, bit, width);
        auto equal = [&](uint64_t v, uint64_t u) {
          return equalInertialBits(v, value, leaf.realWidth) && u == unknown;
        };
        if (leaf.inlinePacked) {
          same = same && equal(leaf.inlineValue, leaf.inlineUnknown);
          leaf.inlineValue = value;
          leaf.inlineUnknown = unknown;
        } else {
          same =
              same && equal(loadPackedBytes(leaf.value.data(), bit, width),
                            loadPackedBytes(leaf.unknown.data(), bit, width));
          storePackedBytes(leaf.value.data(), bit, width, value);
          if (input.unknown)
            storePackedBytes(leaf.unknown.data(), bit, width, unknown);
        }
        if (ignored)
          continue;
        uint64_t v = leaf.driver
                         ? loadPackedBytes(valuePlane, at, width)
                         : loadPackedBits(context->stateValue, at, width);
        uint64_t u = leaf.driver
                         ? loadPackedBytes(unknownPlane, at, width)
                         : loadPackedBits(context->stateUnknown, at, width);
        if (!leaf.driver) {
          if (!known)
            seedContinuousHistory(context, at, width, input.unknown != nullptr);
          // Deposits change the effective LHS. Only overridden bits need
          // the hidden contribution instead of the current visible value.
          uint64_t held = 0;
          if (!context->forceMask.empty())
            held |= loadPackedBits(context->forceMask, at, width);
          if (!context->assignMask.empty())
            held |= loadPackedBits(context->assignMask, at, width);
          if (held) {
            v = (v & ~held) |
                (loadPackedBits(context->continuousValue, at, width) & held);
            u = (u & ~held) |
                (loadPackedBits(context->continuousUnknown, at, width) & held);
          }
        }
        changed |= !equal(v, u);
      }
    }
    auto &calendar = context->scheduledInertialPathNBAs;
    auto &event = assignment.event;
    auto decision = decideInertial(event.has_value(), same, changed);
    if (decision == InertialDecision::Keep)
      return TALOS_RT_OK;
    if (decision == InertialDecision::Reject) {
      if (event) {
        calendar.erase(*event);
        event.reset();
        assignment.additional.clear();
      }
      return TALOS_RT_OK;
    }
    if (!context->nextSchedulerSequence ||
        context->nextSchedulerSequence == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    auto &first = sample.front();
    first.inertialSite = site;
    first.sequence = UpdateOrder::withoutCaptures(context);
    first.execRegion = homeRegion;
    first.dueTime = inertialDeadline(context->schedulerTime,
                                     context->saifReferenceModel ? 0 : delay);
    if (targets > 1 || !assignment.additional.empty())
      assignment.additional.assign(sample.begin() + 1,
                                   sample.begin() + targets);
    InertialKey key{first.dueTime, first.sequence, homeRegion};
    auto next = calendar.emplace(key, first).first;
    // Activity belongs to the issued event, never to the reusable RHS sample.
    if (context->saif) {
      talos_rt_saif_event_issued_unlocked(context, next->second);
      for (auto &leaf : assignment.additional)
        talos_rt_saif_event_issued_unlocked(context, leaf);
    }
    if (decision == InertialDecision::Replace)
      calendar.erase(*event);
    event = next;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_driver(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t codeUnit, uint32_t component, uint32_t flags, uint64_t riseDelay,
    uint64_t fallDelay, uint64_t turnoffDelay, const uint8_t *value,
    const uint8_t *unknown) {
  if (context && context->saifReferenceModel)
    riseDelay = fallDelay = turnoffDelay = 0;
  if (!context || !context->execution || !valuePlane || bitWidth == 0 ||
      codeUnit == UINT64_MAX ||
      (flags & ~(TALOS_RT_INERTIAL_DRIVER_VECTOR_DELAY |
                 TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION |
                 TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW |
                 TALOS_RT_INERTIAL_DRIVER_REAL32 |
                 TALOS_RT_INERTIAL_DRIVER_REAL64)) != 0 ||
      !validRealFlags(flags, bitWidth) ||
      ((flags & (TALOS_RT_INERTIAL_DRIVER_REAL32 |
                 TALOS_RT_INERTIAL_DRIVER_REAL64)) != 0 &&
       ((flags & TALOS_RT_INERTIAL_DRIVER_VECTOR_DELAY) == 0 ||
        riseDelay != fallDelay || riseDelay != turnoffDelay)))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!validInertialStatePlanesUnlocked(context, valuePlane, unknownPlane,
                                          planeBitCount))
      return TALOS_RT_INVALID_HANDLE;
    InertialDriverSite site{codeUnit, component};
    auto cancelPending = [&] {
      context->scheduledNBAs.erase(
          std::remove_if(
              context->scheduledNBAs.begin(), context->scheduledNBAs.end(),
              [&](const ScheduledNBA &update) {
                if (context->saif && update.inertialSite == site &&
                    bitOffset != UINT64_MAX)
                  talos_rt_saif_reject_pulse_unlocked(
                      context, update, bitOffset, bitWidth, value, unknown);
                return update.inertialSite == site;
              }),
          context->scheduledNBAs.end());
      context->inertialDriverPending.erase(site);
    };
    // Dynamic driver selections use the invalid handle as a no-drive value.
    // Re-evaluation still rejects an older pulse from this assignment site.
    if (bitOffset == UINT64_MAX) {
      cancelPending();
      return TALOS_RT_OK;
    }

    uint32_t staticID = 0;
    int64_t offset = 0;
    uint64_t rootHandle = bitOffset;
    bool boundedStatic = decodeNativeStatic(bitOffset, staticID, offset);
    if (!boundedStatic && !decodeNativeGlobal(bitOffset, offset))
      return TALOS_RT_INVALID_HANDLE;
    const NativeStaticState *state =
        boundedStatic ? inertialState(context, staticID, planeBitCount)
                      : nullptr;
    if (boundedStatic && !state)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t availableWidth = boundedStatic ? state->bitWidth : planeBitCount;
    __int128 firstWide = std::max<__int128>(0, -static_cast<__int128>(offset));
    __int128 lastWide = std::min<__int128>(
        bitWidth, static_cast<__int128>(availableWidth) - offset);
    if (firstWide >= lastWide) {
      cancelPending();
      return TALOS_RT_OK;
    }
    uint64_t sourceFirst = static_cast<uint64_t>(firstWide);
    uint64_t selectedWidth = static_cast<uint64_t>(lastWide - firstWide);
    bool realValue = (flags & (TALOS_RT_INERTIAL_DRIVER_REAL32 |
                               TALOS_RT_INERTIAL_DRIVER_REAL64)) != 0;
    // A real is one atomic user-defined-net value (6.6.7), never a clipped
    // packed slice. Continuous assignments to a UDNT also admit one delay
    // only (10.3.3), which the validation above preserves in this ABI.
    if (realValue && (sourceFirst != 0 || selectedWidth != bitWidth))
      return TALOS_RT_INVALID_HANDLE;
    __int128 selectedOffsetWide = static_cast<__int128>(offset) + firstWide;
    if (selectedOffsetWide < 0 || selectedOffsetWide > INT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    int64_t selectedOffset = static_cast<int64_t>(selectedOffsetWide);
    uint64_t selectedHandle =
        sourceFirst
            ? nativeHandleOffset(rootHandle, static_cast<int64_t>(sourceFirst))
            : rootHandle;
    if (selectedHandle == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t byteCount = (bitWidth - 1) / 8 + 1;
    if (!value || (unknownPlane && !unknown) ||
        byteCount > std::numeric_limits<size_t>::max())
      return TALOS_RT_INVALID_ARGUMENT;

    uint64_t selectedBytes = (selectedWidth - 1) / 8 + 1;
    std::vector<uint8_t> targetValue(static_cast<size_t>(selectedBytes), 0);
    // Keep pending-target identity independent of whether a two-state caller
    // omitted its physically all-zero unknown plane.
    std::vector<uint8_t> targetUnknown(static_cast<size_t>(selectedBytes), 0);
    for (uint64_t bit = 0; bit != selectedWidth; ++bit) {
      if (byteBit(value, sourceFirst + bit))
        setByteBit(targetValue.data(), bit, true);
      if (unknownPlane && byteBit(unknown, sourceFirst + bit))
        setByteBit(targetUnknown.data(), bit, true);
    }
    bitOffset = selectedHandle;
    bitWidth = selectedWidth;
    offset = selectedOffset;
    auto pending = context->inertialDriverPending.find(site);
    bool hasPending = pending != context->inertialDriverPending.end();
    auto matches = [&](const InertialDriverPending &previous) {
      if (previous.destination != bitOffset || previous.width != bitWidth ||
          previous.unknown != targetUnknown)
        return false;
      if (!realValue)
        return previous.value == targetValue;
      return equalInertialBits(
          loadPackedBytes(previous.value.data(), 0, bitWidth),
          loadPackedBytes(targetValue.data(), 0, bitWidth),
          inertialRealWidth(flags));
    };
    if (hasPending && matches(pending->second))
      return TALOS_RT_OK;

    auto currentBit = [&](bool unknownBit, uint64_t bit) {
      uint64_t absolute = (boundedStatic ? state->bitOffset : 0) +
                          static_cast<uint64_t>(offset) + bit;
      // The value plane is required. An absent unknown plane represents
      // all zeroes. A four-state caller supplies its live unknown plane
      // even when the new contribution is a two-state value.
      const uint8_t *plane = unknownBit ? unknownPlane : valuePlane;
      return byteBit(plane, absolute);
    };
    auto delayFor = [&](bool newValue, bool newUnknown) {
      if (!newUnknown)
        return newValue ? riseDelay : fallDelay;
      return newValue ? turnoffDelay
                      : std::min({riseDelay, fallDelay, turnoffDelay});
    };
    auto enqueue = [&](uint64_t first, uint64_t width, uint64_t delay) {
      if (context->nextSchedulerSequence == 0 ||
          context->nextSchedulerSequence == UINT64_MAX)
        return false;
      ScheduledNBA update;
      if (context->saif) {
        update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
        update.saifInputTime = context->schedulerTime;
      }
      update.valuePlane = valuePlane;
      update.unknownPlane = unknownPlane;
      update.planeBitCount = planeBitCount;
      update.bitOffset =
          boundedStatic
              ? talos::designbytecode::encodeStaticHandle(
                    staticID,
                    static_cast<int64_t>(static_cast<uint64_t>(offset) + first))
              : nativeHandleOffset(rootHandle, static_cast<int64_t>(first));
      update.bitWidth = width;
      update.driver = true;
      update.deferDriverResolution =
          (flags & TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION) != 0;
      update.publishDriverTransition =
          (flags & TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW) != 0;
      update.realWidth = inertialRealWidth(flags);
      update.execRegion = TALOS_RT_REGION_ACTIVE;
      update.sequence = UpdateOrder::withoutCaptures(context);
      update.dueTime = inertialDeadline(context->schedulerTime, delay);
      update.inertialSite = site;
      // Vector events already have a clipped, zero-padded capture. Only
      // independently delayed bits need a projection from it.
      if (flags & TALOS_RT_INERTIAL_DRIVER_VECTOR_DELAY) {
        update.value = targetValue;
        if (unknownPlane)
          update.unknown = targetUnknown;
      } else {
        update.inlinePacked = true;
        update.inlineValue = byteBit(targetValue.data(), first);
        update.inlineUnknown = byteBit(targetUnknown.data(), first);
      }
      if (context->saif)
        talos_rt_saif_event_issued_unlocked(context, update);
      context->enqueueNBA(std::move(update));
      return true;
    };

    if (hasPending)
      cancelPending();
    uint64_t scheduled = 0;
    if ((flags & TALOS_RT_INERTIAL_DRIVER_VECTOR_DELAY) != 0) {
      bool changed = false;
      bool newZero = true;
      bool newHighZ = true;
      if (realValue) {
        uint64_t oldBits = 0;
        uint64_t newBits = loadPackedBytes(targetValue.data(), 0, bitWidth);
        for (uint64_t bit = 0; bit != bitWidth; ++bit)
          oldBits |= static_cast<uint64_t>(currentBit(false, bit)) << bit;
        changed =
            !equalInertialBits(oldBits, newBits, inertialRealWidth(flags));
      } else {
        for (uint64_t bit = 0; bit != bitWidth; ++bit) {
          bool oldValue = currentBit(false, bit);
          bool oldUnknown = currentBit(true, bit);
          bool newValue = byteBit(targetValue.data(), bit);
          bool newUnknown = byteBit(targetUnknown.data(), bit);
          changed |= oldValue != newValue || oldUnknown != newUnknown;
          newZero &= !newUnknown && !newValue;
          newHighZ &= newUnknown && newValue;
        }
      }
      if (changed) {
        uint64_t delay = realValue  ? riseDelay
                         : newHighZ ? turnoffDelay
                         : newZero  ? fallDelay
                                    : riseDelay;
        if (!enqueue(0, bitWidth, delay))
          return TALOS_RT_OUT_OF_RESOURCES;
        scheduled = 1;
      }
    } else {
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        bool newValue = byteBit(targetValue.data(), bit);
        bool newUnknown = byteBit(targetUnknown.data(), bit);
        scheduled += currentBit(false, bit) != newValue ||
                     currentBit(true, bit) != newUnknown;
      }
      if (scheduled != 0 && (context->nextSchedulerSequence == 0 ||
                             static_cast<__uint128_t>(scheduled) >
                                 static_cast<__uint128_t>(UINT64_MAX) -
                                     context->nextSchedulerSequence))
        return TALOS_RT_OUT_OF_RESOURCES;
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        bool newValue = byteBit(targetValue.data(), bit);
        bool newUnknown = byteBit(targetUnknown.data(), bit);
        if (currentBit(false, bit) == newValue &&
            currentBit(true, bit) == newUnknown)
          continue;
        if (!enqueue(bit, 1, delayFor(newValue, newUnknown)))
          return TALOS_RT_OUT_OF_RESOURCES;
      }
    }
    if (scheduled != 0)
      context->inertialDriverPending.emplace(
          site,
          InertialDriverPending{bitOffset, bitWidth, std::move(targetValue),
                                std::move(targetUnknown), scheduled});
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

template <bool Storage>
static talos_rt_status schedulerInertialPath(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t codeUnit, uint32_t component, uint32_t group, uint32_t groupCount,
    uint32_t flags, uint64_t riseDelay, uint64_t fallDelay,
    uint64_t turnoffDelay, uint64_t pulseReject, uint64_t pulseError,
    const uint8_t *value, const uint8_t *unknown, const uint8_t *writeMask,
    const uint8_t *activeMask, const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask, const uint8_t *pulseTransitionMasks,
    bool nonblocking) {
  if (context && context->saifReferenceModel) {
    riseDelay = fallDelay = turnoffDelay = 0;
    if (pulseReject != UINT64_MAX)
      pulseReject = 0;
    if (pulseError != UINT64_MAX)
      pulseError = 0;
  }
  if (!context || !context->execution || !valuePlane || bitWidth == 0 ||
      codeUnit == UINT64_MAX || groupCount == 0 || group >= groupCount ||
      (flags & ~(TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION |
                 TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW |
                 TALOS_RT_INERTIAL_PATH_ON_DETECT |
                 TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED |
                 TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS)) != 0 ||
      !value || (unknownPlane && !unknown) || !activeMask || !riseMask ||
      !fallMask || !turnoffMask ||
      (((flags & TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS) != 0) !=
       (pulseTransitionMasks != nullptr)) ||
      (((pulseReject != UINT64_MAX || pulseError != UINT64_MAX ||
         (flags & (TALOS_RT_INERTIAL_PATH_ON_DETECT |
                   TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED)) != 0)) &&
       pulseTransitionMasks == nullptr) ||
      (Storage && !writeMask))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!validInertialStatePlanesUnlocked(context, valuePlane, unknownPlane,
                                          planeBitCount))
      return TALOS_RT_INVALID_HANDLE;

    uint32_t staticID = 0;
    int64_t offset = 0;
    uint64_t rootHandle = bitOffset;
    bool boundedStatic = decodeNativeStatic(bitOffset, staticID, offset);
    if (!boundedStatic && !decodeNativeGlobal(bitOffset, offset))
      return TALOS_RT_INVALID_HANDLE;
    const NativeStaticState *nativeState =
        boundedStatic ? findNativeStaticState(context, staticID) : nullptr;
    if (boundedStatic && !nativeState)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t availableWidth =
        boundedStatic ? nativeState->bitWidth : planeBitCount;
    if (offset < 0 || static_cast<uint64_t>(offset) > availableWidth ||
        bitWidth > availableWidth - static_cast<uint64_t>(offset))
      return TALOS_RT_INVALID_HANDLE;
    uint64_t selectedHandle =
        boundedStatic
            ? talos::designbytecode::encodeStaticHandle(staticID, offset)
            : rootHandle;
    if (selectedHandle == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;

    InertialDriverSite site{codeUnit, component, Storage};
    InertialPathPending &pending = context->inertialPathPending[site];
    bool pulseControlled = pulseTransitionMasks != nullptr;
    size_t bytes = static_cast<size_t>((bitWidth - 1) / 8 + 1);
    auto cancelScheduled = [&](uint64_t bit) {
      size_t index = static_cast<size_t>(bit);
      if (index >= pending.scheduledSequence.size() ||
          pending.scheduledSequence[index] == 0)
        return;
      uint64_t sequence = pending.scheduledSequence[index];
      if (context->saif) {
        auto leading = context->scheduledInertialPathNBAs.find(
            {pending.scheduledDueTime[index], sequence});
        if (leading != context->scheduledInertialPathNBAs.end())
          talos_rt_saif_reject_pulse_unlocked(context, leading->second,
                                              selectedHandle, bitWidth, value,
                                              unknown);
      }
      context->scheduledInertialPathNBAs.erase(
          {pending.scheduledDueTime[index], sequence});
      if (pending.pulseControlled) {
        auto &live = pending.liveSequences[index];
        live.erase(std::remove(live.begin(), live.end(), sequence), live.end());
      }
      pending.scheduledDueTime[index] = 0;
      pending.scheduledSequence[index] = 0;
    };
    auto resetState = [&] {
      for (uint64_t bit = 0; bit != pending.width; ++bit)
        cancelScheduled(bit);
      pending = InertialPathPending{};
      pending.destination = selectedHandle;
      pending.width = bitWidth;
      pending.pulseControlled = pulseControlled;
      pending.generation.assign(static_cast<size_t>(bitWidth), 1);
      pending.targetValue.assign(bytes, 0);
      pending.targetUnknown.assign(bytes, 0);
      pending.valid.assign(static_cast<size_t>(bitWidth), 0);
      pending.delayed.assign(static_cast<size_t>(bitWidth), 0);
      pending.needsSchedule.assign(static_cast<size_t>(bitWidth), 0);
      pending.candidateDelay.assign(static_cast<size_t>(bitWidth), UINT64_MAX);
      if (pulseControlled) {
        pending.candidatePulseReject.assign(static_cast<size_t>(bitWidth),
                                            UINT64_MAX);
        pending.candidatePulseError.assign(static_cast<size_t>(bitWidth),
                                           UINT64_MAX);
        pending.candidatePulseFlags.assign(static_cast<size_t>(bitWidth), 0);
        pending.candidateFromSymbol.assign(static_cast<size_t>(bitWidth), 0);
      }
      pending.scheduledDueTime.assign(static_cast<size_t>(bitWidth), 0);
      pending.scheduledSequence.assign(static_cast<size_t>(bitWidth), 0);
      if (pulseControlled)
        pending.liveSequences.resize(static_cast<size_t>(bitWidth));
    };
    if (group == 0) {
      if (pending.destination != selectedHandle || pending.width != bitWidth ||
          pending.pulseControlled != pulseControlled)
        resetState();
      pending.nextGroup = 0;
      pending.groupCount = groupCount;
    } else if (pending.destination != selectedHandle ||
               pending.width != bitWidth || pending.groupCount != groupCount ||
               pending.nextGroup != group ||
               pending.pulseControlled != pulseControlled)
      return TALOS_RT_INVALID_ARGUMENT;

    auto currentBit = [&](bool unknownBit, uint64_t bit) {
      uint64_t absolute = (boundedStatic ? nativeState->bitOffset : 0) +
                          static_cast<uint64_t>(offset) + bit;
      // Read the issuing planes, including prior direct stores. Only a
      // two-state image can omit the unknown plane, which then reads as zero.
      return absolute < planeBitCount &&
             byteBit(unknownBit ? unknownPlane : valuePlane, absolute);
    };
    auto commitImmediateStorage = [&](uint64_t bit, bool nextValue,
                                      bool nextUnknown) {
      uint64_t handle =
          nativeHandleOffset(selectedHandle, static_cast<int64_t>(bit));
      if (handle == UINT64_MAX)
        return TALOS_RT_INVALID_HANDLE;
      uint8_t oldValue = currentBit(false, bit) ? 1 : 0;
      uint8_t oldUnknown = currentBit(true, bit) ? 1 : 0;
      uint8_t storedValue = nextValue ? 1 : 0;
      uint8_t storedUnknown = nextUnknown ? 1 : 0;
      uint8_t changed = 0;
      talos_rt_status status = talos_rt_v1_native_state_store_plane(
          context, valuePlane, planeBitCount, handle, 1, 0, &storedValue,
          &changed);
      if (status != TALOS_RT_OK)
        return status;
      if (unknownPlane) {
        status = talos_rt_v1_native_state_store_plane(
            context, unknownPlane, planeBitCount, handle, 1, 1, &storedUnknown,
            &changed);
        if (status != TALOS_RT_OK)
          return status;
      }
      uint8_t finalValue = currentBit(false, bit) ? 1 : 0;
      uint8_t finalUnknown = currentBit(true, bit) ? 1 : 0;
      if (oldValue != finalValue || oldUnknown != finalUnknown)
        talos_rt_v1_scheduler_signal_transition(context, handle, 1, &oldValue,
                                                &oldUnknown, &finalValue,
                                                &finalUnknown);
      return context->schedulerStatus;
    };
    auto enqueueAt = [&](uint64_t bit, uint64_t dueTime, bool targetValue,
                         bool targetUnknown) {
      if constexpr (Storage)
        if (!nonblocking && dueTime == context->schedulerTime)
          return commitImmediateStorage(bit, targetValue, targetUnknown) ==
                 TALOS_RT_OK;
      if (context->nextSchedulerSequence == 0 ||
          context->nextSchedulerSequence == UINT64_MAX)
        return false;
      const uint32_t region =
          Storage && nonblocking ? TALOS_RT_REGION_NBA : TALOS_RT_REGION_ACTIVE;
      UpdateOrder order;
      if (UpdateOrder::ask(context, region, dueTime - context->schedulerTime,
                           UpdateOrder::Target::Variable, order) != TALOS_RT_OK)
        return false;
      ScheduledNBA update;
      if (context->saif) {
        update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
        update.saifInputTime = context->schedulerTime;
      }
      update.valuePlane = valuePlane;
      update.unknownPlane = unknownPlane;
      update.planeBitCount = planeBitCount;
      update.bitOffset =
          nativeHandleOffset(selectedHandle, static_cast<int64_t>(bit));
      if (update.bitOffset == UINT64_MAX)
        return false;
      update.bitWidth = 1;
      update.driver = !Storage;
      update.deferDriverResolution =
          (flags & TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION) != 0;
      update.publishDriverTransition =
          (flags & TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW) != 0;
      update.execRegion = region;
      update.sequence = order.next(context);
      update.dueTime = dueTime;
      update.inertialSite = site;
      update.commitGuard = NBACommitGuard::InertialPath;
      update.inertialPathBit = bit;
      update.inertialPathGeneration =
          pending.generation[static_cast<size_t>(bit)];
      update.inlinePacked = true;
      update.inlineValue = targetValue ? 1 : 0;
      update.inlineUnknown = targetUnknown ? 1 : 0;
      InertialKey key{update.dueTime, update.sequence};
      if (context->saif)
        talos_rt_saif_event_issued_unlocked(context, update);
      if (!context->scheduledInertialPathNBAs.emplace(key, std::move(update))
               .second)
        return false;
      pending.scheduledDueTime[static_cast<size_t>(bit)] = key.time;
      pending.scheduledSequence[static_cast<size_t>(bit)] = key.sequence;
      if (pending.pulseControlled)
        pending.liveSequences[static_cast<size_t>(bit)].push_back(key.sequence);
      return true;
    };
    auto enqueue = [&](uint64_t bit, uint64_t delay) {
      uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                             ? UINT64_MAX
                             : context->schedulerTime + delay;
      return enqueueAt(bit, dueTime, byteBit(value, bit),
                       unknownPlane && byteBit(unknown, bit));
    };

    if (group == 0) {
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        if (writeMask && !byteBit(writeMask, bit))
          continue;
        bool targetValue = byteBit(value, bit);
        bool targetUnknown = unknownPlane && byteBit(unknown, bit);
        bool active = byteBit(activeMask, bit);
        bool sameTarget =
            pending.valid[static_cast<size_t>(bit)] &&
            byteBit(pending.targetValue.data(), bit) == targetValue &&
            byteBit(pending.targetUnknown.data(), bit) == targetUnknown;
        // An unrelated path activation still presents the whole driver value.
        // Preserve a delayed bit whose target did not change instead of
        // treating its absence from this activation's mask as an immediate
        // update. Conversely, an applicable delayed path supersedes a pending
        // zero-delay outside-path update at the same scheduler time.
        bool pendingSame =
            sameTarget &&
            (Storage ? active && pending.delayed[static_cast<size_t>(bit)]
                     : pending.delayed[static_cast<size_t>(bit)] || !active);
        pending.needsSchedule[static_cast<size_t>(bit)] = 0;
        pending.candidateDelay[static_cast<size_t>(bit)] = UINT64_MAX;
        if (pending.pulseControlled) {
          pending.candidatePulseReject[static_cast<size_t>(bit)] = UINT64_MAX;
          pending.candidatePulseError[static_cast<size_t>(bit)] = UINT64_MAX;
          pending.candidatePulseFlags[static_cast<size_t>(bit)] = 0;
        }
        if (pendingSame)
          continue;
        if (pending.pulseControlled) {
          bool previousValue =
              pending.scheduledSequence[static_cast<size_t>(bit)] != 0
                  ? byteBit(pending.targetValue.data(), bit)
                  : currentBit(false, bit);
          bool previousUnknown =
              pending.scheduledSequence[static_cast<size_t>(bit)] != 0
                  ? byteBit(pending.targetUnknown.data(), bit)
                  : currentBit(true, bit);
          pending.candidateFromSymbol[static_cast<size_t>(bit)] =
              previousUnknown ? (previousValue ? 3 : 2)
                              : (previousValue ? 1 : 0);
        }
        setByteBit(pending.targetValue.data(), bit, targetValue);
        setByteBit(pending.targetUnknown.data(), bit, targetUnknown);
        bool differs = currentBit(false, bit) != targetValue ||
                       currentBit(true, bit) != targetUnknown;
        bool changed =
            differs || pending.scheduledSequence[static_cast<size_t>(bit)] != 0;
        pending.valid[static_cast<size_t>(bit)] = 1;
        pending.delayed[static_cast<size_t>(bit)] = active ? 1 : 0;
        if (active) {
          if (!pending.pulseControlled && !differs) {
            // IEEE 1800-2023 30.7: returning to the published value before
            // the leading update matures rejects a default-inertial pulse.
            // There is no destination transition to select a delay for: the
            // caller's transition masks may all be empty. Cancel this bit
            // without publishing a write or disturbing other pending bits.
            // Explicit pulse controls still classify both scheduled edges.
            cancelScheduled(bit);
            pending.valid[static_cast<size_t>(bit)] = 0;
            pending.delayed[static_cast<size_t>(bit)] = 0;
          } else {
            pending.needsSchedule[static_cast<size_t>(bit)] = changed ? 1 : 0;
          }
        } else {
          cancelScheduled(bit);
          if (changed && !enqueue(bit, 0))
            return TALOS_RT_OUT_OF_RESOURCES;
          if (Storage && !nonblocking) {
            pending.valid[static_cast<size_t>(bit)] = 0;
            pending.delayed[static_cast<size_t>(bit)] = 0;
          }
        }
      }
    }

    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      if (!pending.needsSchedule[static_cast<size_t>(bit)])
        continue;
      bool targetValue = byteBit(value, bit);
      bool targetUnknown = unknownPlane && byteBit(unknown, bit);
      uint64_t candidate = UINT64_MAX;
      if ((flags & TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS) != 0) {
        // IEEE 1800-2017 30.5.1 assigns distinct delays (and therefore 30.7
        // pulse limits) to all twelve four-state transitions.  While a
        // leading edge is pending, its target is the old symbol; consulting
        // the published destination here would collapse a real trailing edge
        // into a non-transition and select the wrong pulse policy.
        uint8_t from = pending.candidateFromSymbol[static_cast<size_t>(bit)];
        uint8_t to =
            targetUnknown ? (targetValue ? 3 : 2) : (targetValue ? 1 : 0);
        constexpr uint8_t noTransition = UINT8_MAX;
        constexpr uint8_t transition[4][4] = {{noTransition, 0, 6, 2},
                                              {1, noTransition, 8, 4},
                                              {9, 7, noTransition, 10},
                                              {5, 3, 11, noTransition}};
        uint8_t index = transition[from][to];
        if (index != noTransition &&
            byteBit(pulseTransitionMasks,
                    static_cast<uint64_t>(index) * bitWidth + bit))
          candidate = riseDelay;
      } else if (!targetUnknown && targetValue && byteBit(riseMask, bit))
        candidate = riseDelay;
      else if (!targetUnknown && !targetValue && byteBit(fallMask, bit))
        candidate = fallDelay;
      else if (targetUnknown && targetValue && byteBit(turnoffMask, bit))
        candidate = turnoffDelay;
      else if (targetUnknown) {
        if (byteBit(riseMask, bit))
          candidate = std::min(candidate, riseDelay);
        if (byteBit(fallMask, bit))
          candidate = std::min(candidate, fallDelay);
        if (byteBit(turnoffMask, bit))
          candidate = std::min(candidate, turnoffDelay);
      }
      size_t index = static_cast<size_t>(bit);
      if (candidate < pending.candidateDelay[index]) {
        pending.candidateDelay[index] = candidate;
        if (pending.pulseControlled) {
          pending.candidatePulseReject[index] =
              pulseReject == UINT64_MAX ? candidate : pulseReject;
          pending.candidatePulseError[index] =
              pulseError == UINT64_MAX ? candidate : pulseError;
          pending.candidatePulseFlags[index] = static_cast<uint8_t>(
              flags & (TALOS_RT_INERTIAL_PATH_ON_DETECT |
                       TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED));
        }
      }
    }
    pending.nextGroup = group + 1;
    if (group + 1 == groupCount) {
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        size_t index = static_cast<size_t>(bit);
        if (!pending.needsSchedule[index])
          continue;
        uint64_t delay = pending.candidateDelay[index];
        if (!pending.pulseControlled) {
          if (delay == UINT64_MAX)
            return TALOS_RT_INVALID_ARGUMENT;
          cancelScheduled(bit);
          if (!enqueue(bit, delay))
            return TALOS_RT_OUT_OF_RESOURCES;
          if (Storage && !nonblocking && delay == 0) {
            pending.valid[index] = 0;
            pending.delayed[index] = 0;
          }
          pending.needsSchedule[index] = 0;
          continue;
        }
        uint64_t reject = pending.candidatePulseReject[index];
        uint64_t error = pending.candidatePulseError[index];
        uint8_t pulseFlags = pending.candidatePulseFlags[index];
        if (delay == UINT64_MAX || reject == UINT64_MAX ||
            error == UINT64_MAX || error < reject)
          return TALOS_RT_INVALID_ARGUMENT;
        uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                               ? UINT64_MAX
                               : context->schedulerTime + delay;
        bool targetValue = byteBit(value, bit);
        bool targetUnknown = unknownPlane && byteBit(unknown, bit);
        uint64_t leadingSequence = pending.scheduledSequence[index];
        uint64_t leadingDue = pending.scheduledDueTime[index];
        auto scheduleFinalIfNeeded = [&](uint64_t finalDue) {
          bool differs = currentBit(false, bit) != targetValue ||
                         currentBit(true, bit) != targetUnknown;
          return !differs ||
                 enqueueAt(bit, finalDue, targetValue, targetUnknown);
        };
        if (leadingSequence == 0) {
          if (!enqueueAt(bit, dueTime, targetValue, targetUnknown))
            return TALOS_RT_OUT_OF_RESOURCES;
        } else {
          bool negative = dueTime < leadingDue;
          uint64_t width =
              negative ? leadingDue - dueTime : dueTime - leadingDue;
          bool showCancelled =
              (pulseFlags & TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED) != 0;
          bool onDetect = (pulseFlags & TALOS_RT_INERTIAL_PATH_ON_DETECT) != 0;

          // IEEE 1800-2017 30.7: the trailing edge's limits classify the
          // pulse. Width >= error passes; reject <= width < error produces X;
          // width < reject disappears. 30.7.4.1 moves only the X-leading
          // event to detection time, while 30.7.4.2 applies the same X policy
          // to a negative pulse only when showcancelled is enabled.
          bool passPulse = !negative && width >= error;
          bool xPulse = (!negative && width >= reject && width < error) ||
                        (negative && showCancelled);
          if (passPulse) {
            if (!enqueueAt(bit, dueTime, targetValue, targetUnknown))
              return TALOS_RT_OUT_OF_RESOURCES;
          } else if (xPulse) {
            cancelScheduled(bit);
            uint64_t xDue = onDetect ? context->schedulerTime
                                     : std::min(leadingDue, dueTime);
            uint64_t finalDue =
                negative ? std::max(leadingDue, dueTime) : dueTime;
            if (!enqueueAt(bit, xDue, false, true) ||
                !enqueueAt(bit, finalDue, targetValue, targetUnknown))
              return TALOS_RT_OUT_OF_RESOURCES;
          } else {
            cancelScheduled(bit);
            if (!scheduleFinalIfNeeded(dueTime))
              return TALOS_RT_OUT_OF_RESOURCES;
          }
        }
        if (Storage && !nonblocking && delay == 0) {
          pending.valid[index] = 0;
          pending.delayed[index] = 0;
        }
        pending.needsSchedule[index] = 0;
      }
      pending.nextGroup = 0;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_path_driver_pulse(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t codeUnit, uint32_t component, uint32_t group, uint32_t groupCount,
    uint32_t flags, uint64_t riseDelay, uint64_t fallDelay,
    uint64_t turnoffDelay, uint64_t pulseReject, uint64_t pulseError,
    const uint8_t *value, const uint8_t *unknown, const uint8_t *activeMask,
    const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask, const uint8_t *pulseTransitionMasks) {
  if (context && context->saifReferenceModel) {
    riseDelay = fallDelay = turnoffDelay = 0;
    if (pulseReject != UINT64_MAX)
      pulseReject = 0;
    if (pulseError != UINT64_MAX)
      pulseError = 0;
  }
  return schedulerInertialPath<false>(
      context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
      codeUnit, component, group, groupCount, flags, riseDelay, fallDelay,
      turnoffDelay, pulseReject, pulseError, value, unknown, nullptr,
      activeMask, riseMask, fallMask, turnoffMask, pulseTransitionMasks, false);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_path_driver(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t codeUnit, uint32_t component, uint32_t group, uint32_t groupCount,
    uint32_t flags, uint64_t riseDelay, uint64_t fallDelay,
    uint64_t turnoffDelay, const uint8_t *value, const uint8_t *unknown,
    const uint8_t *activeMask, const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask) {
  return talos_rt_v1_scheduler_inertial_path_driver_pulse(
      context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
      codeUnit, component, group, groupCount, flags, riseDelay, fallDelay,
      turnoffDelay, UINT64_MAX, UINT64_MAX, value, unknown, activeMask,
      riseMask, fallMask, turnoffMask, nullptr);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_path_storage_pulse(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t siteID, uint32_t component, uint32_t group, uint32_t groupCount,
    uint32_t nonblocking, uint32_t pulseFlags, uint64_t riseDelay,
    uint64_t fallDelay, uint64_t turnoffDelay, uint64_t pulseReject,
    uint64_t pulseError, const uint8_t *value, const uint8_t *unknown,
    const uint8_t *writeMask, const uint8_t *activeMask,
    const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask, const uint8_t *pulseTransitionMasks) {
  if (nonblocking > 1 ||
      (pulseFlags & ~(TALOS_RT_INERTIAL_PATH_ON_DETECT |
                      TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED |
                      TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS)) != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  return schedulerInertialPath<true>(
      context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
      siteID, component, group, groupCount, pulseFlags, riseDelay, fallDelay,
      turnoffDelay, pulseReject, pulseError, value, unknown, writeMask,
      activeMask, riseMask, fallMask, turnoffMask, pulseTransitionMasks,
      nonblocking != 0);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_path_storage(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t siteID, uint32_t component, uint32_t group, uint32_t groupCount,
    uint32_t nonblocking, uint64_t riseDelay, uint64_t fallDelay,
    uint64_t turnoffDelay, const uint8_t *value, const uint8_t *unknown,
    const uint8_t *writeMask, const uint8_t *activeMask,
    const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask) {
  return talos_rt_v1_scheduler_inertial_path_storage_pulse(
      context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
      siteID, component, group, groupCount, nonblocking, 0, riseDelay,
      fallDelay, turnoffDelay, UINT64_MAX, UINT64_MAX, value, unknown,
      writeMask, activeMask, riseMask, fallMask, turnoffMask, nullptr);
}

namespace {

inline void setRuleRangeMasks(ProceduralSpecifyPathRule &rule,
                              uint64_t destWidth, bool activeVal) {
  if (rule.outputWidth == 1) {
    setByteBit(rule.activeMask.data(), rule.outputLow, activeVal);
    setByteBit(rule.usedMask.data(), rule.outputLow, false);
    return;
  }
  if (rule.outputLow == 0 && rule.outputWidth == destWidth) {
    if (rule.activeMask.size() == 1) {
      rule.activeMask[0] = activeVal ? 0xFF : 0x00;
      rule.usedMask[0] = 0x00;
    } else {
      std::memset(rule.activeMask.data(), activeVal ? 0xFF : 0x00,
                  rule.activeMask.size());
      std::memset(rule.usedMask.data(), 0x00, rule.usedMask.size());
    }
    return;
  }
  for (uint64_t b = rule.outputLow; b != rule.outputLow + rule.outputWidth;
       ++b) {
    setByteBit(rule.activeMask.data(), b, activeVal);
    setByteBit(rule.usedMask.data(), b, false);
  }
}

bool evaluateProceduralPathConditionUnlocked(
    talos_rt_context *context, uint64_t observerID, bool nativeCondition,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    const ClockConditionPublicationView *sample, bool &truth) {
  const talos_rt_observer_descriptor_v1 *descriptor =
      findObserverDescriptor(context->execution, observerID);
  if (!descriptor || descriptor->capture_count != captureCount ||
      descriptor->result_width != 1 || descriptor->flags != 0) {
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
    return false;
  }
  if (context->observerDepth >= 256) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  uint64_t value = 0;
  uint64_t unknown = 0;
  talos_rt_status status = TALOS_RT_OK;
  const ClockConditionPublicationView *previousPublication =
      context->conditionPublication;
  if (sample)
    context->conditionPublication = sample;
  bool previousCanonicalPlane = context->observerForcesCanonicalPlane;
  context->observerForcesCanonicalPlane = true;
  ++context->observerDepth;
  if (context->nativeStateSpecializationFast)
    *context->nativeStateSpecializationFast = 0;
  {
    ContextCallbackUnlock unlock(context);
    TALOS_RT_TRY {
      if (nativeCondition) {
        if (!descriptor->native_evaluator) {
          status = TALOS_RT_TIER_UNAVAILABLE;
        } else {
          NativeWriterScope writer(context, NativeWriter::Open);
          status = descriptor->native_evaluator(
              context, reinterpret_cast<const uint64_t *>(captures),
              captureCount, &value, &unknown, 1);
        }
      } else if (descriptor->bytecode_function !=
                 TALOS_RT_OBSERVER_NO_BYTECODE) {
        status = talos_rt_execute_design_observer(
            *context->execution, context, descriptor->bytecode_function,
            captures, captureCount, &value, &unknown, 1);
      } else {
        status = TALOS_RT_TIER_UNAVAILABLE;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  }
  --context->observerDepth;
  context->observerForcesCanonicalPlane = previousCanonicalPlane;
  context->conditionPublication = previousPublication;
  if (context->nativeStateSpecializationFast)
    refreshNativeStaticSpecializationFastUnlocked(context);
  if (status != TALOS_RT_OK) {
    context->schedulerStatus = status;
    return false;
  }
  truth = (value & 1) != 0;
  return true;
}

static inline __attribute__((always_inline)) bool proceduralPathBitMatches(
    uint64_t absBit, uint32_t edgeID, uint64_t srcOffset, uint64_t srcEnd,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset, uint32_t uniformEdges) {
  if (absBit < srcOffset || absBit >= srcEnd)
    return false;
  if (!changed) {
    if (edgeID == 0)
      return (uniformEdges & TALOS_RT_SIGNAL_CHANGE) != 0;
    if (edgeID == 1)
      return (uniformEdges & TALOS_RT_SIGNAL_POSEDGE) != 0;
    if (edgeID == 2)
      return (uniformEdges & TALOS_RT_SIGNAL_NEGEDGE) != 0;
    return (uniformEdges &
            (TALOS_RT_SIGNAL_POSEDGE | TALOS_RT_SIGNAL_NEGEDGE)) != 0;
  }
  uint64_t bitIdx = edgeBitOffset + (absBit - srcOffset);
  if (edgeID == 0)
    return byteBit(changed, bitIdx);
  if (edgeID == 1)
    return posedge && byteBit(posedge, bitIdx);
  if (edgeID == 2)
    return negedge && byteBit(negedge, bitIdx);
  return (posedge && byteBit(posedge, bitIdx)) ||
         (negedge && byteBit(negedge, bitIdx));
}

[[gnu::noinline]] bool notifyConditionalProceduralPathSourcesImpl(
    talos_rt_context *context, ProceduralSpecifyPathState *state,
    const std::vector<ProceduralSpecifyPathState::SourceRef> &refs,
    uint64_t stableID,
    uint64_t bitWidth, uint64_t srcOffset, uint64_t srcEnd,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset, uint32_t uniformEdges, const uint8_t *newValue,
    const uint8_t *newUnknown) {
  auto bitMatches = [&](uint64_t absBit, uint32_t edgeID) -> bool {
    return proceduralPathBitMatches(absBit, edgeID, srcOffset, srcEnd, changed,
                                    posedge, negedge, edgeBitOffset,
                                    uniformEdges);
  };

  // Zero-allocation batched fast path for whole-output conditional rules
  // without `ifnone`: collect unique matching rules on the stack, deduplicate
  // identical pure condition evaluations, and run all condition evaluators
  // under a single callback-unlock bracket.
  {
    struct FastMatch {
      size_t destIndex;
      size_t ruleIndex;
      int32_t evalIndex;
    };
    struct FastEval {
      const talos_rt_observer_descriptor_v1 *descriptor;
      uint64_t observerID;
      uint32_t captureOffset;
      uint32_t captureCount;
      bool nativeCondition;
      bool truth;
    };
    constexpr size_t kFastMatchCap = 32;
    constexpr size_t kFastCapPool = 64;
    FastMatch fastMatches[kFastMatchCap];
    FastEval fastEvals[kFastMatchCap];
    talos_rt_computed_capture_v1 capPool[kFastCapPool];
    size_t fastCount = 0;
    size_t evalCount = 0;
    size_t capUsed = 0;
    bool fastOk = true;
    bool allNative = true;
    bool designInvalid = false;

    for (const auto &ref : refs) {
      const ProceduralSpecifyPathDest &dest = state->dests[ref.destIndex];
      const ProceduralSpecifyPathRule &rule = dest.rules[ref.ruleIndex];
      const ProceduralSpecifyPathInput &input = rule.inputs[ref.inputIndex];
      bool edgeSensitive =
          (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE) != 0;
      bool full = (rule.flags & TALOS_RT_PROCEDURAL_PATH_FULL) != 0;
      bool whole = edgeSensitive || full || rule.outputWidth == 1;
      uint32_t edgeID = (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_MASK) >>
                        TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT;
      bool matchedAny = false;
      if (edgeSensitive) {
        matchedAny = bitMatches(input.lsb, edgeID);
      } else {
        uint64_t lo = std::max(input.low, srcOffset);
        uint64_t hi = std::min(input.low + input.width, srcEnd);
        for (uint64_t b = lo; b < hi; ++b) {
          if (bitMatches(b, 0)) {
            matchedAny = true;
            break;
          }
        }
      }
      if (!matchedAny)
        continue;
      if (!whole) {
        fastOk = false;
        break;
      }
      bool duplicate = false;
      for (size_t k = 0; k != fastCount; ++k) {
        if (fastMatches[k].destIndex == ref.destIndex &&
            fastMatches[k].ruleIndex == ref.ruleIndex) {
          duplicate = true;
          break;
        }
      }
      if (duplicate)
        continue;
      uint32_t condKind =
          (rule.flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
          TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
      if (condKind == 2 || fastCount == kFastMatchCap) {
        fastOk = false;
        break;
      }
      int32_t evalIdx = -1;
      if (condKind == 1) {
        uint32_t capCount =
            static_cast<uint32_t>(rule.conditionCaptures.size());
        for (size_t e = 0; e != evalCount; ++e) {
          if (fastEvals[e].observerID == rule.conditionObserverID &&
              fastEvals[e].nativeCondition == rule.nativeCondition &&
              fastEvals[e].captureCount == capCount &&
              (capCount == 0 ||
               std::memcmp(&capPool[fastEvals[e].captureOffset],
                           rule.conditionCaptures.data(),
                           capCount * sizeof(talos_rt_computed_capture_v1)) ==
                   0)) {
            evalIdx = static_cast<int32_t>(e);
            break;
          }
        }
        if (evalIdx < 0) {
          if (capUsed + capCount > kFastCapPool) {
            fastOk = false;
            break;
          }
          const talos_rt_observer_descriptor_v1 *descriptor =
              findObserverDescriptor(context->execution,
                                     rule.conditionObserverID);
          if (!descriptor || descriptor->capture_count != capCount ||
              descriptor->result_width != 1 || descriptor->flags != 0) {
            designInvalid = true;
            break;
          }
          if (capCount != 0)
            std::memcpy(&capPool[capUsed], rule.conditionCaptures.data(),
                        capCount * sizeof(talos_rt_computed_capture_v1));
          evalIdx = static_cast<int32_t>(evalCount);
          fastEvals[evalCount++] = {descriptor, rule.conditionObserverID,
                                    static_cast<uint32_t>(capUsed), capCount,
                                    rule.nativeCondition, false};
          capUsed += capCount;
          allNative &= rule.nativeCondition;
        }
      }
      fastMatches[fastCount++] = {ref.destIndex, ref.ruleIndex, evalIdx};
    }

    if (designInvalid) {
      context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
      return false;
    }
    if (fastOk) {
      if (fastCount == 0)
        return true;
      const uint64_t now = context->schedulerTime;
      const uint64_t nowEpoch = state->activationEpoch;
      if (evalCount != 0) {
        if (context->observerDepth >= 256) {
          context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
          return false;
        }
        ClockConditionPublicationView sample{stableID, bitWidth, edgeBitOffset,
                                             newValue, newUnknown};
        const ClockConditionPublicationView *previousPublication =
            context->conditionPublication;
        if (newValue)
          context->conditionPublication = &sample;
        bool previousCanonicalPlane = context->observerForcesCanonicalPlane;
        context->observerForcesCanonicalPlane = true;
        ++context->observerDepth;
        if (context->nativeStateSpecializationFast)
          *context->nativeStateSpecializationFast = 0;
        talos_rt_status status = TALOS_RT_OK;
        {
          ContextCallbackUnlock unlock(context);
          TALOS_RT_TRY {
            auto runOne = [&](FastEval &ev) -> talos_rt_status {
              uint64_t value = 0;
              uint64_t unknown = 0;
              const talos_rt_computed_capture_v1 *caps =
                  ev.captureCount ? &capPool[ev.captureOffset] : nullptr;
              talos_rt_status s = TALOS_RT_OK;
              if (ev.nativeCondition) {
                if (!ev.descriptor->native_evaluator)
                  return TALOS_RT_TIER_UNAVAILABLE;
                s = ev.descriptor->native_evaluator(
                    context, reinterpret_cast<const uint64_t *>(caps),
                    ev.captureCount, &value, &unknown, 1);
              } else if (ev.descriptor->bytecode_function !=
                         TALOS_RT_OBSERVER_NO_BYTECODE) {
                s = talos_rt_execute_design_observer(
                    *context->execution, context,
                    ev.descriptor->bytecode_function, caps, ev.captureCount,
                    &value, &unknown, 1);
              } else {
                return TALOS_RT_TIER_UNAVAILABLE;
              }
              ev.truth = (value & 1) != 0;
              return s;
            };
            if (allNative) {
              NativeWriterScope writer(context, NativeWriter::Open);
              for (size_t e = 0; e != evalCount; ++e) {
                status = runOne(fastEvals[e]);
                if (status != TALOS_RT_OK)
                  break;
              }
            } else {
              for (size_t e = 0; e != evalCount; ++e) {
                if (fastEvals[e].nativeCondition) {
                  NativeWriterScope writer(context, NativeWriter::Open);
                  status = runOne(fastEvals[e]);
                } else {
                  status = runOne(fastEvals[e]);
                }
                if (status != TALOS_RT_OK)
                  break;
              }
            }
          }
          TALOS_RT_CATCH(const std::bad_alloc &) {
            status = TALOS_RT_OUT_OF_MEMORY;
          }
          TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
        }
        --context->observerDepth;
        context->observerForcesCanonicalPlane = previousCanonicalPlane;
        context->conditionPublication = previousPublication;
        if (context->nativeStateSpecializationFast)
          refreshNativeStaticSpecializationFastUnlocked(context);
        if (status != TALOS_RT_OK) {
          context->schedulerStatus = status;
          return false;
        }
      }
      ProceduralSpecifyPathState *liveState =
          context->proceduralSpecifyPaths.get();
      if (!liveState)
        return true;
      for (size_t k = 0; k != fastCount; ++k) {
        if (fastMatches[k].destIndex >= liveState->dests.size())
          continue;
        ProceduralSpecifyPathDest &dest =
            liveState->dests[fastMatches[k].destIndex];
        ProceduralSpecifyPathRule &rule = dest.rules[fastMatches[k].ruleIndex];
        bool condTrue = fastMatches[k].evalIndex < 0 ||
                        fastEvals[fastMatches[k].evalIndex].truth;
        if (condTrue) {
          rule.lastEdgeTime = now;
          rule.lastEdgeEpoch = nowEpoch;
          rule.usedEpoch = UINT64_MAX;
          setRuleRangeMasks(rule, dest.width, true);
        } else {
          setRuleRangeMasks(rule, dest.width, false);
        }
      }
      return true;
    }
  }

  struct MatchedRule {
    size_t ruleIndex = 0;
    bool whole = false;
    std::vector<uint64_t> relBits;
  };
  struct AffectedDest {
    size_t destIndex = 0;
    std::vector<MatchedRule> matched;
  };
  std::vector<AffectedDest> affected;
  for (const auto &ref : refs) {
    const ProceduralSpecifyPathDest &dest = state->dests[ref.destIndex];
    const ProceduralSpecifyPathRule &rule = dest.rules[ref.ruleIndex];
    const ProceduralSpecifyPathInput &input = rule.inputs[ref.inputIndex];
    bool edgeSensitive =
        (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE) != 0;
    bool full = (rule.flags & TALOS_RT_PROCEDURAL_PATH_FULL) != 0;
    uint32_t edgeID = (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_MASK) >>
                      TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT;
    bool matchedAny = false;
    bool whole = edgeSensitive || full || rule.outputWidth == 1;
    std::vector<uint64_t> relBits;
    if (edgeSensitive) {
      matchedAny = bitMatches(input.lsb, edgeID);
    } else {
      uint64_t lo = std::max(input.low, srcOffset);
      uint64_t hi = std::min(input.low + input.width, srcEnd);
      for (uint64_t b = lo; b < hi; ++b) {
        if (!bitMatches(b, 0))
          continue;
        matchedAny = true;
        if (whole)
          break;
        relBits.push_back(b - input.low);
      }
    }
    if (!matchedAny)
      continue;
    auto it = std::find_if(affected.begin(), affected.end(),
                           [&](const AffectedDest &entry) {
                             return entry.destIndex == ref.destIndex;
                           });
    if (it == affected.end()) {
      affected.push_back({ref.destIndex, {}});
      it = std::prev(affected.end());
    }
    auto rit = std::find_if(it->matched.begin(), it->matched.end(),
                            [&](const MatchedRule &m) {
                              return m.ruleIndex == ref.ruleIndex;
                            });
    if (rit == it->matched.end()) {
      it->matched.push_back({ref.ruleIndex, whole, std::move(relBits)});
    } else if (!rit->whole) {
      if (whole) {
        rit->whole = true;
        rit->relBits.clear();
      } else {
        rit->relBits.insert(rit->relBits.end(), relBits.begin(), relBits.end());
      }
    }
  }
  if (affected.empty())
    return true;

  ClockConditionPublicationView sample{stableID, bitWidth, edgeBitOffset,
                                       newValue, newUnknown};
  const ClockConditionPublicationView *samplePtr =
      newValue ? &sample : nullptr;
  const uint64_t now = context->schedulerTime;
  const uint64_t nowEpoch = state->activationEpoch;

  for (const AffectedDest &entry : affected) {
    // Re-fetch state after any condition evaluation that may release the lock.
    ProceduralSpecifyPathState *liveState =
        context->proceduralSpecifyPaths.get();
    if (!liveState || entry.destIndex >= liveState->dests.size())
      return true;
    size_t ruleCount = liveState->dests[entry.destIndex].rules.size();
    std::vector<uint8_t> needEval(ruleCount, 0);
    std::vector<int32_t> ifNoneGroups;
    for (const MatchedRule &m : entry.matched) {
      const auto &rule = liveState->dests[entry.destIndex].rules[m.ruleIndex];
      uint32_t condKind =
          (rule.flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
          TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
      if (condKind == 1)
        needEval[m.ruleIndex] = 1;
      else if (condKind == 2)
        ifNoneGroups.push_back(rule.conditionGroup);
    }
    if (!ifNoneGroups.empty()) {
      for (size_t ri = 0; ri != ruleCount; ++ri) {
        const auto &rule = liveState->dests[entry.destIndex].rules[ri];
        uint32_t condKind =
            (rule.flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
            TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
        if (condKind == 1 &&
            std::find(ifNoneGroups.begin(), ifNoneGroups.end(),
                      rule.conditionGroup) != ifNoneGroups.end())
          needEval[ri] = 1;
      }
    }
    std::vector<uint8_t> condResult(ruleCount, 1);
    std::unordered_map<int32_t, bool> anyConditional;
    for (size_t ri = 0; ri != ruleCount; ++ri) {
      if (!needEval[ri])
        continue;
      const ProceduralSpecifyPathRule &rule =
          liveState->dests[entry.destIndex].rules[ri];
      uint64_t observerID = rule.conditionObserverID;
      bool nativeCondition = rule.nativeCondition;
      int32_t conditionGroup = rule.conditionGroup;
      uint32_t capCount =
          static_cast<uint32_t>(rule.conditionCaptures.size());
      talos_rt_computed_capture_v1 stackCaps[8];
      std::vector<talos_rt_computed_capture_v1> heapCaps;
      const talos_rt_computed_capture_v1 *capPtr = nullptr;
      if (capCount != 0) {
        if (capCount <= 8) {
          std::memcpy(stackCaps, rule.conditionCaptures.data(),
                      capCount * sizeof(talos_rt_computed_capture_v1));
          capPtr = stackCaps;
        } else {
          heapCaps = rule.conditionCaptures;
          capPtr = heapCaps.data();
        }
      }
      bool truth = false;
      if (!evaluateProceduralPathConditionUnlocked(
              context, observerID, nativeCondition, capPtr, capCount,
              samplePtr, truth))
        return false;
      condResult[ri] = truth ? 1 : 0;
      anyConditional[conditionGroup] |= truth;
      liveState = context->proceduralSpecifyPaths.get();
      if (!liveState || entry.destIndex >= liveState->dests.size())
        return true;
    }

    ProceduralSpecifyPathDest &dest = liveState->dests[entry.destIndex];
    for (const MatchedRule &m : entry.matched) {
      ProceduralSpecifyPathRule &rule = dest.rules[m.ruleIndex];
      uint32_t condKind =
          (rule.flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
          TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
      bool condTrue = true;
      if (condKind == 1)
        condTrue = condResult[m.ruleIndex] != 0;
      else if (condKind == 2)
        condTrue = !anyConditional[rule.conditionGroup];
      if (m.whole) {
        if (condTrue) {
          rule.lastEdgeTime = now;
          rule.lastEdgeEpoch = nowEpoch;
          rule.usedEpoch = UINT64_MAX;
          setRuleRangeMasks(rule, dest.width, true);
        } else {
          setRuleRangeMasks(rule, dest.width, false);
        }
      } else {
        for (uint64_t rel : m.relBits) {
          if (rel >= rule.outputWidth)
            continue;
          uint64_t b = rule.outputLow + rel;
          if (condTrue) {
            if (rel < rule.bitEdgeTime.size()) {
              rule.bitEdgeTime[rel] = now;
              rule.bitEdgeEpoch[rel] = nowEpoch;
            }
            rule.usedEpoch = UINT64_MAX;
            setByteBit(rule.activeMask.data(), b, true);
            setByteBit(rule.usedMask.data(), b, false);
          } else {
            setByteBit(rule.activeMask.data(), b, false);
            setByteBit(rule.usedMask.data(), b, false);
          }
        }
      }
    }
  }
  return true;
}

bool notifyProceduralPathSourcesImpl(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset, uint32_t uniformEdges, const uint8_t *newValue,
    const uint8_t *newUnknown) {
  ProceduralSpecifyPathState *state = context->proceduralSpecifyPaths.get();
  if (!state || bitWidth == 0)
    return true;
  uint32_t srcStaticID = 0;
  int64_t srcOffsetSigned = 0;
  if (!decodeNativeStatic(stableID, srcStaticID, srcOffsetSigned) ||
      srcOffsetSigned < 0 || !state->isSource(srcStaticID))
    return true;
  if (srcStaticID >= state->sourceRefsByStaticID.size())
    return true;
  const auto &refs = state->sourceRefsByStaticID[srcStaticID];
  if (refs.empty())
    return true;

  const uint64_t srcOffset = static_cast<uint64_t>(srcOffsetSigned);
  const uint64_t srcEnd = srcOffset + bitWidth;
  for (const auto &ref : refs)
    if (state->dests[ref.destIndex].hasConditionalRules)
      return notifyConditionalProceduralPathSourcesImpl(
          context, state, refs, stableID, bitWidth, srcOffset, srcEnd, changed,
          posedge, negedge, edgeBitOffset, uniformEdges, newValue, newUnknown);

  const uint64_t now = context->schedulerTime;
  const uint64_t nowEpoch = state->activationEpoch;
  for (const auto &ref : refs) {
    ProceduralSpecifyPathDest &dest = state->dests[ref.destIndex];
    ProceduralSpecifyPathRule &rule = dest.rules[ref.ruleIndex];
    const ProceduralSpecifyPathInput &input = rule.inputs[ref.inputIndex];
    bool edgeSensitive =
        (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE) != 0;
    uint32_t edgeID = (rule.flags & TALOS_RT_PROCEDURAL_PATH_EDGE_MASK) >>
                      TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT;
    if (edgeSensitive) {
      if (!proceduralPathBitMatches(input.lsb, edgeID, srcOffset, srcEnd,
                                    changed, posedge, negedge, edgeBitOffset,
                                    uniformEdges))
        continue;
      rule.lastEdgeTime = now;
      rule.lastEdgeEpoch = nowEpoch;
      rule.usedEpoch = UINT64_MAX;
      setRuleRangeMasks(rule, dest.width, true);
    } else {
      bool full = (rule.flags & TALOS_RT_PROCEDURAL_PATH_FULL) != 0;
      bool whole = full || rule.outputWidth == 1;
      uint64_t lo = std::max(input.low, srcOffset);
      uint64_t hi = std::min(input.low + input.width, srcEnd);
      if (whole) {
        bool matchedAny = false;
        for (uint64_t b = lo; b < hi; ++b)
          if (proceduralPathBitMatches(b, 0, srcOffset, srcEnd, changed,
                                       posedge, negedge, edgeBitOffset,
                                       uniformEdges)) {
            matchedAny = true;
            break;
          }
        if (!matchedAny)
          continue;
        rule.lastEdgeTime = now;
        rule.lastEdgeEpoch = nowEpoch;
        rule.usedEpoch = UINT64_MAX;
        setRuleRangeMasks(rule, dest.width, true);
      } else {
        for (uint64_t b = lo; b < hi; ++b) {
          if (!proceduralPathBitMatches(b, 0, srcOffset, srcEnd, changed,
                                        posedge, negedge, edgeBitOffset,
                                        uniformEdges))
            continue;
          uint64_t rel = b - input.low;
          if (rel >= rule.outputWidth)
            continue;
          if (rel < rule.bitEdgeTime.size()) {
            rule.bitEdgeTime[rel] = now;
            rule.bitEdgeEpoch[rel] = nowEpoch;
          }
          rule.usedEpoch = UINT64_MAX;
          setByteBit(rule.activeMask.data(), rule.outputLow + rel, true);
          setByteBit(rule.usedMask.data(), rule.outputLow + rel, false);
        }
      }
    }
  }
  return true;
}

[[gnu::noinline]] talos_rt_status proceduralPathFallbackBlockingStoreUnlocked(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    const uint8_t *value, const uint8_t *unknown) {
  size_t byteCount = static_cast<size_t>((bitWidth + 7) / 8);
  std::vector<uint8_t> oldValue(byteCount, 0);
  std::vector<uint8_t> oldUnknown;
  std::vector<uint8_t> newUnknown;
  const bool hasUnknown = unknownPlane != nullptr && !context->twoState();
  if (hasUnknown) {
    oldUnknown.assign(byteCount, 0);
    if (!unknown)
      newUnknown.assign(byteCount, 0);
  }
  const uint8_t *storeUnknown =
      hasUnknown ? (unknown ? unknown : newUnknown.data()) : nullptr;
  talos_rt_status status = talos_rt_v1_native_state_load_plane(
      context, valuePlane, planeBitCount, bitOffset, bitWidth, 0, 0,
      oldValue.data());
  if (status != TALOS_RT_OK)
    return status;
  if (hasUnknown) {
    status = talos_rt_v1_native_state_load_plane(
        context, unknownPlane, planeBitCount, bitOffset, bitWidth, 1, 0,
        oldUnknown.data());
    if (status != TALOS_RT_OK)
      return status;
  }
  uint8_t changedVal = 0;
  uint8_t changedUnk = 0;
  status = talos_rt_v1_native_state_store_plane(
      context, valuePlane, planeBitCount, bitOffset, bitWidth, 0, value,
      &changedVal);
  if (status != TALOS_RT_OK)
    return status;
  if (hasUnknown) {
    status = talos_rt_v1_native_state_store_plane(
        context, unknownPlane, planeBitCount, bitOffset, bitWidth, 1,
        storeUnknown, &changedUnk);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (changedVal || changedUnk)
    talos_rt_v1_scheduler_signal_transition(
        context, bitOffset, bitWidth, oldValue.data(),
        hasUnknown ? oldUnknown.data() : nullptr, value, storeUnknown);
  return context->schedulerStatus;
}

} // namespace

bool talos_rt_notify_procedural_path_sources_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset, const uint8_t *newValue,
    const uint8_t *newUnknown) {
  return notifyProceduralPathSourcesImpl(context, stableID, bitWidth, changed,
                                         posedge, negedge, edgeBitOffset, 0,
                                         newValue, newUnknown);
}

bool talos_rt_notify_procedural_path_source_edges_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    uint32_t edges) {
  return notifyProceduralPathSourcesImpl(context, stableID, bitWidth, nullptr,
                                         nullptr, nullptr, 0, edges, nullptr,
                                         nullptr);
}

void talos_rt_inherit_procedural_path_activation_unlocked(
    talos_rt_context *context, uint64_t parentToken, uint64_t childToken) {
  if (!context || !context->proceduralSpecifyPaths || !parentToken ||
      !childToken)
    return;
  context->proceduralSpecifyPaths->inheritActivation(parentToken, childToken);
}

void talos_rt_unregister_procedural_path_activation_unlocked(
    talos_rt_context *context, uint64_t logicalToken) {
  if (!context || !context->proceduralSpecifyPaths || !logicalToken)
    return;
  context->proceduralSpecifyPaths->eraseActivation(logicalToken);
}

void talos_rt_refresh_procedural_path_sdf_delays(talos_rt_context *context) {
  if (!context || !context->execution || !context->proceduralSpecifyPaths)
    return;
  ContextMutexLock lock(context);
  ProceduralSpecifyPathState *state = context->proceduralSpecifyPaths.get();
  if (!state)
    return;
  const uint64_t stateBits = context->execution->state_bit_count;
  for (ProceduralSpecifyPathDest &dest : state->dests) {
    for (ProceduralSpecifyPathRule &rule : dest.rules) {
      if (!rule.hasSDFDelayCells)
        continue;
      std::array<uint64_t, 3> ticks{};
      bool ok = true;
      for (unsigned slot = 0; slot != 3; ++slot) {
        uint32_t staticID = 0;
        int64_t offset = 0;
        if (!decodeNativeStatic(rule.sdfDelayCellHandles[slot], staticID,
                                offset) ||
            offset < 0) {
          ok = false;
          break;
        }
        const NativeStaticState *cellState =
            findNativeStaticState(context, staticID);
        if (!cellState) {
          ok = false;
          break;
        }
        uint64_t stateBit =
            cellState->bitOffset + static_cast<uint64_t>(offset);
        if (stateBit > stateBits || stateBits - stateBit < 64) {
          ok = false;
          break;
        }
        ticks[slot] = loadPackedBits(context->stateValue, stateBit, 64);
      }
      if (!ok)
        continue;
      auto expanded = talos::timing::expandPathDelays(ticks.data(), 3);
      const bool pulseControlled =
          (rule.flags & TALOS_RT_PROCEDURAL_PATH_PULSE_CONTROLLED) != 0;
      for (unsigned i = 0; i != 12; ++i) {
        rule.delays[i] = expanded[i];
        if (!pulseControlled) {
          rule.pulseReject[i] = expanded[i];
          rule.pulseError[i] = expanded[i];
        }
      }
    }
  }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_procedural_path_register(
    talos_rt_context *context, uint64_t destHandle, uint64_t destWidth,
    uint64_t siteID, uint64_t outputLow, uint64_t outputWidth, uint32_t flags,
    int32_t conditionGroup, uint64_t conditionObserverID,
    const talos_rt_computed_capture_v1 *conditionCaptures,
    uint32_t conditionCaptureCount, uint32_t nativeCondition,
    uint32_t inputCount, const uint64_t *inputHandles,
    const uint64_t *inputLows, const uint64_t *inputWidths,
    const uint64_t *inputLsbs, const uint64_t *delays12,
    const uint64_t *pulseReject12, const uint64_t *pulseError12,
    const uint64_t *sdfDelayCellHandles) {
  if (!context || destWidth == 0 || outputWidth == 0 ||
      outputLow > destWidth || outputWidth > destWidth - outputLow ||
      inputCount == 0 || !inputHandles || !inputLows || !inputWidths ||
      !inputLsbs || !delays12 || !pulseReject12 || !pulseError12 ||
      (conditionCaptureCount != 0 && !conditionCaptures))
    return TALOS_RT_INVALID_ARGUMENT;
  uint32_t destStaticID = 0;
  int64_t destOffset = 0;
  if (!decodeNativeStatic(destHandle, destStaticID, destOffset) ||
      destOffset != 0)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t condKind = (flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
                      TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
  if (condKind > 2 || (condKind == 1 && conditionObserverID == 0))
    return TALOS_RT_INVALID_ARGUMENT;

  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!context->proceduralSpecifyPaths)
      context->proceduralSpecifyPaths =
          std::make_unique<ProceduralSpecifyPathState>();
    ProceduralSpecifyPathState &state = *context->proceduralSpecifyPaths;
    if (destStaticID >= state.destIndexByStaticID.size())
      state.destIndexByStaticID.resize(static_cast<size_t>(destStaticID) + 1,
                                       UINT32_MAX);
    size_t destIndex = state.destIndexByStaticID[destStaticID];
    if (destIndex == UINT32_MAX) {
      destIndex = state.dests.size();
      state.destIndexByStaticID[destStaticID] =
          static_cast<uint32_t>(destIndex);
      ProceduralSpecifyPathDest dest;
      dest.staticID = destStaticID;
      dest.rootHandle = destHandle;
      dest.width = destWidth;
      dest.siteID = siteID;
      state.dests.push_back(std::move(dest));
    } else if (state.dests[destIndex].width != destWidth ||
               state.dests[destIndex].siteID != siteID) {
      return TALOS_RT_INVALID_ARGUMENT;
    }

    ProceduralSpecifyPathDest &dest = state.dests[destIndex];
    ProceduralSpecifyPathRule rule;
    rule.outputLow = outputLow;
    rule.outputWidth = outputWidth;
    rule.flags = flags;
    rule.conditionGroup = conditionGroup;
    rule.conditionObserverID = conditionObserverID;
    rule.nativeCondition = nativeCondition != 0;
    if (conditionCaptureCount != 0)
      rule.conditionCaptures.assign(conditionCaptures,
                                    conditionCaptures + conditionCaptureCount);
    for (unsigned i = 0; i != 12; ++i) {
      rule.delays[i] = delays12[i];
      rule.pulseReject[i] = pulseReject12[i];
      rule.pulseError[i] = pulseError12[i];
      if (pulseError12[i] < pulseReject12[i])
        return TALOS_RT_INVALID_ARGUMENT;
    }
    if (sdfDelayCellHandles) {
      for (unsigned slot = 0; slot != 3; ++slot) {
        uint32_t cellStaticID = 0;
        int64_t cellOffset = 0;
        if (!decodeNativeStatic(sdfDelayCellHandles[slot], cellStaticID,
                                cellOffset) ||
            cellOffset < 0)
          return TALOS_RT_INVALID_HANDLE;
        rule.sdfDelayCellHandles[slot] = sdfDelayCellHandles[slot];
      }
      rule.hasSDFDelayCells = true;
    }
    if ((flags & TALOS_RT_PROCEDURAL_PATH_PULSE_CONTROLLED) != 0)
      dest.anyPulseControlled = true;
    if (condKind != 0)
      dest.hasConditionalRules = true;
    if (!dest.pending)
      dest.pending =
          &context->inertialPathPending[InertialDriverSite{siteID, 0, true}];
    size_t maskBytes = static_cast<size_t>((destWidth + 7) / 8);
    rule.activeMask.assign(maskBytes, 0);
    rule.usedMask.assign(maskBytes, 0);
    bool edgeSensitive = (flags & TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE) != 0;
    bool full = (flags & TALOS_RT_PROCEDURAL_PATH_FULL) != 0;
    if (!edgeSensitive && !full && outputWidth > 1) {
      rule.bitEdgeTime.assign(static_cast<size_t>(outputWidth), 0);
      rule.bitEdgeEpoch.assign(static_cast<size_t>(outputWidth), 0);
    }

    size_t ruleIndex = dest.rules.size();
    rule.inputs.reserve(inputCount);
    for (uint32_t i = 0; i != inputCount; ++i) {
      uint32_t srcStaticID = 0;
      int64_t srcOffset = 0;
      if (!decodeNativeStatic(inputHandles[i], srcStaticID, srcOffset) ||
          srcOffset < 0)
        return TALOS_RT_INVALID_HANDLE;
      ProceduralSpecifyPathInput input;
      input.staticID = srcStaticID;
      input.handle = inputHandles[i];
      input.low = static_cast<uint64_t>(srcOffset) + inputLows[i];
      input.width = inputWidths[i];
      input.lsb = static_cast<uint64_t>(srcOffset) + inputLsbs[i];
      rule.inputs.push_back(input);
      if (srcStaticID >= state.sourceBitmap.size()) {
        state.sourceBitmap.resize(static_cast<size_t>(srcStaticID) + 1, 0);
        state.sourceRefsByStaticID.resize(static_cast<size_t>(srcStaticID) + 1);
      }
      if (!state.sourceBitmap[srcStaticID]) {
        state.sourceBitmap[srcStaticID] = 1;
        state.sourceStaticIDs.push_back(srcStaticID);
      }
      state.sourceRefsByStaticID[srcStaticID].push_back(
          {destIndex, ruleIndex, i});
      talos_rt_note_event_index_unlocked(context, TALOS_RT_STABLE_HANDLE_STATIC,
                                         srcStaticID, false);
    }
    dest.rules.push_back(std::move(rule));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" void talos_rt_v1_scheduler_procedural_path_mark_activation(
    talos_rt_context *context) {
  if (!context || !context->proceduralSpecifyPaths)
    return;
  ContextMutexLock lock(context);
  ProceduralSpecifyPathState *state = context->proceduralSpecifyPaths.get();
  if (!state)
    return;
  uint64_t token = context->activeLogicalProcessToken;
  if (token == 0)
    return;
  if (state->cachedToken == token) {
    state->cachedActivation = {context->schedulerTime,
                               state->activationEpoch};
    return;
  }
  TALOS_RT_TRY { state->setActivation(token, context->schedulerTime); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
  }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_procedural_path_store(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t siteID, uint32_t nonblocking, uint64_t nbaDelay,
    const uint8_t *value, const uint8_t *unknown) {
  if (!context || !context->execution || !valuePlane || bitWidth == 0 ||
      nonblocking > 1 || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  // IEEE 1800-2023 11.5.1: an out-of-range or unknown dynamic selection is a
  // no-op.
  if (bitOffset == UINT64_MAX)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    uint32_t staticID = 0;
    int64_t signedOffset = 0;
    if (!decodeNativeStatic(bitOffset, staticID, signedOffset)) {
      if (nonblocking)
        return talos_rt_v1_scheduler_nba(context, valuePlane, unknownPlane,
                                         planeBitCount, bitOffset, bitWidth,
                                         nbaDelay, value, unknown);
      ContextMutexLock lock(context);
      return proceduralPathFallbackBlockingStoreUnlocked(
          context, valuePlane, unknownPlane, planeBitCount, bitOffset, bitWidth,
          value, unknown);
    }

    bool fallbackNonblocking = false;
    {
      ContextMutexLock lock(context);
      ProceduralSpecifyPathState *state = context->proceduralSpecifyPaths.get();
      ProceduralSpecifyPathDest *dest =
          state ? state->findDest(staticID) : nullptr;
      if (!dest) {
        // Non-destination static storage (e.g. a task formal `ref` bound to an
        // ordinary variable): fall back to normal store or NBA semantics.
        if (nonblocking) {
          fallbackNonblocking = true;
        } else {
          return proceduralPathFallbackBlockingStoreUnlocked(
              context, valuePlane, unknownPlane, planeBitCount, bitOffset,
              bitWidth, value, unknown);
        }
      }
      if (!fallbackNonblocking) {
        if (!validInertialStatePlanesUnlocked(context, valuePlane, unknownPlane,
                                              planeBitCount))
          return TALOS_RT_INVALID_HANDLE;
        const NativeStaticState *nativeState =
            findNativeStaticState(context, staticID);
        if (!nativeState)
          return TALOS_RT_INVALID_HANDLE;

        const uint64_t destWidth = dest->width;
        const uint64_t destRootHandle = dest->rootHandle;
        const uint64_t resolvedSiteID = dest->siteID;
        const bool pulseControlled = dest->anyPulseControlled;

        // Clip dynamic selections to the destination root bounds (11.5.1).
        int64_t writeBegin = signedOffset;
        __int128 writeEnd = static_cast<__int128>(signedOffset) +
                            static_cast<__int128>(bitWidth);
        if (writeEnd <= 0 || writeBegin >= static_cast<int64_t>(destWidth))
          return TALOS_RT_OK;
        uint64_t firstBit =
            writeBegin < 0 ? static_cast<uint64_t>(-writeBegin) : 0;
        uint64_t endBit = writeEnd > static_cast<__int128>(destWidth)
                              ? static_cast<uint64_t>(
                                    static_cast<__int128>(destWidth) -
                                    writeBegin)
                              : bitWidth;

        uint64_t activationTime = context->schedulerTime;
        uint64_t activationEpoch = state->activationEpoch;
        uint64_t token = context->activeLogicalProcessToken;
        if (token != 0 && (state->cachedToken != 0 ||
                           !state->processActivations.empty())) {
          if (const auto *act = state->findActivation(token)) {
            activationTime = act->time;
            activationEpoch = act->epoch;
          }
        }

        InertialDriverSite site{resolvedSiteID, 0, true};
        InertialPathPending &pending =
            dest->pending ? *dest->pending : context->inertialPathPending[site];
        size_t destBytes = static_cast<size_t>((destWidth - 1) / 8 + 1);
        auto cancelScheduled = [&](uint64_t bit) {
          size_t index = static_cast<size_t>(bit);
          if (index >= pending.scheduledSequence.size() ||
              pending.scheduledSequence[index] == 0)
            return;
          uint64_t sequence = pending.scheduledSequence[index];
          if (context->saif) {
            auto leading = context->scheduledInertialPathNBAs.find(
                {pending.scheduledDueTime[index], sequence});
            if (leading != context->scheduledInertialPathNBAs.end())
              talos_rt_saif_reject_pulse_unlocked(context, leading->second,
                                                  bitOffset, bitWidth, value,
                                                  unknown);
          }
          context->scheduledInertialPathNBAs.erase(
              {pending.scheduledDueTime[index], sequence});
          if (index < pending.liveSequences.size() &&
              !pending.liveSequences[index].empty()) {
            auto &live = pending.liveSequences[index];
            live.erase(std::remove(live.begin(), live.end(), sequence),
                       live.end());
            if (!live.empty()) {
              uint64_t prevSeq = live.back();
              for (const auto &[k, u] : context->scheduledInertialPathNBAs) {
                if (k.sequence == prevSeq && u.inertialSite == site &&
                    u.inertialPathBit == bit) {
                  pending.scheduledDueTime[index] = k.time;
                  pending.scheduledSequence[index] = k.sequence;
                  setByteBit(pending.targetValue.data(), bit,
                             u.inlineValue != 0);
                  setByteBit(pending.targetUnknown.data(), bit,
                             u.inlineUnknown != 0);
                  return;
                }
              }
              live.clear();
            }
          }
          pending.scheduledDueTime[index] = 0;
          pending.scheduledSequence[index] = 0;
        };
        auto cancelAllScheduled = [&](uint64_t bit) {
          while (static_cast<size_t>(bit) < pending.scheduledSequence.size() &&
                 pending.scheduledSequence[static_cast<size_t>(bit)] != 0)
            cancelScheduled(bit);
        };
        if (pending.destination != destRootHandle ||
            pending.width != destWidth ||
            pending.pulseControlled != pulseControlled) {
          for (uint64_t bit = 0; bit != pending.width; ++bit)
            cancelAllScheduled(bit);
          pending = InertialPathPending{};
          pending.destination = destRootHandle;
          pending.width = destWidth;
          pending.pulseControlled = pulseControlled;
          pending.generation.assign(static_cast<size_t>(destWidth), 1);
          pending.targetValue.assign(destBytes, 0);
          pending.targetUnknown.assign(destBytes, 0);
          pending.valid.assign(static_cast<size_t>(destWidth), 0);
          pending.delayed.assign(static_cast<size_t>(destWidth), 0);
          pending.scheduledDueTime.assign(static_cast<size_t>(destWidth), 0);
          pending.scheduledSequence.assign(static_cast<size_t>(destWidth), 0);
          if (pulseControlled)
            pending.liveSequences.resize(static_cast<size_t>(destWidth));
        }

        auto currentBit = [&](bool unknownBit, uint64_t bit) {
          uint64_t absolute = nativeState->bitOffset + bit;
          return absolute < planeBitCount &&
                 byteBit(unknownBit ? unknownPlane : valuePlane, absolute);
        };
        auto commitImmediateStorage = [&](uint64_t bit, bool nextValue,
                                          bool nextUnknown) {
          uint64_t handle =
              nativeHandleOffset(destRootHandle, static_cast<int64_t>(bit));
          if (handle == UINT64_MAX)
            return TALOS_RT_INVALID_HANDLE;
          uint8_t oldValue = currentBit(false, bit) ? 1 : 0;
          uint8_t oldUnknown = currentBit(true, bit) ? 1 : 0;
          uint8_t storedValue = nextValue ? 1 : 0;
          uint8_t storedUnknown = nextUnknown ? 1 : 0;
          uint8_t changedFlag = 0;
          talos_rt_status status = talos_rt_v1_native_state_store_plane(
              context, valuePlane, planeBitCount, handle, 1, 0, &storedValue,
              &changedFlag);
          if (status != TALOS_RT_OK)
            return status;
          if (unknownPlane) {
            status = talos_rt_v1_native_state_store_plane(
                context, unknownPlane, planeBitCount, handle, 1, 1,
                &storedUnknown, &changedFlag);
            if (status != TALOS_RT_OK)
              return status;
          }
          uint8_t finalValue = currentBit(false, bit) ? 1 : 0;
          uint8_t finalUnknown = currentBit(true, bit) ? 1 : 0;
          if (oldValue != finalValue || oldUnknown != finalUnknown)
            talos_rt_v1_scheduler_signal_transition(
                context, handle, 1, &oldValue, &oldUnknown, &finalValue,
                &finalUnknown);
          return context->schedulerStatus;
        };

        const uint32_t enqueueRegion =
            nonblocking ? TALOS_RT_REGION_NBA : TALOS_RT_REGION_ACTIVE;
        bool hasCachedOrder = false;
        uint64_t cachedOrderDelta = 0;
        UpdateOrder cachedOrder;
        auto enqueueAt = [&](uint64_t bit, uint64_t dueTime, bool targetValue,
                             bool targetUnknown, bool keepExisting) {
          if (!nonblocking && dueTime == context->schedulerTime)
            return commitImmediateStorage(bit, targetValue, targetUnknown) ==
                   TALOS_RT_OK;
          if (context->nextSchedulerSequence == 0 ||
              context->nextSchedulerSequence == UINT64_MAX)
            return false;
          uint64_t delta = dueTime - context->schedulerTime;
          if (!hasCachedOrder || cachedOrderDelta != delta) {
            if (UpdateOrder::ask(context, enqueueRegion, delta,
                                 UpdateOrder::Target::Variable,
                                 cachedOrder) != TALOS_RT_OK)
              return false;
            cachedOrderDelta = delta;
            hasCachedOrder = true;
          }
          ScheduledNBA update;
          if (context->saif) {
            update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
            update.saifInputTime = context->schedulerTime;
          }
          update.valuePlane = valuePlane;
          update.unknownPlane = unknownPlane;
          update.planeBitCount = planeBitCount;
          update.bitOffset =
              nativeHandleOffset(destRootHandle, static_cast<int64_t>(bit));
          if (update.bitOffset == UINT64_MAX)
            return false;
          update.bitWidth = 1;
          update.driver = false;
          update.execRegion = enqueueRegion;
          update.sequence = cachedOrder.next(context);
          update.dueTime = dueTime;
          update.inertialSite = site;
          update.commitGuard = NBACommitGuard::InertialPath;
          update.inertialPathBit = bit;
          update.inertialPathGeneration =
              pending.generation[static_cast<size_t>(bit)];
          update.inlinePacked = true;
          update.inlineValue = targetValue ? 1 : 0;
          update.inlineUnknown = targetUnknown ? 1 : 0;
          InertialKey key{update.dueTime, update.sequence};
          if (context->saif)
            talos_rt_saif_event_issued_unlocked(context, update);
          if (!context->scheduledInertialPathNBAs
                   .emplace(key, std::move(update))
                   .second)
            return false;
          size_t index = static_cast<size_t>(bit);
          uint64_t existingSeq = pending.scheduledSequence[index];
          uint64_t existingDue = pending.scheduledDueTime[index];
          if (keepExisting && existingSeq != 0) {
            if (pending.liveSequences.size() < static_cast<size_t>(destWidth))
              pending.liveSequences.resize(static_cast<size_t>(destWidth));
            auto &live = pending.liveSequences[index];
            if (live.empty())
              live.push_back(existingSeq);
            live.push_back(key.sequence);
            if (key.time >= existingDue) {
              pending.scheduledDueTime[index] = key.time;
              pending.scheduledSequence[index] = key.sequence;
            }
          } else {
            pending.scheduledDueTime[index] = key.time;
            pending.scheduledSequence[index] = key.sequence;
            if (pending.pulseControlled ||
                (index < pending.liveSequences.size() &&
                 !pending.liveSequences[index].empty())) {
              if (pending.liveSequences.size() < static_cast<size_t>(destWidth))
                pending.liveSequences.resize(static_cast<size_t>(destWidth));
              pending.liveSequences[index].push_back(key.sequence);
            }
          }
          return true;
        };

        // Precompute eligibility once across all bits when every rule covers
        // the whole destination with bit-independent activation state.
        constexpr size_t kUniformBestCap = 8;
        const ProceduralSpecifyPathRule *uniformBestRules[kUniformBestCap];
        size_t uniformBestCount = 0;
        bool uniformWholeDest = true;
        bool uniformHasEligible = false;
        uint64_t uniformBestTime = 0;
        bool uniformNeedsMarkUsed = false;
        for (const ProceduralSpecifyPathRule &rule : dest->rules) {
          if (!rule.bitEdgeTime.empty() || rule.outputLow != 0 ||
              rule.outputWidth != destWidth) {
            uniformWholeDest = false;
            break;
          }
          if ((rule.activeMask[0] & 1) == 0)
            continue;
          if (rule.lastEdgeTime < activationTime)
            continue;
          if (rule.lastEdgeTime == activationTime &&
              rule.lastEdgeEpoch < activationEpoch &&
              activationEpoch > rule.usedEpoch) {
            uniformWholeDest = false;
            break;
          }
          if (!uniformHasEligible || rule.lastEdgeTime > uniformBestTime) {
            uniformHasEligible = true;
            uniformBestTime = rule.lastEdgeTime;
            uniformBestCount = 0;
            uniformBestRules[uniformBestCount++] = &rule;
          } else if (rule.lastEdgeTime == uniformBestTime) {
            if (uniformBestCount < kUniformBestCap) {
              uniformBestRules[uniformBestCount++] = &rule;
            } else {
              uniformWholeDest = false;
              break;
            }
          }
          if (rule.usedEpoch == UINT64_MAX)
            uniformNeedsMarkUsed = true;
        }
        uint64_t uniformUsedBitsMask = 0;

        constexpr uint8_t noTransition = UINT8_MAX;
        constexpr uint8_t transitionTable[4][4] = {{noTransition, 0, 6, 2},
                                                   {1, noTransition, 8, 4},
                                                   {9, 7, noTransition, 10},
                                                   {5, 3, 11, noTransition}};

        for (uint64_t i = firstBit; i != endBit; ++i) {
          uint64_t b =
              static_cast<uint64_t>(writeBegin + static_cast<int64_t>(i));
          size_t index = static_cast<size_t>(b);
          bool targetValue = byteBit(value, i);
          bool targetUnknown = unknownPlane && unknown && byteBit(unknown, i);
          bool curValue = currentBit(false, b);
          bool curUnknown = currentBit(true, b);

          // IEEE 1800-2023 30.5.3: active paths to bit `b` are those whose
          // source transitioned most recently in time (at or after this
          // activation's wake time) and whose condition was true at that
          // transition. Within one time step, a later evaluation epoch may
          // consume an unused same-time edge (e.g., a derived event waking on
          // #0), while activations from the same epoch share it and
          // later-epoch unrelated writers override once used.
          auto ruleEligible = [&](const ProceduralSpecifyPathRule &rule,
                                  uint64_t &edgeTime,
                                  uint64_t &edgeEpoch) -> bool {
            if (b < rule.outputLow || b >= rule.outputLow + rule.outputWidth)
              return false;
            if (!byteBit(rule.activeMask.data(), b))
              return false;
            edgeTime = rule.bitEdgeTime.empty()
                           ? rule.lastEdgeTime
                           : rule.bitEdgeTime[b - rule.outputLow];
            edgeEpoch = rule.bitEdgeEpoch.empty()
                            ? rule.lastEdgeEpoch
                            : rule.bitEdgeEpoch[b - rule.outputLow];
            if (edgeTime < activationTime)
              return false;
            if (edgeTime == activationTime && edgeEpoch < activationEpoch &&
                byteBit(rule.usedMask.data(), b) &&
                activationEpoch > rule.usedEpoch)
              return false;
            return true;
          };

          bool hasEligible = false;
          uint64_t bestTime = 0;
          if (uniformWholeDest) {
            hasEligible = uniformHasEligible;
            bestTime = uniformBestTime;
          } else {
            for (const ProceduralSpecifyPathRule &rule : dest->rules) {
              uint64_t edgeTime = 0;
              uint64_t edgeEpoch = 0;
              if (!ruleEligible(rule, edgeTime, edgeEpoch))
                continue;
              if (!hasEligible || edgeTime > bestTime) {
                hasEligible = true;
                bestTime = edgeTime;
              }
            }
          }

          bool sameTarget =
              pending.valid[index] &&
              byteBit(pending.targetValue.data(), b) == targetValue &&
              byteBit(pending.targetUnknown.data(), b) == targetUnknown;
          bool pendingSame = sameTarget && hasEligible && pending.delayed[index];
          if (pendingSame)
            continue;

          bool hasPending = pending.scheduledSequence[index] != 0;
          bool prevVal =
              hasPending ? byteBit(pending.targetValue.data(), b) : curValue;
          bool prevUnk =
              hasPending ? byteBit(pending.targetUnknown.data(), b) : curUnknown;
          uint8_t fromSymbol = prevUnk ? (prevVal ? 3 : 2) : (prevVal ? 1 : 0);
          uint8_t toSymbol =
              targetUnknown ? (targetValue ? 3 : 2) : (targetValue ? 1 : 0);
          bool differs = curValue != targetValue || curUnknown != targetUnknown;
          bool changed = differs || hasPending;

          if (!hasEligible) {
            uint64_t delay = nonblocking ? nbaDelay : 0;
            if (context->saifReferenceModel)
              delay = 0;
            uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                                   ? UINT64_MAX
                                   : context->schedulerTime + delay;
            if (nonblocking) {
              // IEEE 1800-2023 10.4.2: nonblocking assignments use transport
              // semantics. Cancel an existing path-delayed update only when
              // this unqualified NBA arrives at or before it; preserve
              // independent future NBAs.
              if (hasPending && pending.delayed[index] &&
                  dueTime <= pending.scheduledDueTime[index]) {
                cancelAllScheduled(b);
                hasPending = false;
              }
              bool keepExisting = hasPending;
              if (differs || hasPending) {
                uint64_t prevDue = pending.scheduledDueTime[index];
                if (!enqueueAt(b, dueTime, targetValue, targetUnknown,
                               keepExisting))
                  return TALOS_RT_OUT_OF_RESOURCES;
                if (!keepExisting || dueTime >= prevDue) {
                  setByteBit(pending.targetValue.data(), b, targetValue);
                  setByteBit(pending.targetUnknown.data(), b, targetUnknown);
                  pending.valid[index] = 1;
                  pending.delayed[index] = 0;
                }
              } else {
                pending.valid[index] = 0;
                pending.delayed[index] = 0;
              }
              continue;
            }
            bool cancelledDelayed = hasPending && pending.delayed[index];
            if (cancelledDelayed)
              cancelAllScheduled(b);
            if ((differs || cancelledDelayed) &&
                !enqueueAt(b, dueTime, targetValue, targetUnknown,
                           /*keepExisting=*/false))
              return TALOS_RT_OUT_OF_RESOURCES;
            if (pending.scheduledSequence[index] == 0) {
              pending.valid[index] = 0;
              pending.delayed[index] = 0;
            }
            continue;
          }

          if (fromSymbol == toSymbol) {
            if (!hasPending) {
              pending.valid[index] = 0;
              pending.delayed[index] = 0;
            }
            continue;
          }

          uint8_t transIdx = transitionTable[fromSymbol][toSymbol];
          if (transIdx == noTransition)
            return TALOS_RT_INVALID_ARGUMENT;

          uint64_t minDelay = UINT64_MAX;
          uint64_t minReject = UINT64_MAX;
          uint64_t minError = UINT64_MAX;
          uint8_t minPulseFlags = 0;
          if (uniformWholeDest) {
            if (uniformBestCount == 1) {
              const ProceduralSpecifyPathRule &rule = *uniformBestRules[0];
              minDelay = rule.delays[transIdx];
              if (pending.pulseControlled) {
                minReject = rule.pulseReject[transIdx];
                minError = rule.pulseError[transIdx];
                minPulseFlags =
                    ((rule.flags & TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT) !=
                             0
                         ? TALOS_RT_INERTIAL_PATH_ON_DETECT
                         : 0) |
                    ((rule.flags &
                      TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED) != 0
                         ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                         : 0);
              }
            } else {
              for (size_t ri = 0; ri != uniformBestCount; ++ri) {
                const ProceduralSpecifyPathRule &rule = *uniformBestRules[ri];
                uint64_t d = rule.delays[transIdx];
                if (d < minDelay) {
                  minDelay = d;
                  if (pending.pulseControlled) {
                    minReject = rule.pulseReject[transIdx];
                    minError = rule.pulseError[transIdx];
                    minPulseFlags =
                        ((rule.flags &
                          TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT) != 0
                             ? TALOS_RT_INERTIAL_PATH_ON_DETECT
                             : 0) |
                        ((rule.flags &
                          TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED) != 0
                             ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                             : 0);
                  }
                }
              }
            }
          } else {
            for (const ProceduralSpecifyPathRule &rule : dest->rules) {
              uint64_t edgeTime = 0;
              uint64_t edgeEpoch = 0;
              if (!ruleEligible(rule, edgeTime, edgeEpoch))
                continue;
              if (edgeTime != bestTime)
                continue;
              uint64_t d = rule.delays[transIdx];
              if (d < minDelay) {
                minDelay = d;
                minReject = rule.pulseReject[transIdx];
                minError = rule.pulseError[transIdx];
                minPulseFlags =
                    ((rule.flags & TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT) !=
                             0
                         ? TALOS_RT_INERTIAL_PATH_ON_DETECT
                         : 0) |
                    ((rule.flags &
                      TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED) != 0
                         ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                         : 0);
              }
            }
          }
          if (minDelay == UINT64_MAX)
            return TALOS_RT_INVALID_ARGUMENT;

          if (changed) {
            if (uniformWholeDest && destWidth <= 64) {
              if (uniformNeedsMarkUsed)
                uniformUsedBitsMask |= (uint64_t{1} << b);
            } else {
              for (ProceduralSpecifyPathRule &rule : dest->rules) {
                uint64_t edgeTime = 0;
                uint64_t edgeEpoch = 0;
                if (!ruleEligible(rule, edgeTime, edgeEpoch))
                  continue;
                if (!byteBit(rule.usedMask.data(), b)) {
                  setByteBit(rule.usedMask.data(), b, true);
                  if (rule.usedEpoch == UINT64_MAX)
                    rule.usedEpoch = std::max(edgeEpoch, activationEpoch);
                }
              }
            }
          }

          uint64_t elapsed = context->schedulerTime >= bestTime
                                 ? context->schedulerTime - bestTime
                                 : 0;
          uint64_t delay = elapsed >= minDelay ? 0 : minDelay - elapsed;
          if (nonblocking && nbaDelay > delay)
            delay = nbaDelay;
          if (context->saifReferenceModel) {
            delay = 0;
            minReject = 0;
            minError = 0;
          }
          uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                                 ? UINT64_MAX
                                 : context->schedulerTime + delay;

          uint64_t leadingSequence = pending.scheduledSequence[index];
          uint64_t leadingDue = pending.scheduledDueTime[index];
          if (leadingSequence == 0) {
            if (!enqueueAt(b, dueTime, targetValue, targetUnknown,
                           /*keepExisting=*/false))
              return TALOS_RT_OUT_OF_RESOURCES;
            if (!nonblocking && delay == 0) {
              pending.valid[index] = 0;
              pending.delayed[index] = 0;
            } else {
              setByteBit(pending.targetValue.data(), b, targetValue);
              setByteBit(pending.targetUnknown.data(), b, targetUnknown);
              pending.valid[index] = 1;
              pending.delayed[index] = 1;
            }
            continue;
          }

          // IEEE 1800-2023 30.7: classify the pulse between the leading
          // scheduled update and this trailing update using the trailing edge's
          // limits (defaulting to minDelay when no explicit PATHPULSE$ limits
          // apply).
          uint64_t rejectLimit = pending.pulseControlled ? minReject : minDelay;
          uint64_t errorLimit = pending.pulseControlled ? minError : minDelay;
          bool negative = dueTime < leadingDue;
          uint64_t width =
              negative ? leadingDue - dueTime : dueTime - leadingDue;
          bool showCancelled =
              pending.pulseControlled &&
              (minPulseFlags & TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED) != 0;
          bool onDetect =
              pending.pulseControlled &&
              (minPulseFlags & TALOS_RT_INERTIAL_PATH_ON_DETECT) != 0;
          bool passPulse = !negative && width >= errorLimit;
          bool xPulse =
              (!negative && width >= rejectLimit && width < errorLimit) ||
              (negative && showCancelled);
          if (passPulse) {
            if (!enqueueAt(b, dueTime, targetValue, targetUnknown,
                           /*keepExisting=*/true))
              return TALOS_RT_OUT_OF_RESOURCES;
            setByteBit(pending.targetValue.data(), b, targetValue);
            setByteBit(pending.targetUnknown.data(), b, targetUnknown);
            pending.valid[index] = 1;
            pending.delayed[index] = 1;
          } else if (xPulse) {
            cancelScheduled(b);
            uint64_t xDue = onDetect ? context->schedulerTime
                                     : std::min(leadingDue, dueTime);
            uint64_t finalDue =
                negative ? std::max(leadingDue, dueTime) : dueTime;
            if (!enqueueAt(b, xDue, false, true, /*keepExisting=*/true) ||
                !enqueueAt(b, finalDue, targetValue, targetUnknown,
                           /*keepExisting=*/true))
              return TALOS_RT_OUT_OF_RESOURCES;
            setByteBit(pending.targetValue.data(), b, targetValue);
            setByteBit(pending.targetUnknown.data(), b, targetUnknown);
            pending.valid[index] = 1;
            pending.delayed[index] = 1;
          } else {
            cancelScheduled(b);
            bool stillPending = pending.scheduledSequence[index] != 0;
            bool baseVal = stillPending ? byteBit(pending.targetValue.data(), b)
                                        : curValue;
            bool baseUnk = stillPending
                               ? byteBit(pending.targetUnknown.data(), b)
                               : curUnknown;
            bool needsTrailing =
                baseVal != targetValue || baseUnk != targetUnknown;
            if (needsTrailing) {
              if (!enqueueAt(b, dueTime, targetValue, targetUnknown,
                             /*keepExisting=*/stillPending))
                return TALOS_RT_OUT_OF_RESOURCES;
              if (!nonblocking && delay == 0 && !stillPending) {
                pending.valid[index] = 0;
                pending.delayed[index] = 0;
              } else {
                setByteBit(pending.targetValue.data(), b, targetValue);
                setByteBit(pending.targetUnknown.data(), b, targetUnknown);
                pending.valid[index] = 1;
                pending.delayed[index] = 1;
              }
            } else if (!stillPending) {
              pending.valid[index] = 0;
              pending.delayed[index] = 0;
            }
          }
        }

        if (uniformUsedBitsMask != 0) {
          for (ProceduralSpecifyPathRule &rule : dest->rules) {
            if ((rule.activeMask[0] & 1) == 0 ||
                rule.lastEdgeTime < activationTime)
              continue;
            for (size_t byteIdx = 0; byteIdx != rule.usedMask.size();
                 ++byteIdx) {
              uint8_t bits = static_cast<uint8_t>(
                  (uniformUsedBitsMask >> (byteIdx * 8)) & 0xFFu);
              if (bits)
                rule.usedMask[byteIdx] |= bits;
            }
            if (rule.usedEpoch == UINT64_MAX)
              rule.usedEpoch = std::max(rule.lastEdgeEpoch, activationEpoch);
          }
        }
        return TALOS_RT_OK;
      }
    }
    return talos_rt_v1_scheduler_nba(context, valuePlane, unknownPlane,
                                     planeBitCount, bitOffset, bitWidth,
                                     nbaDelay, value, unknown);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_driver_strength_pair(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t lowBitOffset, uint64_t highBitOffset,
    uint64_t bitWidth, uint64_t codeUnit, uint32_t component,
    uint64_t riseDelay, uint64_t fallDelay, uint64_t turnoffDelay,
    const uint8_t *lowValue, const uint8_t *lowUnknown,
    const uint8_t *highValue, const uint8_t *highUnknown,
    const uint8_t *transitionValue, const uint8_t *transitionUnknown) {
  if (context && context->saifReferenceModel)
    riseDelay = fallDelay = turnoffDelay = 0;
  if (!context || !context->execution || !valuePlane ||
      (!unknownPlane && !context->twoState()) || bitWidth == 0 ||
      codeUnit == UINT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!validInertialStatePlanesUnlocked(context, valuePlane, unknownPlane,
                                          planeBitCount))
      return TALOS_RT_INVALID_HANDLE;
    InertialDriverSite site{codeUnit, component};
    auto cancelPending = [&] {
      if (context->saif && !context->saifReferenceModel)
        for (size_t i = 0; i + 1 < context->scheduledNBAs.size(); ++i) {
          const auto &lo = context->scheduledNBAs[i];
          const auto &hi = context->scheduledNBAs[i + 1];
          if (lo.inertialSite == site && hi.inertialSite == site)
            talos_rt_saif_reject_pair_unlocked(
                context, lo, hi, lowBitOffset, highBitOffset, bitWidth,
                lowValue, lowUnknown, highValue, highUnknown);
        }
      context->scheduledNBAs.erase(
          std::remove_if(context->scheduledNBAs.begin(),
                         context->scheduledNBAs.end(),
                         [&](const ScheduledNBA &update) {
                           return update.inertialSite == site;
                         }),
          context->scheduledNBAs.end());
      context->inertialDriverPending.erase(site);
    };
    if (lowBitOffset == UINT64_MAX || highBitOffset == UINT64_MAX) {
      cancelPending();
      return lowBitOffset == highBitOffset ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_HANDLE;
    }
    uint64_t byteCount = (bitWidth - 1) / 8 + 1;
    if (!lowValue || !lowUnknown || !highValue || !highUnknown ||
        !transitionValue || !transitionUnknown ||
        byteCount > std::numeric_limits<size_t>::max())
      return TALOS_RT_INVALID_ARGUMENT;

    struct Selection {
      uint32_t staticID = 0;
      int64_t offset = 0;
      uint64_t first = 0;
      uint64_t width = 0;
      uint64_t handle = UINT64_MAX;
      const NativeStaticState *state = nullptr;
    };
    auto select = [&](uint64_t handle) -> std::optional<Selection> {
      Selection selected;
      if (!decodeNativeStatic(handle, selected.staticID, selected.offset))
        return std::nullopt;
      selected.state = findNativeStaticState(context, selected.staticID);
      if (!selected.state)
        return std::nullopt;
      __int128 firstWide =
          std::max<__int128>(0, -static_cast<__int128>(selected.offset));
      __int128 lastWide = std::min<__int128>(
          bitWidth,
          static_cast<__int128>(selected.state->bitWidth) - selected.offset);
      if (firstWide >= lastWide) {
        selected.first = bitWidth;
        return selected;
      }
      selected.first = static_cast<uint64_t>(firstWide);
      selected.width = static_cast<uint64_t>(lastWide - firstWide);
      __int128 offsetWide = static_cast<__int128>(selected.offset) + firstWide;
      if (offsetWide < 0 || offsetWide > INT64_MAX)
        return std::nullopt;
      selected.offset = static_cast<int64_t>(offsetWide);
      selected.handle = talos::designbytecode::encodeStaticHandle(
          selected.staticID, selected.offset);
      if (selected.handle == UINT64_MAX)
        return std::nullopt;
      return selected;
    };
    std::optional<Selection> low = select(lowBitOffset);
    std::optional<Selection> high = select(highBitOffset);
    if (!low || !high)
      return TALOS_RT_INVALID_HANDLE;
    if (low->width == 0 || high->width == 0) {
      cancelPending();
      return low->width == high->width && low->first == high->first
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
    if (low->first != high->first || low->width != high->width)
      return TALOS_RT_INVALID_HANDLE;
    if (static_cast<__int128>(low->offset) + low->width - 1 > INT64_MAX ||
        static_cast<__int128>(high->offset) + high->width - 1 > INT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    if (!validInertialStrengthPairUnlocked(context, *low->state, low->offset,
                                           *high->state, high->offset,
                                           low->width))
      return TALOS_RT_INVALID_HANDLE;

    uint64_t selectedBytes = (low->width - 1) / 8 + 1;
    auto copySelected = [&](const uint8_t *source) {
      std::vector<uint8_t> result(static_cast<size_t>(selectedBytes), 0);
      for (uint64_t bit = 0; bit != low->width; ++bit)
        if (byteBit(source, low->first + bit))
          setByteBit(result.data(), bit, true);
      return result;
    };
    std::vector<uint8_t> targetLowValue = copySelected(lowValue);
    std::vector<uint8_t> targetLowUnknown = copySelected(lowUnknown);
    std::vector<uint8_t> targetHighValue = copySelected(highValue);
    std::vector<uint8_t> targetHighUnknown = copySelected(highUnknown);
    std::vector<uint8_t> targetTransitionValue = copySelected(transitionValue);
    std::vector<uint8_t> targetTransitionUnknown =
        copySelected(transitionUnknown);
    if (auto pending = context->inertialDriverPending.find(site);
        pending != context->inertialDriverPending.end() &&
        pending->second.destination == low->handle &&
        pending->second.secondDestination == high->handle &&
        pending->second.width == low->width &&
        pending->second.value == targetLowValue &&
        pending->second.unknown == targetLowUnknown &&
        pending->second.secondValue == targetHighValue &&
        pending->second.secondUnknown == targetHighUnknown)
      return TALOS_RT_OK;

    cancelPending();
    auto currentBit = [&](const Selection &selection, bool unknown,
                          uint64_t bit) {
      uint64_t absolute = selection.state->bitOffset +
                          static_cast<uint64_t>(selection.offset) + bit;
      const auto &plane = unknown ? context->stateUnknown : context->stateValue;
      return absolute / 64 < plane.size() &&
             ((plane[absolute / 64] >> (absolute % 64)) & 1) != 0;
    };
    auto targetBit = [](const std::vector<uint8_t> &plane, uint64_t bit) {
      return byteBit(plane.data(), bit);
    };
    uint64_t changedBits = 0;
    for (uint64_t bit = 0; bit != low->width; ++bit) {
      bool lowChanged =
          currentBit(*low, false, bit) != targetBit(targetLowValue, bit) ||
          currentBit(*low, true, bit) != targetBit(targetLowUnknown, bit);
      bool highChanged =
          currentBit(*high, false, bit) != targetBit(targetHighValue, bit) ||
          currentBit(*high, true, bit) != targetBit(targetHighUnknown, bit);
      changedBits += lowChanged || highChanged;
    }
    if (changedBits == 0)
      return TALOS_RT_OK;
    __uint128_t updateCount = static_cast<__uint128_t>(changedBits) * 2;
    if (context->nextSchedulerSequence == 0 ||
        updateCount > static_cast<__uint128_t>(UINT64_MAX) -
                          context->nextSchedulerSequence)
      return TALOS_RT_OUT_OF_RESOURCES;

    auto delayFor = [&](uint64_t bit) {
      bool value = targetBit(targetTransitionValue, bit);
      bool unknown = targetBit(targetTransitionUnknown, bit);
      if (!unknown)
        return value ? riseDelay : fallDelay;
      return value ? turnoffDelay
                   : std::min({riseDelay, fallDelay, turnoffDelay});
    };
    auto enqueue = [&](const Selection &selection, uint64_t bit, bool value,
                       bool unknown, uint64_t delay, bool final) {
      ScheduledNBA update;
      if (context->saif) {
        update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
        update.saifInputTime = context->schedulerTime;
      }
      update.valuePlane = valuePlane;
      update.unknownPlane = unknownPlane;
      update.planeBitCount = planeBitCount;
      update.bitOffset = talos::designbytecode::encodeStaticHandle(
          selection.staticID, selection.offset + static_cast<int64_t>(bit));
      update.bitWidth = 1;
      update.driver = true;
      update.deferDriverResolution = !final;
      update.forceDriverResolution = final;
      update.execRegion = TALOS_RT_REGION_ACTIVE;
      update.sequence = UpdateOrder::withoutCaptures(context);
      update.dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
      update.inertialSite = site;
      update.inlinePacked = true;
      update.inlineValue = value;
      update.inlineUnknown = unknown;
      if (context->saif)
        talos_rt_saif_event_issued_unlocked(context, update);
      context->enqueueNBA(std::move(update));
    };
    for (uint64_t bit = 0; bit != low->width; ++bit) {
      bool lowChanged =
          currentBit(*low, false, bit) != targetBit(targetLowValue, bit) ||
          currentBit(*low, true, bit) != targetBit(targetLowUnknown, bit);
      bool highChanged =
          currentBit(*high, false, bit) != targetBit(targetHighValue, bit) ||
          currentBit(*high, true, bit) != targetBit(targetHighUnknown, bit);
      if (!lowChanged && !highChanged)
        continue;
      uint64_t delay = delayFor(bit);
      enqueue(*low, bit, targetBit(targetLowValue, bit),
              targetBit(targetLowUnknown, bit), delay, false);
      enqueue(*high, bit, targetBit(targetHighValue, bit),
              targetBit(targetHighUnknown, bit), delay, true);
    }
    InertialDriverPending pending;
    pending.destination = low->handle;
    pending.width = low->width;
    pending.value = std::move(targetLowValue);
    pending.unknown = std::move(targetLowUnknown);
    pending.remaining = static_cast<uint64_t>(updateCount);
    pending.secondDestination = high->handle;
    pending.secondValue = std::move(targetHighValue);
    pending.secondUnknown = std::move(targetHighUnknown);
    context->inertialDriverPending.emplace(site, std::move(pending));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

template <bool PulseControlled>
static talos_rt_status schedulerInertialPathStrengthPair(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t lowBitOffset, uint64_t highBitOffset,
    uint64_t bitWidth, uint64_t codeUnit, uint32_t component, uint32_t group,
    uint32_t groupCount, uint32_t pulseFlags, uint64_t riseDelay,
    uint64_t fallDelay, uint64_t turnoffDelay, uint64_t pulseReject,
    uint64_t pulseError, const uint8_t *lowValue, const uint8_t *lowUnknown,
    const uint8_t *highValue, const uint8_t *highUnknown,
    const uint8_t *transitionValue, const uint8_t *transitionUnknown,
    const uint8_t *activeMask, const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask, const uint8_t *pulseTransitionMasks) {
  if (context && context->saifReferenceModel) {
    riseDelay = fallDelay = turnoffDelay = 0;
    if (pulseReject != UINT64_MAX)
      pulseReject = 0;
    if (pulseError != UINT64_MAX)
      pulseError = 0;
  }
  if (!context || !context->execution || !valuePlane ||
      (!unknownPlane && !context->twoState()) || bitWidth == 0 ||
      codeUnit == UINT64_MAX || groupCount == 0 || group >= groupCount ||
      !lowValue || !lowUnknown || !highValue || !highUnknown ||
      !transitionValue || !transitionUnknown || !activeMask || !riseMask ||
      !fallMask || !turnoffMask)
    return TALOS_RT_INVALID_ARGUMENT;
  if constexpr (PulseControlled) {
    if ((pulseFlags & ~(TALOS_RT_INERTIAL_PATH_ON_DETECT |
                        TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED |
                        TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS)) != 0 ||
        (pulseFlags & TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS) == 0 ||
        !pulseTransitionMasks)
      return TALOS_RT_INVALID_ARGUMENT;
  }
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    ContextMutexLock lock(context);
    if (!validInertialStatePlanesUnlocked(context, valuePlane, unknownPlane,
                                          planeBitCount))
      return TALOS_RT_INVALID_HANDLE;

    struct Selection {
      uint32_t staticID = 0;
      int64_t offset = 0;
      uint64_t first = 0;
      uint64_t width = 0;
      uint64_t handle = UINT64_MAX;
      const NativeStaticState *state = nullptr;
    };
    auto select = [&](uint64_t handle) -> std::optional<Selection> {
      Selection selected;
      if (!decodeNativeStatic(handle, selected.staticID, selected.offset))
        return std::nullopt;
      selected.state = findNativeStaticState(context, selected.staticID);
      if (!selected.state)
        return std::nullopt;
      __int128 first =
          std::max<__int128>(0, -static_cast<__int128>(selected.offset));
      __int128 last = std::min<__int128>(
          bitWidth,
          static_cast<__int128>(selected.state->bitWidth) - selected.offset);
      if (first >= last) {
        selected.first = bitWidth;
        return selected;
      }
      selected.first = static_cast<uint64_t>(first);
      selected.width = static_cast<uint64_t>(last - first);
      __int128 offset = static_cast<__int128>(selected.offset) + first;
      if (offset < 0 || offset > INT64_MAX)
        return std::nullopt;
      selected.offset = static_cast<int64_t>(offset);
      selected.handle = talos::designbytecode::encodeStaticHandle(
          selected.staticID, selected.offset);
      if (selected.handle == UINT64_MAX)
        return std::nullopt;
      return selected;
    };
    std::optional<Selection> low = select(lowBitOffset);
    std::optional<Selection> high = select(highBitOffset);
    if (!low || !high || low->first != high->first ||
        low->width != high->width || low->width == 0 ||
        !validInertialStrengthPairUnlocked(context, *low->state, low->offset,
                                           *high->state, high->offset,
                                           low->width))
      return TALOS_RT_INVALID_HANDLE;
    if (static_cast<__int128>(low->offset) + low->width - 1 > INT64_MAX ||
        static_cast<__int128>(high->offset) + high->width - 1 > INT64_MAX)
      return TALOS_RT_INVALID_HANDLE;

    InertialDriverSite site{codeUnit, component};
    InertialStrengthPathPending &pending =
        context->inertialStrengthPathPending[site];
    constexpr bool pulseControlled = PulseControlled;
    auto cancelScheduled = [&](uint64_t bit, bool invalidateGeneration) {
      size_t index = static_cast<size_t>(bit);
      if (index >= pending.highSequence.size() ||
          pending.highSequence[index] == 0)
        return;
      if (context->saif && !context->saifReferenceModel) {
        auto lo = context->scheduledInertialPathNBAs.find(
            {pending.scheduledDueTime[index], pending.lowSequence[index]});
        auto hi = context->scheduledInertialPathNBAs.find(
            {pending.scheduledDueTime[index], pending.highSequence[index]});
        if (lo != context->scheduledInertialPathNBAs.end() &&
            hi != context->scheduledInertialPathNBAs.end())
          talos_rt_saif_reject_pair_unlocked(
              context, lo->second, hi->second, lowBitOffset, highBitOffset,
              bitWidth, lowValue, lowUnknown, highValue, highUnknown);
      }
      context->scheduledInertialPathNBAs.erase(
          {pending.scheduledDueTime[index], pending.lowSequence[index]});
      context->scheduledInertialPathNBAs.erase(
          {pending.scheduledDueTime[index], pending.highSequence[index]});
      if constexpr (PulseControlled) {
        auto &live = pending.liveSequences[index];
        live.erase(
            std::remove(live.begin(), live.end(), pending.lowSequence[index]),
            live.end());
        live.erase(
            std::remove(live.begin(), live.end(), pending.highSequence[index]),
            live.end());
      }
      pending.scheduledDueTime[index] = 0;
      pending.lowSequence[index] = 0;
      pending.highSequence[index] = 0;
      // Pulse mode can retain older passed pairs in the keyed calendar. IEEE
      // 1800-2017 30.7 cancellation removes only the current leading pair;
      // generation invalidation is reserved for a nonpulse replacement or a
      // complete site reset so those earlier live pairs remain observable.
      if (invalidateGeneration && ++pending.generation[index] == 0)
        pending.generation[index] = 1;
    };
    size_t bytes = static_cast<size_t>((low->width - 1) / 8 + 1);
    auto resetState = [&] {
      // A site reset can cross the compact/pulse ABI boundary. Purge every
      // old strength-pair event by site before resetting generations: using
      // the new mode's latest-event cancellation would either index absent
      // pulse state or leave older Clause 30.7 passed pairs able to alias the
      // new generation. This scan is confined to rare identity/mode resets.
      if (pending.width != 0) {
        for (auto iterator = context->scheduledInertialPathNBAs.begin();
             iterator != context->scheduledInertialPathNBAs.end();) {
          const ScheduledNBA &update = iterator->second;
          if (update.inertialPathStrengthPair && update.inertialSite == site)
            iterator = context->scheduledInertialPathNBAs.erase(iterator);
          else
            ++iterator;
        }
      }
      pending = InertialStrengthPathPending{};
      pending.lowDestination = low->handle;
      pending.highDestination = high->handle;
      pending.width = low->width;
      pending.pulseControlled = pulseControlled;
      pending.lowValue.assign(bytes, 0);
      pending.lowUnknown.assign(bytes, 0);
      pending.highValue.assign(bytes, 0);
      pending.highUnknown.assign(bytes, 0);
      if constexpr (PulseControlled) {
        pending.transitionValue.assign(bytes, 0);
        pending.transitionUnknown.assign(bytes, 0);
      }
      pending.valid.assign(static_cast<size_t>(low->width), 0);
      pending.needsSchedule.assign(static_cast<size_t>(low->width), 0);
      pending.candidateDelay.assign(static_cast<size_t>(low->width),
                                    UINT64_MAX);
      if constexpr (PulseControlled) {
        pending.candidatePulseReject.assign(static_cast<size_t>(low->width),
                                            UINT64_MAX);
        pending.candidatePulseError.assign(static_cast<size_t>(low->width),
                                           UINT64_MAX);
        pending.candidatePulseFlags.assign(static_cast<size_t>(low->width), 0);
        pending.candidateFromSymbol.assign(static_cast<size_t>(low->width), 0);
      }
      pending.generation.assign(static_cast<size_t>(low->width), 1);
      pending.scheduledDueTime.assign(static_cast<size_t>(low->width), 0);
      pending.lowSequence.assign(static_cast<size_t>(low->width), 0);
      pending.highSequence.assign(static_cast<size_t>(low->width), 0);
      if constexpr (PulseControlled)
        pending.liveSequences.resize(static_cast<size_t>(low->width));
    };
    if (group == 0) {
      if (pending.lowDestination != low->handle ||
          pending.highDestination != high->handle ||
          pending.width != low->width ||
          pending.pulseControlled != pulseControlled)
        resetState();
      pending.nextGroup = 0;
      pending.groupCount = groupCount;
    } else if (pending.lowDestination != low->handle ||
               pending.highDestination != high->handle ||
               pending.width != low->width ||
               pending.groupCount != groupCount || pending.nextGroup != group ||
               pending.pulseControlled != pulseControlled)
      return TALOS_RT_INVALID_ARGUMENT;

    auto sourceBit = [&](const uint8_t *plane, uint64_t bit) {
      return byteBit(plane, low->first + bit);
    };
    auto currentBit = [&](const Selection &selection, bool unknown,
                          uint64_t bit) {
      uint64_t absolute = selection.state->bitOffset +
                          static_cast<uint64_t>(selection.offset) + bit;
      const auto &plane = unknown ? context->stateUnknown : context->stateValue;
      return absolute / 64 < plane.size() &&
             ((plane[absolute / 64] >> (absolute % 64)) & 1) != 0;
    };
    auto currentSymbol = [&](uint64_t bit) -> uint8_t {
      auto symbol = talos::runtime::strengthPairValue(
          {currentBit(*low, false, bit), currentBit(*low, true, bit)},
          {currentBit(*high, false, bit), currentBit(*high, true, bit)});
      return (symbol.unknown << 1) | symbol.value;
    };
    auto enqueuePairAt = [&](uint64_t bit, uint64_t due, bool lowValueBit,
                             bool lowUnknownBit, bool highValueBit,
                             bool highUnknownBit) {
      if (context->nextSchedulerSequence == 0 ||
          context->nextSchedulerSequence > UINT64_MAX - 2)
        return false;
      size_t index = static_cast<size_t>(bit);
      auto enqueue = [&](const Selection &selection, bool value, bool unknown,
                         bool final) -> std::optional<uint64_t> {
        ScheduledNBA update;
        if (context->saif) {
          update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
          update.saifInputTime = context->schedulerTime;
        }
        update.valuePlane = valuePlane;
        update.unknownPlane = unknownPlane;
        update.planeBitCount = planeBitCount;
        update.bitOffset = talos::designbytecode::encodeStaticHandle(
            selection.staticID, selection.offset + static_cast<int64_t>(bit));
        if (update.bitOffset == UINT64_MAX)
          return std::nullopt;
        update.bitWidth = 1;
        update.driver = true;
        update.deferDriverResolution = !final;
        update.forceDriverResolution = final;
        update.execRegion = TALOS_RT_REGION_ACTIVE;
        update.sequence = UpdateOrder::withoutCaptures(context);
        update.dueTime = due;
        update.inertialSite = site;
        update.commitGuard = NBACommitGuard::InertialPath;
        update.inertialPathStrengthPair = true;
        update.inertialPathStrengthFinal = final;
        update.inertialPathBit = bit;
        update.inertialPathGeneration = pending.generation[index];
        update.inlinePacked = true;
        update.inlineValue = value ? 1 : 0;
        update.inlineUnknown = unknown ? 1 : 0;
        if (context->saif)
          talos_rt_saif_event_issued_unlocked(context, update);
        uint64_t sequence = update.sequence;
        if (!context->scheduledInertialPathNBAs
                 .emplace(InertialKey{due, sequence}, std::move(update))
                 .second)
          return std::nullopt;
        return sequence;
      };
      std::optional<uint64_t> lowSequence =
          enqueue(*low, lowValueBit, lowUnknownBit, false);
      if (!lowSequence)
        return false;
      std::optional<uint64_t> highSequence =
          enqueue(*high, highValueBit, highUnknownBit, true);
      if (!highSequence) {
        context->scheduledInertialPathNBAs.erase({due, *lowSequence});
        return false;
      }
      pending.scheduledDueTime[index] = due;
      pending.lowSequence[index] = *lowSequence;
      pending.highSequence[index] = *highSequence;
      if constexpr (PulseControlled) {
        pending.liveSequences[index].push_back(*lowSequence);
        pending.liveSequences[index].push_back(*highSequence);
      }
      return true;
    };
    auto enqueuePair = [&](uint64_t bit, uint64_t delay) {
      uint64_t due = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
      return enqueuePairAt(bit, due, byteBit(pending.lowValue.data(), bit),
                           byteBit(pending.lowUnknown.data(), bit),
                           byteBit(pending.highValue.data(), bit),
                           byteBit(pending.highUnknown.data(), bit));
    };

    if (group == 0) {
      for (uint64_t bit = 0; bit != low->width; ++bit) {
        size_t index = static_cast<size_t>(bit);
        bool nextLowValue = sourceBit(lowValue, bit);
        bool nextLowUnknown = sourceBit(lowUnknown, bit);
        bool nextHighValue = sourceBit(highValue, bit);
        bool nextHighUnknown = sourceBit(highUnknown, bit);
        bool sameTarget =
            pending.valid[index] &&
            byteBit(pending.lowValue.data(), bit) == nextLowValue &&
            byteBit(pending.lowUnknown.data(), bit) == nextLowUnknown &&
            byteBit(pending.highValue.data(), bit) == nextHighValue &&
            byteBit(pending.highUnknown.data(), bit) == nextHighUnknown;
        bool active = sourceBit(activeMask, bit);
        pending.needsSchedule[index] = 0;
        pending.candidateDelay[index] = UINT64_MAX;
        if constexpr (PulseControlled) {
          pending.candidatePulseReject[index] = UINT64_MAX;
          pending.candidatePulseError[index] = UINT64_MAX;
          pending.candidatePulseFlags[index] = 0;
        }
        if (sameTarget)
          continue;
        if constexpr (PulseControlled)
          pending.candidateFromSymbol[index] =
              pending.highSequence[index] != 0
                  ? (byteBit(pending.transitionUnknown.data(), bit)
                         ? (byteBit(pending.transitionValue.data(), bit) ? 3
                                                                         : 2)
                         : (byteBit(pending.transitionValue.data(), bit) ? 1
                                                                         : 0))
                  : currentSymbol(bit);
        bool changed = currentBit(*low, false, bit) != nextLowValue ||
                       currentBit(*low, true, bit) != nextLowUnknown ||
                       currentBit(*high, false, bit) != nextHighValue ||
                       currentBit(*high, true, bit) != nextHighUnknown;
        bool pulseEdge = PulseControlled && pending.highSequence[index] != 0;
        if constexpr (!PulseControlled)
          cancelScheduled(bit, true);
        setByteBit(pending.lowValue.data(), bit, nextLowValue);
        setByteBit(pending.lowUnknown.data(), bit, nextLowUnknown);
        setByteBit(pending.highValue.data(), bit, nextHighValue);
        setByteBit(pending.highUnknown.data(), bit, nextHighUnknown);
        if constexpr (PulseControlled) {
          setByteBit(pending.transitionValue.data(), bit,
                     sourceBit(transitionValue, bit));
          setByteBit(pending.transitionUnknown.data(), bit,
                     sourceBit(transitionUnknown, bit));
        }
        pending.valid[index] = changed || pulseEdge ? 1 : 0;
        if (!changed && !pulseEdge)
          continue;
        if (active)
          pending.needsSchedule[index] = 1;
        else {
          cancelScheduled(bit, !PulseControlled);
          if (changed && !enqueuePair(bit, 0))
            return TALOS_RT_OUT_OF_RESOURCES;
        }
      }
    }

    for (uint64_t bit = 0; bit != low->width; ++bit) {
      size_t index = static_cast<size_t>(bit);
      if (!pending.needsSchedule[index])
        continue;
      bool targetValue = sourceBit(transitionValue, bit);
      bool targetUnknown = sourceBit(transitionUnknown, bit);
      uint64_t candidate = UINT64_MAX;
      if constexpr (PulseControlled) {
        uint8_t from = pending.candidateFromSymbol[index];
        uint8_t to =
            targetUnknown ? (targetValue ? 3 : 2) : (targetValue ? 1 : 0);
        constexpr uint8_t noTransition = UINT8_MAX;
        constexpr uint8_t transition[4][4] = {{noTransition, 0, 6, 2},
                                              {1, noTransition, 8, 4},
                                              {9, 7, noTransition, 10},
                                              {5, 3, 11, noTransition}};
        uint8_t transitionIndex = transition[from][to];
        // IEEE 1800-2017 30.5.1 keeps twelve independent transition-class
        // masks. A clipped native view therefore preserves the original
        // bitWidth class stride and applies its selected low->first offset.
        if (transitionIndex != noTransition &&
            byteBit(pulseTransitionMasks,
                    static_cast<uint64_t>(transitionIndex) * bitWidth +
                        low->first + bit))
          candidate = riseDelay;
      } else if (!targetUnknown && targetValue && sourceBit(riseMask, bit))
        candidate = riseDelay;
      else if (!targetUnknown && !targetValue && sourceBit(fallMask, bit))
        candidate = fallDelay;
      else if (targetUnknown && targetValue && sourceBit(turnoffMask, bit))
        candidate = turnoffDelay;
      else if (targetUnknown) {
        if (sourceBit(riseMask, bit))
          candidate = std::min(candidate, riseDelay);
        if (sourceBit(fallMask, bit))
          candidate = std::min(candidate, fallDelay);
        if (sourceBit(turnoffMask, bit))
          candidate = std::min(candidate, turnoffDelay);
      }
      if (candidate < pending.candidateDelay[index]) {
        pending.candidateDelay[index] = candidate;
        if constexpr (PulseControlled) {
          pending.candidatePulseReject[index] =
              pulseReject == UINT64_MAX ? candidate : pulseReject;
          pending.candidatePulseError[index] =
              pulseError == UINT64_MAX ? candidate : pulseError;
          pending.candidatePulseFlags[index] = static_cast<uint8_t>(
              pulseFlags & (TALOS_RT_INERTIAL_PATH_ON_DETECT |
                            TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED));
        }
      }
    }
    pending.nextGroup = group + 1;
    if (group + 1 == groupCount) {
      __uint128_t updateCount = 0;
      for (uint8_t needed : pending.needsSchedule)
        updateCount += needed ? (PulseControlled ? 4 : 2) : 0;
      if (context->nextSchedulerSequence == 0 ||
          updateCount > static_cast<__uint128_t>(UINT64_MAX) -
                            context->nextSchedulerSequence)
        return TALOS_RT_OUT_OF_RESOURCES;
      for (uint64_t bit = 0; bit != low->width; ++bit) {
        size_t index = static_cast<size_t>(bit);
        if (!pending.needsSchedule[index])
          continue;
        uint64_t delay = pending.candidateDelay[index];
        // IEEE 1800-2017 28.12.2 and 30.5.1 permit an L/H strength-range
        // change without a new 0/1/X/Z transition. Under 30.7 it is not a new
        // pulse edge: replace an already pending pair at its original due time
        // or publish the strength-only change immediately when none is pending.
        if (delay == UINT64_MAX && PulseControlled) {
          bool differs = currentBit(*low, false, bit) !=
                             byteBit(pending.lowValue.data(), bit) ||
                         currentBit(*low, true, bit) !=
                             byteBit(pending.lowUnknown.data(), bit) ||
                         currentBit(*high, false, bit) !=
                             byteBit(pending.highValue.data(), bit) ||
                         currentBit(*high, true, bit) !=
                             byteBit(pending.highUnknown.data(), bit);
          bool hadPending = pending.highSequence[index] != 0;
          uint64_t replacementDue = hadPending ? pending.scheduledDueTime[index]
                                               : context->schedulerTime;
          cancelScheduled(bit, false);
          if (differs &&
              !enqueuePairAt(bit, replacementDue,
                             byteBit(pending.lowValue.data(), bit),
                             byteBit(pending.lowUnknown.data(), bit),
                             byteBit(pending.highValue.data(), bit),
                             byteBit(pending.highUnknown.data(), bit)))
            return TALOS_RT_OUT_OF_RESOURCES;
          pending.needsSchedule[index] = 0;
          continue;
        }
        if (delay == UINT64_MAX)
          delay = 0;
        if constexpr (PulseControlled) {
          uint64_t reject = pending.candidatePulseReject[index];
          uint64_t error = pending.candidatePulseError[index];
          uint8_t flags = pending.candidatePulseFlags[index];
          if (reject == UINT64_MAX || error == UINT64_MAX || error < reject)
            return TALOS_RT_INVALID_ARGUMENT;
          uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                                 ? UINT64_MAX
                                 : context->schedulerTime + delay;
          uint64_t leadingSequence = pending.highSequence[index];
          uint64_t leadingDue = pending.scheduledDueTime[index];
          auto enqueueTargetAt = [&](uint64_t due) {
            return enqueuePairAt(bit, due,
                                 byteBit(pending.lowValue.data(), bit),
                                 byteBit(pending.lowUnknown.data(), bit),
                                 byteBit(pending.highValue.data(), bit),
                                 byteBit(pending.highUnknown.data(), bit));
          };
          auto scheduleFinalIfNeeded = [&](uint64_t due) {
            bool differs = currentBit(*low, false, bit) !=
                               byteBit(pending.lowValue.data(), bit) ||
                           currentBit(*low, true, bit) !=
                               byteBit(pending.lowUnknown.data(), bit) ||
                           currentBit(*high, false, bit) !=
                               byteBit(pending.highValue.data(), bit) ||
                           currentBit(*high, true, bit) !=
                               byteBit(pending.highUnknown.data(), bit);
            return !differs || enqueueTargetAt(due);
          };
          if (leadingSequence == 0) {
            if (!enqueueTargetAt(dueTime))
              return TALOS_RT_OUT_OF_RESOURCES;
          } else {
            bool negative = dueTime < leadingDue;
            uint64_t pulseWidth =
                negative ? leadingDue - dueTime : dueTime - leadingDue;
            bool showCancelled =
                (flags & TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED) != 0;
            bool onDetect = (flags & TALOS_RT_INERTIAL_PATH_ON_DETECT) != 0;
            // IEEE 1800-2017 30.7 applies the trailing transition's pulse
            // limits to the one logical strength-pair destination. Clauses
            // 30.7.4.1 and 30.7.4.2 place an inserted X at detection/event
            // time and define negative-pulse display; the X is an atomic L/H
            // pair so resolution never observes a half-strength contribution.
            bool passPulse = !negative && pulseWidth >= error;
            bool xPulse =
                (!negative && pulseWidth >= reject && pulseWidth < error) ||
                (negative && showCancelled);
            if (passPulse) {
              if (!enqueueTargetAt(dueTime))
                return TALOS_RT_OUT_OF_RESOURCES;
            } else if (xPulse) {
              cancelScheduled(bit, false);
              uint64_t xDue = onDetect ? context->schedulerTime
                                       : std::min(leadingDue, dueTime);
              uint64_t finalDue =
                  negative ? std::max(leadingDue, dueTime) : dueTime;
              if (!enqueuePairAt(bit, xDue, false, true, false, true) ||
                  !enqueueTargetAt(finalDue))
                return TALOS_RT_OUT_OF_RESOURCES;
            } else {
              cancelScheduled(bit, false);
              if (!scheduleFinalIfNeeded(dueTime))
                return TALOS_RT_OUT_OF_RESOURCES;
            }
          }
          pending.needsSchedule[index] = 0;
          continue;
        }
        // IEEE 1800-2017 28.12.2 strength ranges are one logical primitive
        // output, while 30.5.1 delays its destination transition. Queue the low
        // bank first with deferred resolution and force resolution only after
        // the matching high-bank event matures at the same time.
        if (!enqueuePair(bit, delay))
          return TALOS_RT_OUT_OF_RESOURCES;
        pending.needsSchedule[index] = 0;
      }
      pending.nextGroup = 0;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_inertial_path_strength_pair_pulse(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t lowBitOffset, uint64_t highBitOffset,
    uint64_t bitWidth, uint64_t codeUnit, uint32_t component, uint32_t group,
    uint32_t groupCount, uint32_t pulseFlags, uint64_t riseDelay,
    uint64_t fallDelay, uint64_t turnoffDelay, uint64_t pulseReject,
    uint64_t pulseError, const uint8_t *lowValue, const uint8_t *lowUnknown,
    const uint8_t *highValue, const uint8_t *highUnknown,
    const uint8_t *transitionValue, const uint8_t *transitionUnknown,
    const uint8_t *activeMask, const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask, const uint8_t *pulseTransitionMasks) {
  return schedulerInertialPathStrengthPair<true>(
      context, valuePlane, unknownPlane, planeBitCount, lowBitOffset,
      highBitOffset, bitWidth, codeUnit, component, group, groupCount,
      pulseFlags, riseDelay, fallDelay, turnoffDelay, pulseReject, pulseError,
      lowValue, lowUnknown, highValue, highUnknown, transitionValue,
      transitionUnknown, activeMask, riseMask, fallMask, turnoffMask,
      pulseTransitionMasks);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_inertial_path_strength_pair(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t lowBitOffset, uint64_t highBitOffset,
    uint64_t bitWidth, uint64_t codeUnit, uint32_t component, uint32_t group,
    uint32_t groupCount, uint64_t riseDelay, uint64_t fallDelay,
    uint64_t turnoffDelay, const uint8_t *lowValue, const uint8_t *lowUnknown,
    const uint8_t *highValue, const uint8_t *highUnknown,
    const uint8_t *transitionValue, const uint8_t *transitionUnknown,
    const uint8_t *activeMask, const uint8_t *riseMask, const uint8_t *fallMask,
    const uint8_t *turnoffMask) {
  return schedulerInertialPathStrengthPair<false>(
      context, valuePlane, unknownPlane, planeBitCount, lowBitOffset,
      highBitOffset, bitWidth, codeUnit, component, group, groupCount, 0,
      riseDelay, fallDelay, turnoffDelay, UINT64_MAX, UINT64_MAX, lowValue,
      lowUnknown, highValue, highUnknown, transitionValue, transitionUnknown,
      activeMask, riseMask, fallMask, turnoffMask, nullptr);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_clocking_nba(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown,
    uint64_t clockingOutput) {
  if (clockingOutput == UINT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      bitOffset, bitWidth, delay, value, unknown,
                      NBAPayload::Packed, UINT64_MAX, false, clockingOutput);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_clocking_driver_nba(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t planeBitCount, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t delay, const uint8_t *value, const uint8_t *unknown,
    uint64_t clockingOutput) {
  if (clockingOutput == UINT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      bitOffset, bitWidth, delay, value, unknown,
                      NBAPayload::Packed, UINT64_MAX, true, clockingOutput);
}

extern "C" talos_rt_status
talos_rt_v1_eval_nba_reserve(talos_rt_context *context,
                             talos::runtime::EvalNBAQueue *queue) {
  return talos_rt_v1_eval_nba_reserve_records(context, queue, 1);
}

extern "C" talos_rt_status
talos_rt_v1_eval_nba_reserve_records(talos_rt_context *context,
                                     talos::runtime::EvalNBAQueue *queue,
                                     uint32_t records) {
  using talos::runtime::EvalNBARecord;
  if (!context || !queue || queue->size > queue->capacity ||
      (queue->data == nullptr) != (queue->capacity == 0))
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t needed = uint64_t{queue->size} + records;
  if (needed <= queue->capacity)
    return TALOS_RT_OK;
  uint64_t limit =
      std::min<uint64_t>(UINT32_MAX, SIZE_MAX / sizeof(EvalNBARecord));
  if (needed > limit)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    // Register before allocation so every successful allocation has a cleanup
    // owner, including when a later grow fails. The descriptor is compiler-
    // owned and remains alive until its native plan is released.
    if (std::find(context->nativeEvalNBAQueues.begin(),
                  context->nativeEvalNBAQueues.end(),
                  queue) == context->nativeEvalNBAQueues.end())
      context->nativeEvalNBAQueues.push_back(queue);
    uint32_t capacity = static_cast<uint32_t>(std::min(
        limit,
        std::max({uint64_t{32}, uint64_t{queue->capacity} * 2, needed})));
    void *grown =
        std::realloc(queue->data, size_t{capacity} * sizeof(EvalNBARecord));
    if (!grown)
      return TALOS_RT_OUT_OF_MEMORY;
    queue->data = static_cast<EvalNBARecord *>(grown);
    queue->capacity = capacity;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_eval_nba_capture_word(
    talos_rt_context *context, EvalNBAQueue *queue, uint64_t site,
    uint64_t offset, uint64_t value, uint64_t unknown) {
  if (queue->size >= queue->capacity) {
    auto status = talos_rt_v1_eval_nba_reserve(context, queue);
    if (status != TALOS_RT_OK) {
      queue->error = status;
      return status;
    }
  }
  queue->data[queue->size++] = {site, offset, value, unknown};
  return TALOS_RT_OK;
}

// Reads the 64 bits at `offset` of an NBA root. Bits outside of it are zero.
static void loadNBARootWord(const talos_rt_context *context,
                            const talos_rt_static_nba_root &root,
                            int64_t offset, uint64_t &value,
                            uint64_t &unknown) {
  const auto *plan = context->nativeSchedulePlan;
  const auto *state = findNativeStaticState(context, root.static_state);
  const uint64_t low = offset < 0 ? 0 : uint64_t(offset);
  const uint64_t skipped = low - uint64_t(offset);
  if (!state || skipped >= 64 || low >= root.bit_width)
    return;
  const uint64_t width = std::min(64 - skipped, root.bit_width - low);
  value = loadPackedBytes(plan->state_value, state->bitOffset + low, width)
          << skipped;
  if (plan->state_unknown)
    unknown =
        loadPackedBytes(plan->state_unknown, state->bitOffset + low, width)
        << skipped;
}

// Queues one assignment that generated code captured, `width` bits at `offset`
// of an NBA root, as if the runtime executed it now.
static talos_rt_status queueCapturedNBA(talos_rt_context *context,
                                        const talos_rt_static_nba_root &root,
                                        int64_t offset, uint64_t width,
                                        const uint64_t *value,
                                        const uint64_t *unknown) {
  // Bits outside of the variable take no value (IEEE 1800-2023 11.5.1).
  const uint64_t skipped =
      offset < 0 ? std::min(width, uint64_t{0} - uint64_t(offset)) : 0;
  const uint64_t low = offset < 0 ? 0 : uint64_t(offset);
  if (skipped == width || low >= root.bit_width)
    return TALOS_RT_OK;
  const auto *plan = context->nativeSchedulePlan;
  const uint64_t handle = talos_rt_stable_handle_encode(
      TALOS_RT_STABLE_HANDLE_STATIC, root.static_state, low);
  return schedulerNBA(
      context, plan->state_value, plan->state_unknown, plan->state_bit_count,
      handle, std::min(width - skipped, root.bit_width - low), 0,
      reinterpret_cast<const uint8_t *>(value),
      plan->state_unknown ? reinterpret_cast<const uint8_t *>(unknown)
                          : nullptr,
      NBAPayload::Packed, UINT64_MAX, false, UINT64_MAX, skipped);
}

extern "C" talos_rt_status
talos_rt_v1_eval_nba_hand_over(talos_rt_context *context, EvalNBAQueue *queue,
                               const talos::runtime::EvalNBASite *sites,
                               uint64_t count) {
  using namespace talos::runtime;
  if (!context || !context->nativeSchedulePlan || !queue || (count && !sites))
    return TALOS_RT_INVALID_ARGUMENT;
  // A failed reserve dropped an assignment.
  if (queue->error != TALOS_RT_OK)
    return static_cast<talos_rt_status>(queue->error);
  auto find = [&](uint64_t id) -> const EvalNBASite * {
    const auto *site = std::lower_bound(
        sites, sites + count, id,
        [](const auto &entry, uint64_t id) { return entry.site < id; });
    return site != sites + count && site->site == id &&
                   site->root < context->nativeScheduleNBARootCount
               ? site
               : nullptr;
  };
  TALOS_RT_TRY {
    std::vector<uint64_t> value, unknown;
    for (uint32_t first = 0, next; first != queue->size; first = next) {
      const EvalNBARecord head = queue->data[first];
      const auto *site = find(head.site);
      if (!site)
        return TALOS_RT_INVALID_ARGUMENT;
      const auto &root = context->nativeScheduleNBARoots[site->root];
      if (isPackedWideNBASite(head.site)) {
        const uint64_t words = (site->width + 63) / 64;
        next = first + packedWideNBARecords(words);
        if (next > queue->size)
          return TALOS_RT_INVALID_ARGUMENT;
        const uint64_t *planes = &queue->data[first].value;
        if (auto status = queueCapturedNBA(context, root,
                                           static_cast<int64_t>(head.offset),
                                           site->width, planes, planes + words);
            status != TALOS_RT_OK)
          return status;
        continue;
      }
      const uint64_t base = evalNBAChunkIndex(head.site);
      uint64_t last = base, width = site->width;
      value.assign(1, head.value);
      unknown.assign(1, head.unknown);
      // An observer sees the chunks of one assignment as one change (4.6(b),
      // 9.4.2).
      for (next = first + 1; next != queue->size; ++next) {
        const EvalNBARecord &record = queue->data[next];
        const uint64_t index = evalNBAChunkIndex(record.site);
        if (!(head.site & evalNBAChunkTag) ||
            ((record.site ^ head.site) & ~evalNBAChunkMask) || index <= last ||
            record.offset != head.offset + (index - base) * 64)
          break;
        const auto *chunk = find(record.site);
        if (!chunk || chunk->root != site->root)
          return TALOS_RT_INVALID_ARGUMENT;
        // A chunk that was left out assigns what the variable holds.
        for (++last; last != index; ++last) {
          value.push_back(0);
          unknown.push_back(0);
          loadNBARootWord(
              context, root,
              static_cast<int64_t>(head.offset + (last - base) * 64),
              value.back(), unknown.back());
        }
        value.push_back(record.value);
        unknown.push_back(record.unknown);
        width = (index - base) * 64 + chunk->width;
      }
      if (auto status =
              queueCapturedNBA(context, root, static_cast<int64_t>(head.offset),
                               width, value.data(), unknown.data());
          status != TALOS_RT_OK)
        return status;
    }
    queue->size = 0;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
}

/// Assignments of one variable that were merged: the bits of `written`, and
/// before that those of `transient` with the opposite value, which a later
/// assignment changed back (IEEE 1800-2023 9.4.2).
struct MergedNBA {
  explicit MergedNBA(size_t words)
      : value(words), unknown(words), written(words), transient(words) {}
  std::vector<uint64_t> value, unknown, written, transient;
};

static talos_rt_status queueMergedNBA(talos_rt_context *context,
                                      const talos_rt_static_nba_root &root,
                                      const MergedNBA &merged) {
  // Each run of `mask`, with the bits of `flipped` inverted.
  auto queue = [&](const std::vector<uint64_t> &mask,
                   const uint64_t *flipped) -> talos_rt_status {
    auto isSet = [&](uint64_t bit) { return mask[bit / 64] >> (bit % 64) & 1; };
    std::vector<uint64_t> runValue, runUnknown;
    for (uint64_t bit = 0; bit != root.bit_width;) {
      if (!isSet(bit)) {
        bit = mask[bit / 64] >> (bit % 64)
                  ? bit + 1
                  : std::min((bit / 64 + 1) * 64, root.bit_width);
        continue;
      }
      const uint64_t first = bit;
      runValue.clear();
      runUnknown.clear();
      for (; bit != root.bit_width && isSet(bit); ++bit) {
        const uint64_t index = bit - first;
        if (index % 64 == 0) {
          runValue.push_back(0);
          runUnknown.push_back(0);
        }
        uint64_t word =
            merged.value[bit / 64] ^ (flipped ? flipped[bit / 64] : 0);
        runValue.back() |= (word >> (bit % 64) & 1) << (index % 64);
        runUnknown.back() |= (merged.unknown[bit / 64] >> (bit % 64) & 1)
                             << (index % 64);
      }
      if (auto status =
              queueCapturedNBA(context, root, static_cast<int64_t>(first),
                               bit - first, runValue.data(), runUnknown.data());
          status != TALOS_RT_OK)
        return status;
    }
    return TALOS_RT_OK;
  };
  if (auto status = queue(merged.transient, merged.transient.data());
      status != TALOS_RT_OK)
    return status;
  // The common whole-variable update is already one packed run. Queue
  // the two planes directly after any transient, in the same order (4.6).
  uint64_t left = root.bit_width;
  for (uint64_t word : merged.written) {
    uint64_t width = std::min<uint64_t>(64, left);
    if (word != packedWidthMask(width))
      return queue(merged.written, nullptr);
    left -= width;
  }
  return queueCapturedNBA(context, root, 0, root.bit_width, merged.value.data(),
                          merged.unknown.data());
}

/// Empties the runtime's own accumulator of a variable for the NBA region.
static std::optional<MergedNBA>
takeStaticNBAAccumulator(talos_rt_context *context, uint32_t rootIndex) {
  if (rootIndex >= context->staticNBAAccumulators.size())
    return std::nullopt;
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  if (!accumulator.valid || accumulator.execRegion != TALOS_RT_REGION_NBA)
    return std::nullopt;
  const size_t words =
      (context->nativeScheduleNBARoots[rootIndex].bit_width + 63) / 64;
  MergedNBA merged(words);
  for (size_t word = 0; word != words; ++word) {
    merged.value[word] = accumulator.value[word];
    merged.unknown[word] = accumulator.unknown[word];
    merged.written[word] = accumulator.writeMask[word];
    merged.transient[word] =
        accumulator.transient[word] & accumulator.writeMask[word];
  }
  releaseStaticNBAAccumulator(context, accumulator);
  refreshStaticNBAAccumulatorsPending(context);
  return merged;
}

/// Empties the storage in which generated code has staged updates of a
/// variable. Several assignments may have become one there.
static std::optional<MergedNBA>
takeGeneratedStorage(talos_rt_context *context,
                     const talos_rt_static_nba_root &root) {
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  const bool accumulated = generated && hasGeneratedNBAStages(*generated) &&
                           generated->exec_region == TALOS_RT_REGION_NBA;
  if (!accumulated && !hasGeneratedNBASlots(root))
    return std::nullopt;
  const size_t words = (root.bit_width + 63) / 64;
  MergedNBA merged(words);
  auto &value = merged.value, &unknown = merged.unknown,
       &written = merged.written, &transient = merged.transient;
  auto merge = [&](size_t word, uint64_t mask, uint64_t next,
                   uint64_t nextUnknown) {
    transient[word] |= written[word] & mask &
                       ((value[word] ^ next) | (unknown[word] ^ nextUnknown));
    value[word] = (value[word] & ~mask) | (next & mask);
    unknown[word] = (unknown[word] & ~mask) | (nextUnknown & mask);
    written[word] |= mask;
  };
  if (const auto *bank = wholeChangeBank(root)) {
    if (*bank->valid)
      for (size_t word = 0; word != words; ++word) {
        merge(
            word,
            packedWidthMask(std::min<uint64_t>(64, root.bit_width - word * 64)),
            bank->value[word], bank->unknown ? bank->unknown[word] : 0);
        if (*bank->valid == TALOS_RT_NBA_WHOLE_REWRITTEN)
          transient[word] |= bank->transition[word] & written[word];
      }
    *bank->valid = 0;
  } else {
    (void)consumeGeneratedNBASlots(
        root, [&](uint64_t offset, uint64_t width, uint64_t next,
                  uint64_t nextUnknown, const talos_rt_generated_nba_slot &) {
          const size_t word = offset / 64;
          const unsigned shift = offset % 64;
          const uint64_t mask = packedWidthMask(width);
          merge(word, mask << shift, next << shift, nextUnknown << shift);
          if (shift && width > 64 - shift)
            merge(word + 1, mask >> (64 - shift), next >> (64 - shift),
                  nextUnknown >> (64 - shift));
          return TALOS_RT_OK;
        });
  }
  if (accumulated) {
    for (size_t word = 0; word != words; ++word) {
      merge(word, generated->write_mask[word], generated->value[word],
            generated->unknown[word]);
      transient[word] |= generated->transient[word] & written[word];
      generated->transient[word] = generated->write_mask[word] = 0;
    }
    generated->valid = 0;
  }
  return merged;
}

/// Queues all staged updates of the NBA region: for each variable what the
/// runtime has in an accumulator of its own, and then what generated code has
/// staged, which is later (4.6(b)). The runtime's value is in the storage of
/// generated code as well (shareStageWithGeneratedCode), and the bit of the
/// variable says that this storage counts. So all three are cleared before the
/// first update is queued: that would move the storage into the accumulator
/// (materializeGeneratedNBAAccumulatorUnlocked), and a bit that stays would
/// hand the old value over again as a later assignment.
static talos_rt_status queueGeneratedStorages(talos_rt_context *context) {
  TALOS_RT_TRY {
    const auto *plan = context->nativeSchedulePlan;
    const uint64_t count = context->nativeScheduleNBARootCount;
    for (uint64_t root = 0; root != count; ++root) {
      const uint64_t word = root / 64;
      bool dirty = false;
      if (plan->nba_dirty_roots && word < plan->nba_dirty_word_count) {
        const uint64_t left = plan->nba_dirty_roots[word] >> (root % 64);
        if (!left) {
          root = std::min(word * 64 + 63, count - 1);
          continue;
        }
        if (!(left & 1))
          continue;
        dirty = true;
      }
      const auto index = static_cast<uint32_t>(root);
      const auto &variable = context->nativeScheduleNBARoots[root];
      const std::optional<MergedNBA> staged[] = {
          takeStaticNBAAccumulator(context, index),
          takeGeneratedStorage(context, variable)};
      // An accumulator of another region stays, with the bit for its barrier.
      if (dirty && !(root < context->staticNBAAccumulators.size() &&
                     context->staticNBAAccumulators[root].valid))
        plan->nba_dirty_roots[word] &= ~(uint64_t{1} << (root % 64));
      for (const auto &merged : staged)
        if (merged)
          if (auto status = queueMergedNBA(context, variable, *merged);
              status != TALOS_RT_OK)
            return status;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
}

talos_rt_status takeOverGeneratedNBAsUnlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  // The hand-over itself queues assignments.
  if (!plan || context->takingOverGeneratedNBAs)
    return TALOS_RT_OK;
  // The common barrier of a shared calendar commits the storage of the
  // variables, unless an update has to keep its place in the queue.
  const bool storages = context->generatedNBAsOrdered;
  if (!plan->nba_hand_over && !storages)
    return TALOS_RT_OK;
  // Generated code captures only what processes of the Active region assign.
  const uint32_t region = std::exchange(context->activeHomeRegion,
                                        uint32_t{TALOS_RT_REGION_ACTIVE});
  context->takingOverGeneratedNBAs = true;
  talos_rt_status status =
      plan->nba_hand_over ? plan->nba_hand_over(context) : TALOS_RT_OK;
  if (storages && plan->nba_complete_captures)
    plan->nba_complete_captures();
  if (status == TALOS_RT_OK && storages)
    status = queueGeneratedStorages(context);
  context->takingOverGeneratedNBAs = false;
  context->activeHomeRegion = region;
  return status;
}

talos_rt_status orderGeneratedNBAsUnlocked(talos_rt_context *context,
                                           bool watched) {
  const auto *plan = context->nativeSchedulePlan;
  dropPastNBAOrderUnlocked(context);
  if (plan && !context->generatedNBAsOrdered &&
      (hasSharedCalendar(plan) ||
       (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS))) {
    // The generated commit precedes the queue, and a client may ask later in
    // this time step which update came first. So no update is queued while an
    // older one of generated code is outside of the queue. Without the order,
    // every captured one is then younger than all in the queue. A coordinator
    // with a calendar of its own may pass its commit without asking, so a
    // condition needs the order from the first update on.
    watched |= !hasSharedCalendar(plan) &&
               (plan->flags & TALOS_RT_NATIVE_SCHEDULE_NBA_CONDITIONS);
    if (watched || hasOlderCaptures(context))
      beginOrderedNBAsUnlocked(context);
    else if (hasSharedCalendar(plan))
      return TALOS_RT_OK;
    // Where nobody can see the order of all updates, those of one variable
    // still have one: the last assignment that was executed wins (4.6(b),
    // 10.4.2). The barrier of a coordinator with a calendar of its own commits
    // its captures behind the queue, so older ones move there first.
  }
  return takeOverGeneratedNBAsUnlocked(context);
}

talos_rt_status UpdateOrder::ask(talos_rt_context *context, uint32_t region,
                                 uint64_t delay, Target target,
                                 UpdateOrder &order) {
  // An update with a delay takes place after those of this time step, and
  // before what generated code captures in its own (4.6(b)).
  order.immediate = region == TALOS_RT_REGION_NBA && delay == 0;
  const auto *plan = context->nativeSchedulePlan;
  if (!order.immediate || !plan)
    return TALOS_RT_OK;
  // Without a common calendar, and where nobody can see the order, only
  // assignments of one variable need this.
  if (!hasSharedCalendar(plan) && !context->generatedNBAsOrdered &&
      !mayNeedOrder(context) &&
      (target == Target::Other || !plan->nba_hand_over))
    return TALOS_RT_OK;
  order.asked = true;
  return orderGeneratedNBAsUnlocked(context, target == Target::Watched);
}

UpdateNumber UpdateOrder::next(talos_rt_context *context) const {
  if (context->wakeupCheck && immediate) [[unlikely]]
    checkUpdateOrderUnlocked(context);
  return UpdateNumber(context->nextSchedulerSequence++);
}

UpdateNumber UpdateOrder::withoutCaptures(talos_rt_context *context) {
  return UpdateNumber(context->nextSchedulerSequence++);
}

/// Whether an update of the NBA region of this time step waits in a queue.
static bool hasDueNBA(const talos_rt_context *context) {
  auto isDue = [&](const auto &update) {
    return update.dueTime <= context->schedulerTime &&
           update.execRegion == TALOS_RT_REGION_NBA && update.sequence;
  };
  auto anyDue = [&](const auto &queue) {
    return std::any_of(queue.begin(), queue.end(), isDue);
  };
  const ScheduledManagedNBA *managed =
      context->scheduledManagedNBAs.front(TALOS_RT_REGION_NBA);
  return anyDue(context->scheduledNBAs) || (managed && isDue(*managed)) ||
         anyDue(context->scheduledDesignNBAs) ||
         anyDue(context->scheduledDesignEvents) ||
         std::any_of(context->scheduledInertialPathNBAs.begin(),
                     context->scheduledInertialPathNBAs.end(),
                     [&](const auto &entry) { return isDue(entry.second); });
}

void orderWatchedCommitUnlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (context->generatedNBAsOrdered || !nbaOrderVisibleUnlocked(context) ||
      !plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS))
    return;
  if (hasDueNBA(context))
    beginOrderedNBAsUnlocked(context);
}

talos_rt_status commitGeneratedInOrderUnlocked(talos_rt_context *context) {
  if (context->nbaOrderUsed) [[unlikely]]
    orderWatchedCommitUnlocked(context);
  const talos_rt_status status = takeOverGeneratedNBAsUnlocked(context);
  endOrderedNBAsUnlocked(context);
  return status;
}

void talos_rt_release_eval_nba_queues(talos_rt_context *context) noexcept {
  for (auto *queue : context->nativeEvalNBAQueues) {
    std::free(queue->data);
    *queue = {};
  }
  context->nativeEvalNBAQueues.clear();
}

extern "C" talos_rt_status talos_rt_v1_scheduler_static_nba(
    talos_rt_context *context, uint64_t site, uint8_t *valuePlane,
    uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t bitOffset,
    uint64_t bitWidth, const uint8_t *value, const uint8_t *unknown) {
  if (site == UINT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  return schedulerNBA(context, valuePlane, unknownPlane, planeBitCount,
                      bitOffset, bitWidth, 0, value, unknown,
                      NBAPayload::Packed, site);
}

/// Before an assignment enters the accumulator of a variable: what a queue of
/// generated code holds was executed earlier, so it is committed earlier (IEEE
/// 1800-2023 4.6(b), 10.4.2). A variable can have both the queue and storage of
/// its own in generated code; the caller merges the latter.
static talos_rt_status orderBeforeStageUnlocked(talos_rt_context *context) {
  if (!context->generatedNBAsOrdered &&
      !context->nativeSchedulePlan->nba_hand_over)
    return TALOS_RT_OK;
  return orderGeneratedNBAsUnlocked(context);
}

static talos_rt_status stageStaticNBAPacked(
    talos_rt_context *context, uint32_t rootIndex, uint8_t *valuePlane,
    uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t rootOffset,
    uint64_t bitWidth, uint64_t value, uint64_t unknown, bool guardedClaim) {
  if (!context || activeNativeAOTContext != context || !valuePlane ||
      bitWidth == 0 || bitWidth > 64 ||
      rootIndex >= context->staticNBAAccumulators.size() ||
      rootIndex >= context->nativeScheduleNBARootCount)
    return TALOS_RT_INVALID_ARGUMENT;
  if (guardedClaim ? !context->nativeSchedulePlan ||
                         (context->nativeSchedulePlan->flags &
                          TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA) == 0 ||
                         context->nativeScheduleDeoptimized
                   : !isStaticControlAOT(context) ||
                         context->nativeScheduleDeoptimized ||
                         context->nativeScheduleExternalWritePending)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (context->schedulerStatus != TALOS_RT_OK)
    return context->schedulerStatus;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  const NativeStaticState *staticState =
      findNativeStaticState(context, root.static_state);
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!staticState || staticState->bitWidth != root.bit_width ||
      staticState->bitOffset > planeBitCount ||
      root.bit_width > planeBitCount - staticState->bitOffset || !plan ||
      valuePlane != plan->state_value ||
      (unknownPlane && unknownPlane != plan->state_unknown) ||
      planeBitCount != plan->state_bit_count || rootOffset > root.bit_width ||
      bitWidth > root.bit_width - rootOffset) {
    context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
    return context->schedulerStatus;
  }
  if (guardedClaim || context->generatedNBAsOrdered) {
    if (rootIndex >= context->staticNBASlowRoots.size()) {
      context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
      return context->schedulerStatus;
    }
    if (talos_rt_status status = orderBeforeStageUnlocked(context);
        status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return status;
    }
    if (nativeStaticRootDirty(context, root.static_state) ||
        (context->nativeScopedWrite && context->vpiObservationDemand)) {
      context->staticNBASlowRoots[rootIndex] = 1;
      context->staticNBASlowRootsPresent = true;
    }
    // The accumulators are committed before the queue.
    if (context->staticNBASlowRoots[rootIndex] != 0 ||
        context->generatedNBAsOrdered) {
      uint32_t execRegion = talos_rt_commit_region(
          context->activeHomeRegion == UINT32_MAX
              ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
              : context->activeHomeRegion);
      if (execRegion == UINT32_MAX) {
        context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
        return context->schedulerStatus;
      }
      if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
              context, rootIndex, execRegion);
          status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        return status;
      }
      invalidateNativeStaticSpecializationFastUnlocked(context);
      uint64_t rootHandle = talos_rt_stable_handle_encode(
          TALOS_RT_STABLE_HANDLE_STATIC, root.static_state, 0);
      uint64_t destination =
          nativeHandleOffset(rootHandle, static_cast<int64_t>(rootOffset));
      return schedulerNBA(
          context, valuePlane, unknownPlane, planeBitCount, destination,
          bitWidth, 0, reinterpret_cast<const uint8_t *>(&value),
          unknownPlane ? reinterpret_cast<const uint8_t *>(&unknown) : nullptr,
          NBAPayload::Packed);
    }
  }
  uint32_t execRegion =
      talos_rt_commit_region(context->activeHomeRegion == UINT32_MAX
                                 ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
                                 : context->activeHomeRegion);
  if (execRegion == UINT32_MAX || context->nextSchedulerSequence == 0) {
    context->schedulerStatus = execRegion == UINT32_MAX
                                   ? TALOS_RT_INVALID_LIFECYCLE
                                   : TALOS_RT_OUT_OF_RESOURCES;
    return context->schedulerStatus;
  }
  if (guardedClaim) {
    talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
        context, rootIndex, execRegion);
    if (status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return status;
    }
  }

  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  if (!bindStaticNBAPlanes(accumulator, valuePlane, unknownPlane, planeBitCount,
                           execRegion)) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return context->schedulerStatus;
  }
  markStaticNBAAccumulatorPending(context, rootIndex, accumulator);

  uint64_t sourceMask = packedWidthMask(bitWidth);
  value &= sourceMask;
  unknown = unknownPlane ? unknown & sourceMask : 0;
  size_t word = static_cast<size_t>(rootOffset / 64);
  unsigned shift = static_cast<unsigned>(rootOffset % 64);
  uint64_t lowMask = sourceMask << shift;
  recordStaticNBATransient(accumulator, word, lowMask, value << shift,
                           unknown << shift);
  accumulator.value[word] =
      (accumulator.value[word] & ~lowMask) | (value << shift);
  accumulator.unknown[word] =
      (accumulator.unknown[word] & ~lowMask) | (unknown << shift);
  accumulator.writeMask[word] |= lowMask;
  if (shift != 0 && bitWidth > 64 - shift) {
    uint64_t highMask = sourceMask >> (64 - shift);
    recordStaticNBATransient(accumulator, word + 1, highMask,
                             value >> (64 - shift), unknown >> (64 - shift));
    accumulator.value[word + 1] =
        (accumulator.value[word + 1] & ~highMask) | (value >> (64 - shift));
    accumulator.unknown[word + 1] =
        (accumulator.unknown[word + 1] & ~highMask) | (unknown >> (64 - shift));
    accumulator.writeMask[word + 1] |= highMask;
  }
  shareStageWithGeneratedCode(context, root, accumulator);
  accumulator.sequence = context->nextSchedulerSequence++;
  ++context->signalDiagnostics.aotNBAStages;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_static_nba_packed(
    talos_rt_context *context, uint32_t rootIndex, uint8_t *valuePlane,
    uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t rootOffset,
    uint64_t bitWidth, uint64_t value, uint64_t unknown) {
  return stageStaticNBAPacked(context, rootIndex, valuePlane, unknownPlane,
                              planeBitCount, rootOffset, bitWidth, value,
                              unknown, false);
}

talos_rt_status materializeGeneratedNBAAccumulatorUnlocked(
    talos_rt_context *context, uint32_t rootIndex, uint32_t execRegion) {
  if (rootIndex >= context->nativeScheduleNBARootCount ||
      rootIndex >= context->staticNBAAccumulators.size())
    return TALOS_RT_INVALID_DESIGN;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  if (hasGeneratedNBASlots(root)) {
    const auto *plan = context->nativeSchedulePlan;
    StaticNBAAccumulator &accumulator =
        context->staticNBAAccumulators[rootIndex];
    if (!plan || execRegion != TALOS_RT_REGION_NBA ||
        (accumulator.valid && accumulator.execRegion != execRegion))
      return TALOS_RT_INVALID_LIFECYCLE;
    accumulator.valuePlane = plan->state_value;
    accumulator.unknownPlane = plan->state_unknown;
    accumulator.planeBitCount = plan->state_bit_count;
    accumulator.execRegion = execRegion;
    if (auto *bank = wholeChangeBank(root)) {
      if (!context->nextSchedulerSequence ||
          *bank->valid > TALOS_RT_NBA_WHOLE_COMPARED)
        return *bank->valid > TALOS_RT_NBA_WHOLE_COMPARED
                   ? TALOS_RT_INVALID_LIFECYCLE
                   : TALOS_RT_OUT_OF_RESOURCES;
      // A cold site may follow a generated whole capture. Merge in this
      // order so a later partial write sees the captured pending value and
      // earlier round trips survive (1800-2023 4.6(b), 9.4.2, 10.4.2).
      for (uint64_t bit = 0; bit < root.bit_width; bit += 64) {
        size_t word = bit / 64;
        uint64_t mask =
            packedWidthMask(std::min<uint64_t>(64, root.bit_width - bit));
        uint64_t next = bank->value[word] & mask;
        uint64_t unknown = bank->unknown ? bank->unknown[word] & mask : 0;
        recordStaticNBATransient(accumulator, word, mask, next, unknown);
        if (*bank->valid == TALOS_RT_NBA_WHOLE_REWRITTEN)
          accumulator.transient[word] |= bank->transition[word] & mask;
        accumulator.value[word] = next;
        accumulator.unknown[word] = unknown;
        accumulator.writeMask[word] = mask;
      }
      accumulator.sequence = context->nextSchedulerSequence++;
      markStaticNBAAccumulatorPending(context, rootIndex, accumulator);
      context->signalDiagnostics.aotNBAStages += (root.bit_width + 63) / 64;
      *bank->valid = 0;
      return TALOS_RT_OK;
    }
    auto status = consumeGeneratedNBASlots(
        root, [&](uint64_t offset, uint64_t width, uint64_t value,
                  uint64_t unknown, const talos_rt_generated_nba_slot &) {
          size_t word = offset / 64;
          unsigned shift = offset % 64;
          uint64_t mask = packedWidthMask(width);
          auto merge = [&](size_t word, uint64_t mask, uint64_t value,
                           uint64_t unknown) {
            recordStaticNBATransient(accumulator, word, mask, value, unknown);
            accumulator.value[word] = (accumulator.value[word] & ~mask) | value;
            accumulator.unknown[word] =
                (accumulator.unknown[word] & ~mask) | unknown;
            accumulator.writeMask[word] |= mask;
          };
          merge(word, mask << shift, value << shift, unknown << shift);
          if (shift && width > 64 - shift)
            merge(word + 1, mask >> (64 - shift), value >> (64 - shift),
                  unknown >> (64 - shift));
          if (!context->nextSchedulerSequence)
            return TALOS_RT_OUT_OF_RESOURCES;
          accumulator.sequence = context->nextSchedulerSequence++;
          markStaticNBAAccumulatorPending(context, rootIndex, accumulator);
          ++context->signalDiagnostics.aotNBAStages;
          return TALOS_RT_OK;
        });
    if (status != TALOS_RT_OK)
      return status;
  }
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  if (!generated || !hasGeneratedNBAStages(*generated))
    return TALOS_RT_OK;
  if (!generatedNBAStagePending(context, rootIndex)) {
    // Not a write of this time slot any more. The caller may set the dirty
    // bit next, so the fields must not outlive this check.
    std::fill_n(generated->write_mask.data(), (root.bit_width + 63) / 64,
                uint64_t{0});
    generated->valid = 0;
    return TALOS_RT_OK;
  }
  std::optional<uint64_t> stageCount =
      root.bit_width <= TALOS_RT_SCALAR_NBA_MAX_BITS
          ? std::optional<uint64_t>{1}
          : countGeneratedNBAStages(*generated);
  if (!stageCount || generated->exec_region != execRegion ||
      root.bit_width > TALOS_RT_GENERATED_NBA_MAX_BITS)
    return TALOS_RT_INVALID_DESIGN;
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (!accumulator.valid) {
    if (context->nextSchedulerSequence == 0)
      return TALOS_RT_OUT_OF_RESOURCES;
    accumulator.valuePlane = plan->state_value;
    accumulator.unknownPlane = root.bit_width <= TALOS_RT_SCALAR_NBA_MAX_BITS
                                   ? plan->state_unknown
                                   : nullptr;
    accumulator.planeBitCount = plan->state_bit_count;
    accumulator.execRegion = execRegion;
    accumulator.sequence = context->nextSchedulerSequence++;
    markStaticNBAAccumulatorPending(context, rootIndex, accumulator);
  } else if (!bindStaticNBAPlanes(
                 accumulator, plan->state_value,
                 root.bit_width <= TALOS_RT_SCALAR_NBA_MAX_BITS
                     ? plan->state_unknown
                     : nullptr,
                 plan->state_bit_count, execRegion)) {
    return TALOS_RT_INVALID_LIFECYCLE;
  }
  size_t words = static_cast<size_t>((root.bit_width + 63) / 64);
  for (size_t word = 0; word != words; ++word) {
    uint64_t mask = generated->write_mask[word];
    if (word < accumulator.transient.size())
      accumulator.transient[word] |= generated->transient[word];
    recordStaticNBATransient(accumulator, word, mask,
                             generated->value[word] & mask,
                             generated->unknown[word] & mask);
    generated->transient[word] = 0;
    accumulator.value[word] =
        (accumulator.value[word] & ~mask) | (generated->value[word] & mask);
    accumulator.unknown[word] =
        (accumulator.unknown[word] & ~mask) | (generated->unknown[word] & mask);
    accumulator.writeMask[word] |= mask;
    generated->write_mask[word] = 0;
  }
  generated->valid = 0;
  context->signalDiagnostics.aotNBAStages += *stageCount;
  return TALOS_RT_OK;
}

extern "C" uint32_t talos_rt_v1_nba_commit_region(talos_rt_context *context) {
  uint32_t region = talos_rt_commit_region(
      context->activeHomeRegion == UINT32_MAX ? uint32_t(TALOS_RT_REGION_ACTIVE)
                                              : context->activeHomeRegion);
  if (region == UINT32_MAX)
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return region;
}

extern "C" void talos_rt_v1_static_nba_stage_wide(
    talos_rt_context *context, uint32_t rootIndex, uint64_t rootOffset,
    uint64_t bitWidth, uint64_t value, uint64_t unknown, uint32_t hasUnknown) {
  if (!context)
    return;
  // A process goes on in its generated code after the plan is given up, but
  // outside of the generated schedule.
  if ((activeNativeAOTContext != context &&
       !context->nativeScheduleDeoptimized) ||
      hasUnknown > 1 || bitWidth == 0 || bitWidth > 64 ||
      rootIndex >= context->nativeScheduleNBARootCount ||
      rootIndex >= context->staticNBAAccumulators.size() ||
      !context->nativeSchedulePlan) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return;
  }
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  if (rootOffset > root.bit_width || bitWidth > root.bit_width - rootOffset) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_LAYOUT_MISMATCH);
    return;
  }
  uint32_t execRegion = talos_rt_v1_nba_commit_region(context);
  if (execRegion == UINT32_MAX)
    return;
  if (execRegion == TALOS_RT_REGION_NBA && !context->nativeScheduleDeoptimized)
    if (talos_rt_status status = orderBeforeStageUnlocked(context);
        status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return;
    }
  // The accumulators are committed before the queue, so an assignment after one
  // that is there goes there too (IEEE 1800-2023 4.6(b)). So does every one
  // once the plan is given up.
  if (context->nativeScheduleDeoptimized ||
      (context->generatedNBAsOrdered && execRegion == TALOS_RT_REGION_NBA) ||
      context->staticNBASlowRoots[rootIndex] != 0) [[unlikely]] {
    const auto *plan = context->nativeSchedulePlan;
    const uint64_t handle = talos_rt_stable_handle_encode(
        TALOS_RT_STABLE_HANDLE_STATIC, root.static_state, rootOffset);
    const uint64_t noUnknown = 0;
    const talos_rt_status status = schedulerNBA(
        context, plan->state_value, plan->state_unknown, plan->state_bit_count,
        handle, bitWidth, 0, reinterpret_cast<const uint8_t *>(&value),
        plan->state_unknown ? reinterpret_cast<const uint8_t *>(
                                  hasUnknown ? &unknown : &noUnknown)
                            : nullptr,
        NBAPayload::Packed);
    if (status != TALOS_RT_OK)
      context->schedulerStatus = status;
    return;
  }
  if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
          context, rootIndex, execRegion);
      status != TALOS_RT_OK) {
    context->schedulerStatus = status;
    return;
  }
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  if (!accumulator.valid) {
    if (context->nextSchedulerSequence == 0) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return;
    }
    accumulator.valuePlane = plan->state_value;
    accumulator.unknownPlane = hasUnknown ? plan->state_unknown : nullptr;
    accumulator.planeBitCount = plan->state_bit_count;
    accumulator.execRegion = execRegion;
    accumulator.sequence = context->nextSchedulerSequence++;
    markStaticNBAAccumulatorPending(context, rootIndex, accumulator);
  } else if (!bindStaticNBAPlanes(accumulator, plan->state_value,
                                  hasUnknown ? plan->state_unknown : nullptr,
                                  plan->state_bit_count, execRegion)) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return;
  }
  uint64_t sourceMask = packedWidthMask(bitWidth);
  value &= sourceMask;
  unknown = hasUnknown ? unknown & sourceMask : 0;
  size_t word = static_cast<size_t>(rootOffset / 64);
  unsigned shift = static_cast<unsigned>(rootOffset % 64);
  uint64_t lowMask = sourceMask << shift;
  recordStaticNBATransient(accumulator, word, lowMask, value << shift,
                           unknown << shift);
  accumulator.value[word] =
      (accumulator.value[word] & ~lowMask) | (value << shift);
  accumulator.unknown[word] =
      (accumulator.unknown[word] & ~lowMask) | (unknown << shift);
  accumulator.writeMask[word] |= lowMask;
  if (shift != 0 && bitWidth > 64 - shift) {
    uint64_t highMask = sourceMask >> (64 - shift);
    recordStaticNBATransient(accumulator, word + 1, highMask,
                             value >> (64 - shift), unknown >> (64 - shift));
    accumulator.value[word + 1] =
        (accumulator.value[word + 1] & ~highMask) | (value >> (64 - shift));
    accumulator.unknown[word + 1] =
        (accumulator.unknown[word + 1] & ~highMask) | (unknown >> (64 - shift));
    accumulator.writeMask[word + 1] |= highMask;
  }
  shareStageWithGeneratedCode(context, root, accumulator);
  ++context->signalDiagnostics.aotNBAStages;
}

extern "C" talos_rt_status talos_rt_v1_static_nba_claim(
    talos_rt_context *context, uint32_t rootIndex, uint8_t *valuePlane,
    uint8_t *unknownPlane, uint64_t planeBitCount, uint64_t rootOffset,
    uint64_t bitWidth, uint64_t value, uint64_t unknown) {
  // Once the generated schedule is given up nobody commits its slots any more.
  // The queue of the runtime keeps the order of the assignments (IEEE
  // 1800-2023 4.6(b), 10.4.2).
  if (context && context->nativeSchedulePlan &&
      context->nativeScheduleDeoptimized) {
    if (rootIndex >= context->nativeScheduleNBARootCount || bitWidth == 0 ||
        bitWidth > 64)
      return TALOS_RT_INVALID_ARGUMENT;
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    const talos_rt_static_nba_root &root =
        context->nativeScheduleNBARoots[rootIndex];
    if (rootOffset > root.bit_width || bitWidth > root.bit_width - rootOffset)
      return TALOS_RT_LAYOUT_MISMATCH;
    uint64_t rootHandle = talos_rt_stable_handle_encode(
        TALOS_RT_STABLE_HANDLE_STATIC, root.static_state, 0);
    return schedulerNBA(
        context, valuePlane, unknownPlane, planeBitCount,
        nativeHandleOffset(rootHandle, static_cast<int64_t>(rootOffset)),
        bitWidth, 0, reinterpret_cast<const uint8_t *>(&value),
        unknownPlane ? reinterpret_cast<const uint8_t *>(&unknown) : nullptr,
        NBAPayload::Packed);
  }
  return stageStaticNBAPacked(context, rootIndex, valuePlane, unknownPlane,
                              planeBitCount, rootOffset, bitWidth, value,
                              unknown, true);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_string_nba(talos_rt_context *context, uint8_t *valuePlane,
                                 uint64_t planeBitCount, uint64_t bitOffset,
                                 uint64_t delay, talos_rt_string_v1 value,
                                 uint64_t clockingOutput) {
  return schedulerNBA(context, valuePlane, nullptr, planeBitCount, bitOffset,
                      64, delay, reinterpret_cast<const uint8_t *>(&value),
                      nullptr, NBAPayload::String, UINT64_MAX, false,
                      clockingOutput);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_object_nba(talos_rt_context *context, uint8_t *valuePlane,
                                 uint64_t planeBitCount, uint64_t bitOffset,
                                 uint64_t delay, talos_rt_object_v1 *value,
                                 uint64_t clockingOutput) {
  talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(value);
  return schedulerNBA(context, valuePlane, nullptr, planeBitCount, bitOffset,
                      64, delay, reinterpret_cast<const uint8_t *>(&word),
                      nullptr, NBAPayload::Object, UINT64_MAX, false,
                      clockingOutput);
}

#if defined(__x86_64__) || defined(_M_X64)
__attribute__((target("avx2"))) bool
countGeneratedNBA256StagesAVX2(const GeneratedNBAStorage &generated,
                               uint8_t &stageCount) {
  __m256i mask = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.write_mask.data()));
  __m256i zero = _mm256_setzero_si256();
  __m256i full = _mm256_set1_epi32(-1);
  __m256i isZero = _mm256_cmpeq_epi32(mask, zero);
  __m256i isFull = _mm256_cmpeq_epi32(mask, full);
  unsigned validLanes = static_cast<unsigned>(
      _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_or_si256(isZero, isFull))));
  if (validLanes != UINT8_MAX)
    return false;
  unsigned zeroLanes =
      static_cast<unsigned>(_mm256_movemask_ps(_mm256_castsi256_ps(isZero)));
  stageCount = static_cast<uint8_t>(8 - __builtin_popcount(zeroLanes));
  return stageCount != 0;
}

__attribute__((target("avx2"))) bool commitGeneratedNBA256ByteAlignedAVX2(
    const GeneratedNBAStorage &generated, uint8_t *workingValue,
    uint8_t *workingUnknown, uint64_t byteOffset) {
  auto *value = reinterpret_cast<__m256i *>(workingValue + byteOffset);
  auto *unknown = reinterpret_cast<__m256i *>(workingUnknown + byteOffset);
  __m256i oldValue = _mm256_loadu_si256(value);
  __m256i oldUnknown = _mm256_loadu_si256(unknown);
  __m256i writeMask = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.write_mask.data()));
  __m256i stagedValue = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.value.data()));
  __m256i stagedUnknown = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.unknown.data()));
  __m256i newValue = _mm256_or_si256(_mm256_andnot_si256(writeMask, oldValue),
                                     _mm256_and_si256(writeMask, stagedValue));
  __m256i newUnknown =
      _mm256_or_si256(_mm256_andnot_si256(writeMask, oldUnknown),
                      _mm256_and_si256(writeMask, stagedUnknown));
  __m256i changed = _mm256_or_si256(_mm256_xor_si256(oldValue, newValue),
                                    _mm256_xor_si256(oldUnknown, newUnknown));
  _mm256_storeu_si256(value, newValue);
  _mm256_storeu_si256(unknown, newUnknown);
  return !_mm256_testz_si256(changed, changed);
}

__attribute__((target("avx2"))) bool
commitGeneratedNBA256ShiftedAVX2(const GeneratedNBAStorage &generated,
                                 uint8_t *workingValue, uint8_t *workingUnknown,
                                 uint64_t planeBit) {
  size_t byteOffset = static_cast<size_t>(planeBit / 64) * sizeof(uint64_t);
  uint64_t shift = planeBit % 64;
  __m256i shiftCount = _mm256_set1_epi64x(static_cast<int64_t>(shift));
  __m256i inverseCount = _mm256_set1_epi64x(static_cast<int64_t>(64 - shift));
  __m256i valueLow = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(workingValue + byteOffset));
  __m256i valueHigh = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(workingValue + byteOffset + 8));
  __m256i oldValue =
      _mm256_or_si256(_mm256_srlv_epi64(valueLow, shiftCount),
                      _mm256_sllv_epi64(valueHigh, inverseCount));
  __m256i unknownLow = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(workingUnknown + byteOffset));
  __m256i unknownHigh = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(workingUnknown + byteOffset + 8));
  __m256i oldUnknown =
      _mm256_or_si256(_mm256_srlv_epi64(unknownLow, shiftCount),
                      _mm256_sllv_epi64(unknownHigh, inverseCount));
  __m256i writeMask = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.write_mask.data()));
  __m256i stagedValue = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.value.data()));
  __m256i stagedUnknown = _mm256_loadu_si256(
      reinterpret_cast<const __m256i *>(generated.unknown.data()));
  __m256i newValue = _mm256_or_si256(_mm256_andnot_si256(writeMask, oldValue),
                                     _mm256_and_si256(writeMask, stagedValue));
  __m256i newUnknown =
      _mm256_or_si256(_mm256_andnot_si256(writeMask, oldUnknown),
                      _mm256_and_si256(writeMask, stagedUnknown));
  __m256i changed = _mm256_or_si256(_mm256_xor_si256(oldValue, newValue),
                                    _mm256_xor_si256(oldUnknown, newUnknown));

  alignas(32) uint64_t valueWords[4];
  alignas(32) uint64_t unknownWords[4];
  _mm256_store_si256(reinterpret_cast<__m256i *>(valueWords), newValue);
  _mm256_store_si256(reinterpret_cast<__m256i *>(unknownWords), newUnknown);
  auto merge = [&](uint8_t *plane, const uint64_t *root) {
    auto loadWord = [&](unsigned word) {
      uint64_t value;
      std::memcpy(&value, plane + byteOffset + word * sizeof(uint64_t),
                  sizeof(value));
      return value;
    };
    auto storeWord = [&](unsigned word, uint64_t value) {
      std::memcpy(plane + byteOffset + word * sizeof(uint64_t), &value,
                  sizeof(value));
    };
    uint64_t lowMask = (uint64_t{1} << shift) - 1;
    storeWord(0, (loadWord(0) & lowMask) | (root[0] << shift));
    for (unsigned word = 1; word != 4; ++word)
      storeWord(word, (root[word - 1] >> (64 - shift)) | (root[word] << shift));
    storeWord(4, (loadWord(4) & ~lowMask) | (root[3] >> (64 - shift)));
  };
  merge(workingValue, valueWords);
  merge(workingUnknown, unknownWords);
  return !_mm256_testz_si256(changed, changed);
}

__attribute__((target("avx2"))) bool commitStaticNBA256AVX2(
    uint64_t *stagedValueWords, uint64_t *stagedUnknownWords,
    uint64_t *writeMaskWords, uint64_t *changedWords, uint64_t *posedgeWords,
    uint64_t *negedgeWords, uint64_t planeBit, uint64_t planeBitCount,
    uint8_t *workingValue, uint8_t *workingUnknown, uint64_t *canonicalValue,
    uint64_t *canonicalUnknown, bool synchronizeCanonical,
    bool trackTransitions, bool updateStagedValues) {
  size_t wordOffset = static_cast<size_t>(planeBit / 64);
  unsigned shift = static_cast<unsigned>(planeBit % 64);
  size_t byteOffset = wordOffset * sizeof(uint64_t);
  size_t planeBytes = static_cast<size_t>((planeBitCount + 7) / 8);
  size_t segmentBytes =
      std::min((shift == 0 ? size_t{4} : size_t{5}) * sizeof(uint64_t),
               planeBytes - byteOffset);
  alignas(32) uint64_t workingValueWords[5] = {};
  alignas(32) uint64_t workingUnknownWords[5] = {};
  std::memcpy(workingValueWords, workingValue + byteOffset, segmentBytes);
  std::memcpy(workingUnknownWords, workingUnknown + byteOffset, segmentBytes);
  alignas(32) uint64_t oldValueWords[4];
  alignas(32) uint64_t oldUnknownWords[4];
  auto extractRoot = [&](const uint64_t *segment, uint64_t *root) {
    if (shift == 0) {
      std::memcpy(root, segment, sizeof(oldValueWords));
      return;
    }
    for (unsigned word = 0; word != 4; ++word)
      root[word] =
          (segment[word] >> shift) | (segment[word + 1] << (64 - shift));
  };
  extractRoot(workingValueWords, oldValueWords);
  extractRoot(workingUnknownWords, oldUnknownWords);
  __m256i writeMask =
      _mm256_loadu_si256(reinterpret_cast<const __m256i *>(writeMaskWords));
  __m256i oldValue =
      _mm256_load_si256(reinterpret_cast<const __m256i *>(oldValueWords));
  __m256i oldUnknown =
      _mm256_load_si256(reinterpret_cast<const __m256i *>(oldUnknownWords));
  __m256i stagedValue =
      _mm256_loadu_si256(reinterpret_cast<const __m256i *>(stagedValueWords));
  __m256i stagedUnknown =
      _mm256_loadu_si256(reinterpret_cast<const __m256i *>(stagedUnknownWords));
  __m256i newValue = _mm256_or_si256(_mm256_andnot_si256(writeMask, oldValue),
                                     _mm256_and_si256(writeMask, stagedValue));
  __m256i newUnknown =
      _mm256_or_si256(_mm256_andnot_si256(writeMask, oldUnknown),
                      _mm256_and_si256(writeMask, stagedUnknown));
  __m256i changed = _mm256_or_si256(_mm256_xor_si256(oldValue, newValue),
                                    _mm256_xor_si256(oldUnknown, newUnknown));
  if (updateStagedValues) {
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(stagedValueWords),
                        newValue);
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(stagedUnknownWords),
                        newUnknown);
  }
  if (trackTransitions) {
    __m256i oldZero = _mm256_andnot_si256(_mm256_or_si256(oldUnknown, oldValue),
                                          _mm256_set1_epi64x(-1));
    __m256i oldOne = _mm256_andnot_si256(oldUnknown, oldValue);
    __m256i newZero = _mm256_andnot_si256(_mm256_or_si256(newUnknown, newValue),
                                          _mm256_set1_epi64x(-1));
    __m256i newOne = _mm256_andnot_si256(newUnknown, newValue);
    __m256i posedge = _mm256_or_si256(_mm256_andnot_si256(newZero, oldZero),
                                      _mm256_and_si256(oldUnknown, newOne));
    __m256i negedge = _mm256_or_si256(_mm256_andnot_si256(newOne, oldOne),
                                      _mm256_and_si256(oldUnknown, newZero));
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(changedWords), changed);
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(posedgeWords), posedge);
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(negedgeWords), negedge);
  }
  alignas(32) uint64_t newValueWords[4];
  alignas(32) uint64_t newUnknownWords[4];
  _mm256_store_si256(reinterpret_cast<__m256i *>(newValueWords), newValue);
  _mm256_store_si256(reinterpret_cast<__m256i *>(newUnknownWords), newUnknown);
  auto mergeRoot = [&](uint64_t *segment, const uint64_t *rootWords) {
    if (shift == 0) {
      std::memcpy(segment, rootWords, 4 * sizeof(*rootWords));
    } else {
      uint64_t lowMask = (uint64_t{1} << shift) - 1;
      segment[0] = (segment[0] & lowMask) | (rootWords[0] << shift);
      for (unsigned word = 1; word != 4; ++word)
        segment[word] =
            (rootWords[word - 1] >> (64 - shift)) | (rootWords[word] << shift);
      segment[4] = (segment[4] & ~lowMask) | (rootWords[3] >> (64 - shift));
    }
  };
  mergeRoot(workingValueWords, newValueWords);
  mergeRoot(workingUnknownWords, newUnknownWords);
  std::memcpy(workingValue + byteOffset, workingValueWords, segmentBytes);
  std::memcpy(workingUnknown + byteOffset, workingUnknownWords, segmentBytes);
  if (synchronizeCanonical) {
    mergeRoot(canonicalValue + wordOffset, newValueWords);
    mergeRoot(canonicalUnknown + wordOffset, newUnknownWords);
  }
  return !_mm256_testz_si256(changed, changed);
}
#endif

#if defined(__x86_64__) || defined(_M_X64)
// The vector commits below write the generated planes directly.
static void
markGeneratedNBA256UnknownUnlocked(const talos_rt_context *context,
                                   const GeneratedNBAStorage &generated,
                                   uint64_t planeBit) {
  for (unsigned word = 0; word != 4; ++word)
    markNativeUnknownBitsUnlocked(context, planeBit + 64 * word, 64,
                                  generated.unknown[word],
                                  generated.write_mask[word]);
}

static bool validBoundNativeStateRangeUnlocked(const talos_rt_context *context,
                                               uint64_t bitOffset,
                                               uint64_t bitWidth) {
  if (!context->nativeStateValue && !context->nativeStateUnknown &&
      context->nativeStateBitCount == 0)
    return true;
  return context->nativeStateValue && context->nativeStateUnknown &&
         bitOffset <= context->nativeStateBitCount &&
         bitWidth <= context->nativeStateBitCount - bitOffset;
}

static talos_rt_status syncBoundNativeStateFromScheduleUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!context->nativeStateValue && !context->nativeStateUnknown &&
      context->nativeStateBitCount == 0)
    return TALOS_RT_OK;
  if (!plan || !plan->state_value || !plan->state_unknown ||
      bitOffset > plan->state_bit_count ||
      bitWidth > plan->state_bit_count - bitOffset ||
      !validBoundNativeStateRangeUnlocked(context, bitOffset, bitWidth))
    return TALOS_RT_LAYOUT_MISMATCH;
  if (context->nativeStateValue == plan->state_value &&
      context->nativeStateUnknown == plan->state_unknown)
    return TALOS_RT_OK;
  for (uint64_t local = 0; local < bitWidth; local += 64) {
    uint64_t width = std::min<uint64_t>(64, bitWidth - local);
    uint64_t offset = bitOffset + local;
    uint64_t value = loadPackedBytes(plan->state_value, offset, width);
    uint64_t unknown = loadPackedBytes(plan->state_unknown, offset, width);
    if (!storeNativeScheduleStateUnlocked(context, offset, width, value,
                                          unknown))
      return TALOS_RT_LAYOUT_MISMATCH;
  }
  return TALOS_RT_OK;
}
#endif

talos_rt_status tryCommitGeneratedNBA256Unlocked(talos_rt_context *context,
                                                 uint32_t rootIndex,
                                                 uint32_t barrierRegion,
                                                 bool &changed, bool &handled) {
  handled = false;
#if defined(__x86_64__) || defined(_M_X64)
  if (!context->nativeScheduleAVX2 ||
      rootIndex >= context->nativeScheduleNBARootCount ||
      rootIndex >= context->staticNBAAccumulators.size() ||
      rootIndex >= context->staticNBASlowRoots.size())
    return TALOS_RT_OK;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  if (!generated || !hasGeneratedNBAStages(*generated) || accumulator.valid ||
      context->staticNBASlowRoots[rootIndex] != 0 || root.bit_width != 256 ||
      nativeStaticRootDirty(context, root.static_state) ||
      generated->exec_region != barrierRegion ||
      staticNBARootNeedsTransitions(context, rootIndex))
    return TALOS_RT_OK;
  std::optional<uint64_t> stageCount = countGeneratedNBAStages(*generated);
  if (!stageCount)
    return TALOS_RT_OK;
  const NativeStaticState *staticState =
      findNativeStaticState(context, root.static_state);
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  bool synchronizeCanonical =
      activeNativeAOTContext != context || !canUseStaticAOTFanout(context);
  bool canonical = plan && context->execution &&
                   context->execution->state_bit_count == plan->state_bit_count;
  if (!staticState || staticState->bitWidth != root.bit_width || !canonical ||
      staticState->bitOffset > plan->state_bit_count ||
      root.bit_width > plan->state_bit_count - staticState->bitOffset ||
      !validBoundNativeStateRangeUnlocked(context, staticState->bitOffset,
                                          root.bit_width) ||
      (synchronizeCanonical &&
       (context->stateValue.size() != (plan->state_bit_count + 63) / 64 ||
        context->stateUnknown.size() != context->stateValue.size())))
    return TALOS_RT_OK;
  auto loadOverrideMask = [&](const std::vector<uint64_t> &plane,
                              uint64_t offset, uint64_t width) {
    return plane.empty() ? uint64_t{0}
                         : loadPackedBytes(
                               reinterpret_cast<const uint8_t *>(plane.data()),
                               offset, width);
  };
  if (context->overridesActive())
    for (uint64_t local = 0; local < root.bit_width; local += 64) {
      uint64_t planeBit = staticState->bitOffset + local;
      if ((loadOverrideMask(context->forceMask, planeBit, 64) |
           loadOverrideMask(context->assignMask, planeBit, 64)) != 0)
        return TALOS_RT_OK;
    }
  if (context->nextSchedulerSequence == 0)
    return TALOS_RT_OUT_OF_RESOURCES;
  ++context->nextSchedulerSequence;
  markGeneratedNBA256UnknownUnlocked(context, *generated,
                                     staticState->bitOffset);
  bool rootChanged = commitStaticNBA256AVX2(
      generated->value, generated->unknown, generated->write_mask, nullptr,
      nullptr, nullptr, staticState->bitOffset, plan->state_bit_count,
      plan->state_value, plan->state_unknown, context->stateValue.data(),
      context->stateUnknown.data(), synchronizeCanonical, false, false);
  if (!synchronizeCanonical && rootChanged)
    markNativeRangeBitsUnlocked(context, staticState->bitOffset,
                                root.bit_width);
  if (talos_rt_status status = syncBoundNativeStateFromScheduleUnlocked(
          context, staticState->bitOffset, root.bit_width);
      status != TALOS_RT_OK)
    return status;
  changed |= rootChanged;
  context->signalDiagnostics.aotNBAStages += *stageCount;
  std::fill(std::begin(generated->write_mask), std::end(generated->write_mask),
            uint64_t{0});
  generated->valid = 0;
  ++context->signalDiagnostics.aotNBACommits;
  handled = true;
#else
  (void)context;
  (void)rootIndex;
  (void)barrierRegion;
  (void)changed;
#endif
  return TALOS_RT_OK;
}

// A detached native image still needs the committed bits even when the
// generated current value is unchanged (1800-2023 4.5, 10.4.2).
static bool
nativeImageMatchesNBAPlan(const talos_rt_context *context,
                          const talos_rt_native_schedule_plan *plan) {
  return (!context->nativeStateValue && !context->nativeStateUnknown &&
          context->nativeStateBitCount == 0) ||
         (context->nativeStateValue == plan->state_value &&
          context->nativeStateUnknown == plan->state_unknown &&
          context->nativeStateBitCount == plan->state_bit_count);
}

talos_rt_status tryCommitGeneratedNBAScalarUnlocked(
    talos_rt_context *context, uint32_t rootIndex, uint32_t barrierRegion,
    bool &changed, bool &handled, bool trustedStaticFanout = false) {
  handled = false;
  if (rootIndex >= context->nativeScheduleNBARootCount ||
      rootIndex >= context->staticNBAAccumulators.size() ||
      rootIndex >= context->staticNBASlowRoots.size())
    return TALOS_RT_OK;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  // A transient mask needs the general commit's per-bit change reporting.
  if (!generated || !hasGeneratedNBAStages(*generated) || accumulator.valid ||
      generated->transient[0] != 0 ||
      context->staticNBASlowRoots[rootIndex] != 0 || root.bit_width > 64 ||
      (!trustedStaticFanout &&
       nativeStaticRootDirty(context, root.static_state)) ||
      generated->exec_region != barrierRegion ||
      (!trustedStaticFanout &&
       (activeNativeAOTContext != context || !canUseStaticAOTFanout(context))))
    return TALOS_RT_OK;
  // A scalar record represents one final root update regardless of its bit
  // width. Unlike the 256-bit lane form, its mask need not consist of full
  // 32-bit lanes.
  constexpr uint64_t stageCount = 1;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  uint64_t stateOffset =
      rootIndex < context->nativeScheduleGeneratedNBAOffsets.size()
          ? context->nativeScheduleGeneratedNBAOffsets[rootIndex]
          : UINT64_MAX;
  if (!plan || stateOffset == UINT64_MAX ||
      stateOffset > plan->state_bit_count ||
      root.bit_width > plan->state_bit_count - stateOffset)
    return TALOS_RT_OK;
  uint64_t widthMask = packedWidthMask(root.bit_width);
  uint64_t writeMask = generated->write_mask[0] & widthMask;
  auto loadOverrideMask = [&](const std::vector<uint64_t> &plane) {
    return plane.empty() ? uint64_t{0}
                         : loadPackedBytes(
                               reinterpret_cast<const uint8_t *>(plane.data()),
                               stateOffset, root.bit_width);
  };
  writeMask &= ~(loadOverrideMask(context->forceMask) |
                 loadOverrideMask(context->assignMask));
  uint64_t oldValue =
      loadPackedBytes(plan->state_value, stateOffset, root.bit_width);
  uint64_t oldUnknown =
      loadPackedBytes(plan->state_unknown, stateOffset, root.bit_width);
  uint64_t newValue =
      (oldValue & ~writeMask) | (generated->value[0] & writeMask);
  uint64_t newUnknown =
      (oldUnknown & ~writeMask) | (generated->unknown[0] & writeMask);
  bool rootChanged = oldValue != newValue || oldUnknown != newUnknown;
  if ((rootChanged || !nativeImageMatchesNBAPlan(context, plan)) &&
      !storeNativeScheduleStateUnlocked(context, stateOffset, root.bit_width,
                                        newValue, newUnknown, oldUnknown))
    return TALOS_RT_LAYOUT_MISMATCH;
  // The commit writes the generated planes only.
  if (rootChanged)
    markNativeRangeBitsUnlocked(context, stateOffset, root.bit_width);
  changed |= rootChanged;
  context->signalDiagnostics.aotNBAStages += stageCount;
  generated->write_mask[0] = 0;
  generated->valid = 0;
  ++context->signalDiagnostics.aotNBACommits;
  handled = true;
  if (rootChanged)
    talos_rt_v1_scheduler_static_transition(context, root.static_state, 0,
                                            root.bit_width, oldValue,
                                            oldUnknown, newValue, newUnknown);
  return context->schedulerStatus;
}

// Certified independent fixed slots publish their final transitions at the
// common NBA barrier. This traverses static storage, never a runtime queue.
static talos_rt_status
commitGeneratedNBASlotsUnlocked(talos_rt_context *context, uint32_t rootIndex,
                                bool &changed) {
  const auto &root = context->nativeScheduleNBARoots[rootIndex];
  const auto *plan = context->nativeSchedulePlan;
  const auto *state = findNativeStaticState(context, root.static_state);
  if (!plan || !state || state->bitWidth != root.bit_width ||
      state->bitOffset > plan->state_bit_count ||
      root.bit_width > plan->state_bit_count - state->bitOffset)
    return TALOS_RT_LAYOUT_MISMATCH;
  bool canonical = context->execution &&
                   context->execution->state_bit_count == plan->state_bit_count;
  if (canonical &&
      (context->stateValue.size() != (plan->state_bit_count + 63) / 64 ||
       context->stateUnknown.size() != context->stateValue.size()))
    return TALOS_RT_LAYOUT_MISMATCH;
  const bool sharedCanonical =
      canonical &&
      reinterpret_cast<const uint8_t *>(context->stateValue.data()) ==
          plan->state_value &&
      reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) ==
          plan->state_unknown;
  const bool sharedNative = nativeImageMatchesNBAPlan(context, plan);
  auto status = consumeGeneratedNBASlots(
      root,
      [&](uint64_t offset, uint64_t width, uint64_t value, uint64_t unknown,
          const talos_rt_generated_nba_slot &slot) {
        uint64_t planeBit = state->bitOffset + offset;
        auto overrideMask = [&](const std::vector<uint64_t> &plane) {
          return plane.empty()
                     ? uint64_t{0}
                     : loadPackedBytes(
                           reinterpret_cast<const uint8_t *>(plane.data()),
                           planeBit, width);
        };
        uint64_t mask =
            packedWidthMask(width) & ~(overrideMask(context->forceMask) |
                                       overrideMask(context->assignMask));
        uint64_t oldValue = loadPackedBytes(plan->state_value, planeBit, width);
        uint64_t oldUnknown =
            loadPackedBytes(plan->state_unknown, planeBit, width);
        uint64_t newValue = (oldValue & ~mask) | (value & mask);
        uint64_t newUnknown = (oldUnknown & ~mask) | (unknown & mask);
        slot.transition[0] = oldValue;
        if (context->twoState()) {
          slot.transition[1] = newValue;
        } else {
          slot.transition[1] = oldUnknown;
          slot.transition[2] = newValue;
          slot.transition[3] = newUnknown;
        }
        ++context->signalDiagnostics.aotNBAStages;
        ++context->signalDiagnostics.aotNBACommits;
        // LRM 10.4.2: consume the NBA even when its value is unchanged.
        // LRM 9.4.2, 10.6.2, 38.34: compare both planes after applying
        // force/assign masks; an unchanged shared image needs no rewrite or
        // change event. Detached canonical/native mirrors still need a copy.
        if (sharedCanonical && sharedNative && oldValue == newValue &&
            oldUnknown == newUnknown)
          return TALOS_RT_OK;
        // Runtime actors can read the canonical planes after a handover even
        // when they no longer share the generated storage. Commit both images,
        // as the ordinary root accumulator does, before publishing any chunk.
        if (canonical && !sharedCanonical) {
          storePackedBytes(
              reinterpret_cast<uint8_t *>(context->stateValue.data()), planeBit,
              width, newValue);
          storePackedBytes(
              reinterpret_cast<uint8_t *>(context->stateUnknown.data()),
              planeBit, width, newUnknown);
        }
        if (!storeNativeScheduleStateUnlocked(context, planeBit, width,
                                              newValue, newUnknown, oldUnknown))
          return TALOS_RT_LAYOUT_MISMATCH;
        return TALOS_RT_OK;
      },
      false);
  if (status != TALOS_RT_OK)
    return status;
  return consumeGeneratedNBASlots(
      root, [&](uint64_t offset, uint64_t width, uint64_t, uint64_t,
                const talos_rt_generated_nba_slot &slot) {
        uint64_t oldValue = slot.transition[0];
        uint64_t oldUnknown = context->twoState() ? 0 : slot.transition[1];
        uint64_t newValue = slot.transition[context->twoState() ? 1 : 2];
        uint64_t newUnknown = context->twoState() ? 0 : slot.transition[3];
        bool transition =
            ((oldValue ^ newValue) | (oldUnknown ^ newUnknown)) != 0;
        changed |= transition;
        if (transition)
          talos_rt_v1_scheduler_static_transition(
              context, root.static_state, offset, width, oldValue, oldUnknown,
              newValue, newUnknown);
        return context->schedulerStatus;
      });
}

static std::optional<talos_rt_status>
commitWholeChangeBank(talos_rt_context *context, uint32_t index,
                      const talos_rt_generated_nba_slot &bank, bool &changed);

talos_rt_status commitStaticNBARootUnlocked(talos_rt_context *context,
                                            uint32_t rootIndex,
                                            uint32_t barrierRegion,
                                            bool &changed,
                                            bool allowGeneratedFast = true) {
  if (!context->nativeSchedulePlan)
    return TALOS_RT_OK;
  if (rootIndex >= context->staticNBAAccumulators.size() ||
      rootIndex >= context->nativeScheduleNBARootCount)
    return TALOS_RT_INVALID_DESIGN;
  const talos_rt_static_nba_root &root =
      context->nativeScheduleNBARoots[rootIndex];
  StaticNBAAccumulator &accumulator = context->staticNBAAccumulators[rootIndex];
  GeneratedNBAStorage generated(root.generated_accumulator,
                                context->twoState());
  if (barrierRegion == TALOS_RT_REGION_NBA && hasGeneratedNBASlots(root)) {
    if (!accumulator.valid) {
      if (auto *bank = wholeChangeBank(root)) {
        if (auto status =
                commitWholeChangeBank(context, rootIndex, *bank, changed))
          return *status;
      } else
        return commitGeneratedNBASlotsUnlocked(context, rootIndex, changed);
    }
    if (auto status = materializeGeneratedNBAAccumulatorUnlocked(
            context, rootIndex, barrierRegion);
        status != TALOS_RT_OK)
      return status;
  }
  // The barrier of another region leaves what generated code has staged: a
  // delayed drive takes effect in Active, before the NBAs that a process has
  // already issued in the same time step (IEEE 1800-2023 4.4.2, 10.3.3).
  const bool staged = generated && hasGeneratedNBAStages(*generated) &&
                      generated->exec_region == barrierRegion;
  if (!staged &&
      (!accumulator.valid || accumulator.execRegion != barrierRegion))
    return TALOS_RT_OK;
  if (allowGeneratedFast) {
    bool generatedHandled = false;
    if (talos_rt_status status = tryCommitGeneratedNBAScalarUnlocked(
            context, rootIndex, barrierRegion, changed, generatedHandled);
        status != TALOS_RT_OK || generatedHandled)
      return status;
    if (talos_rt_status status = tryCommitGeneratedNBA256Unlocked(
            context, rootIndex, barrierRegion, changed, generatedHandled);
        status != TALOS_RT_OK || generatedHandled)
      return status;
  }
  bool trackTransitions = staticNBARootNeedsTransitions(context, rootIndex);
  if (staged)
    if (talos_rt_status status = materializeGeneratedNBAAccumulatorUnlocked(
            context, rootIndex, barrierRegion);
        status != TALOS_RT_OK)
      return status;
  if (!accumulator.valid || accumulator.execRegion != barrierRegion)
    return TALOS_RT_OK;
  // A round trip leaves old == new, so only per-bit publication reports it.
  trackTransitions |=
      std::any_of(accumulator.transient.begin(), accumulator.transient.end(),
                  [](uint64_t word) { return word != 0; });
  const NativeStaticState *staticState =
      findNativeStaticState(context, root.static_state);
  if (!staticState || staticState->bitWidth != root.bit_width ||
      staticState->bitOffset > accumulator.planeBitCount ||
      root.bit_width > accumulator.planeBitCount - staticState->bitOffset)
    return TALOS_RT_LAYOUT_MISMATCH;
  bool canonical = context->execution && context->execution->state_bit_count ==
                                             accumulator.planeBitCount;
  if (canonical &&
      (context->stateValue.size() != (accumulator.planeBitCount + 63) / 64 ||
       context->stateUnknown.size() != context->stateValue.size()))
    return TALOS_RT_INVALID_DESIGN;
  auto *workingValue = accumulator.valuePlane;
  // A known right-hand side stages no unknown plane, also into a four-state
  // root. The old X/Z bits still decide the edges and the bits outside the
  // write mask (IEEE 1800-2023 9.4.2, lrm-2023.txt:14752-14760). A two-state
  // design may have no unknown plane at all.
  auto *workingUnknown = accumulator.unknownPlane
                             ? accumulator.unknownPlane
                             : context->nativeSchedulePlan->state_unknown;
  if (!workingValue)
    return TALOS_RT_INVALID_DESIGN;
  auto loadMask = [&](const std::vector<uint64_t> &plane, uint64_t offset,
                      uint64_t width) {
    return !canonical || plane.empty()
               ? uint64_t{0}
               : loadPackedBytes(
                     reinterpret_cast<const uint8_t *>(plane.data()), offset,
                     width);
  };
  bool rootChanged = false;
#if defined(__x86_64__) || defined(_M_X64)
  bool rootHasOverride = false;
  for (uint64_t local = 0; local < root.bit_width && !rootHasOverride;
       local += 64) {
    uint64_t width = std::min<uint64_t>(64, root.bit_width - local);
    uint64_t planeBit = staticState->bitOffset + local;
    rootHasOverride = (loadMask(context->forceMask, planeBit, width) |
                       loadMask(context->assignMask, planeBit, width)) != 0;
  }
  bool usedAVX2 =
      root.bit_width == 256 && context->nativeScheduleAVX2 && canonical &&
      !nativeStaticRootDirty(context, root.static_state) && !rootHasOverride &&
      accumulator.value.size() == 4 && accumulator.unknown.size() == 4 &&
      accumulator.writeMask.size() == 4 && accumulator.changed.size() == 4 &&
      accumulator.posedge.size() == 4 && accumulator.negedge.size() == 4;
  if (usedAVX2) {
    rootChanged = commitStaticNBA256AVX2(
        accumulator.value.data(), accumulator.unknown.data(),
        accumulator.writeMask.data(), accumulator.changed.data(),
        accumulator.posedge.data(), accumulator.negedge.data(),
        staticState->bitOffset, accumulator.planeBitCount, workingValue,
        workingUnknown, context->stateValue.data(),
        context->stateUnknown.data(), true, trackTransitions, true);
    auto *canonicalValue =
        reinterpret_cast<uint8_t *>(context->stateValue.data());
    auto *canonicalUnknown =
        reinterpret_cast<uint8_t *>(context->stateUnknown.data());
    for (uint64_t local = 0; local != root.bit_width; local += 64) {
      uint64_t planeBit = staticState->bitOffset + local;
      uint64_t newValue = loadPackedBytes(canonicalValue, planeBit, 64);
      uint64_t newUnknown = loadPackedBytes(canonicalUnknown, planeBit, 64);
      if (!storeNativeScheduleStateUnlocked(context, planeBit, 64, newValue,
                                            newUnknown))
        return TALOS_RT_LAYOUT_MISMATCH;
    }
  } else
#endif
    for (uint64_t local = 0; local < root.bit_width; local += 64) {
      size_t word = static_cast<size_t>(local / 64);
      uint64_t width = std::min<uint64_t>(64, root.bit_width - local);
      uint64_t widthMask = packedWidthMask(width);
      uint64_t planeBit = staticState->bitOffset + local;
      uint64_t writeMask = accumulator.writeMask[word] & widthMask;
      writeMask &= ~(loadMask(context->forceMask, planeBit, width) |
                     loadMask(context->assignMask, planeBit, width));
      uint64_t oldValue = loadPackedBytes(workingValue, planeBit, width);
      uint64_t oldUnknown =
          workingUnknown ? loadPackedBytes(workingUnknown, planeBit, width)
                         : uint64_t{0};
      uint64_t newValue =
          (oldValue & ~writeMask) | (accumulator.value[word] & writeMask);
      uint64_t newUnknown =
          (oldUnknown & ~writeMask) | (accumulator.unknown[word] & writeMask);
      uint64_t changedBits =
          ((oldValue ^ newValue) | (oldUnknown ^ newUnknown) |
           (word < accumulator.transient.size()
                ? (accumulator.transient[word] & writeMask)
                : uint64_t{0})) &
          widthMask;
      if (trackTransitions) {
        uint64_t oldZero = ~oldUnknown & ~oldValue & widthMask;
        uint64_t oldOne = ~oldUnknown & oldValue & widthMask;
        uint64_t newZero = ~newUnknown & ~newValue & widthMask;
        uint64_t newOne = ~newUnknown & newValue & widthMask;
        accumulator.changed[word] = changedBits;
        accumulator.posedge[word] =
            ((oldZero & ~newZero) | (oldUnknown & newOne)) & widthMask;
        accumulator.negedge[word] =
            ((oldOne & ~newOne) | (oldUnknown & newZero)) & widthMask;
      }
      accumulator.value[word] = newValue;
      accumulator.unknown[word] = newUnknown;
      rootChanged |= changedBits != 0;
      if (accumulator.valuePlane)
        storePackedBytes(accumulator.valuePlane, planeBit, width, newValue);
      if (accumulator.unknownPlane)
        storePackedBytes(accumulator.unknownPlane, planeBit, width, newUnknown);
      if (canonical) {
        storePackedBytes(
            reinterpret_cast<uint8_t *>(context->stateValue.data()), planeBit,
            width, newValue);
        storePackedBytes(
            reinterpret_cast<uint8_t *>(context->stateUnknown.data()), planeBit,
            width, newUnknown);
      }
      // LRM 6.11.2, 10.4.2: preserve the native pre-commit unknown bits
      // when this accumulator writes the shared image. A detached staging
      // plane cannot supply that snapshot, so it retains the mirror recheck.
      const auto *plan = context->nativeSchedulePlan;
      std::optional<uint64_t> nativeOldUnknown;
      if (plan && workingUnknown == plan->state_unknown)
        nativeOldUnknown = oldUnknown;
      if (!storeNativeScheduleStateUnlocked(context, planeBit, width, newValue,
                                            newUnknown, nativeOldUnknown))
        return TALOS_RT_LAYOUT_MISMATCH;
    }
  if (rootChanged) {
    if (!trackTransitions) {
      changed = true;
    } else {
      uint64_t rootHandle = talos_rt_stable_handle_encode(
          TALOS_RT_STABLE_HANDLE_STATIC, root.static_state, 0);
      uint64_t sequence = 0;
      if (rootHandle == UINT64_MAX ||
          !talos_rt_publish_signal_transition_batch_unlocked(
              context, rootHandle, root.bit_width,
              reinterpret_cast<uint8_t *>(accumulator.changed.data()),
              reinterpret_cast<uint8_t *>(accumulator.posedge.data()),
              reinterpret_cast<uint8_t *>(accumulator.negedge.data()), 0,
              &sequence, nullptr, nullptr,
              reinterpret_cast<const uint8_t *>(accumulator.value.data()),
              reinterpret_cast<const uint8_t *>(accumulator.unknown.data())))
        return context->schedulerStatus;
      talos_rt_invalidate_signal_snapshots_unlocked(context, rootHandle,
                                                    root.bit_width);
      if (talos_rt_keeps_signal_snapshots(context)) {
        for (uint64_t bit = 0; bit != root.bit_width; ++bit) {
          uint64_t mask = uint64_t{1} << (bit % 64);
          if ((accumulator.changed[bit / 64] & mask) == 0)
            continue;
          uint64_t eventHandle =
              nativeHandleOffset(rootHandle, static_cast<int64_t>(bit));
          context->signalValueSnapshots[eventHandle] = {
              sequence, (accumulator.value[bit / 64] & mask) != 0,
              (accumulator.unknown[bit / 64] & mask) != 0};
        }
      }
      if (!talos_rt_notify_observer_signal_unlocked(context, rootHandle,
                                                    root.bit_width))
        return context->schedulerStatus;
      changed = true;
    }
  }
  releaseStaticNBAAccumulator(context, accumulator);
  ++context->signalDiagnostics.aotNBACommits;
  return TALOS_RT_OK;
}

#if defined(__x86_64__) || defined(_M_X64)
talos_rt_status tryCommitGeneratedNBA256BatchUnlocked(talos_rt_context *context,
                                                      uint32_t rootCount,
                                                      uint32_t barrierRegion,
                                                      bool &changed,
                                                      bool &handled) {
  handled = false;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan || activeNativeAOTContext != context ||
      !context->nativeScheduleAVX2 || !canUseStaticAOTFanout(context) ||
      context->nativeScheduleDirtyRootsPresent ||
      !context->nativeScheduleGeneratedBatchEligible ||
      rootCount != context->nativeScheduleNBARootCount ||
      rootCount != context->staticNBAAccumulators.size() ||
      rootCount != context->staticNBASlowRoots.size() ||
      rootCount != context->nativeScheduleGeneratedNBAStageCounts.size() ||
      rootCount != context->nativeScheduleGeneratedNBAOffsets.size() ||
      context->nextSchedulerSequence == 0 ||
      context->nextSchedulerSequence > UINT64_MAX - rootCount)
    return TALOS_RT_OK;

  // Validate dynamic slot state before mutating any root. Root layout,
  // transition fanout, and generated-accumulator eligibility were proven once
  // when the revision-coupled plan was installed.
  for (uint32_t index = 0; index != rootCount; ++index) {
    const talos_rt_static_nba_root &root =
        context->nativeScheduleNBARoots[index];
    const StaticNBAAccumulator &accumulator =
        context->staticNBAAccumulators[index];
    GeneratedNBAStorage generated(root.generated_accumulator,
                                  context->twoState());
    uint8_t stageCount = 0;
    if (staticNBARootNeedsTransitions(context, index) || !generated ||
        !hasGeneratedNBAStages(*generated) ||
        !countGeneratedNBA256StagesAVX2(*generated, stageCount) ||
        accumulator.valid || context->staticNBASlowRoots[index] != 0 ||
        generated->exec_region != barrierRegion)
      return TALOS_RT_OK;
    uint64_t offset = context->nativeScheduleGeneratedNBAOffsets[index];
    if (!validBoundNativeStateRangeUnlocked(context, offset, root.bit_width))
      return TALOS_RT_LAYOUT_MISMATCH;
    context->nativeScheduleGeneratedNBAStageCounts[index] = stageCount;
  }

  uint64_t totalStages = 0;
  for (uint32_t index = 0; index != rootCount; ++index) {
    const talos_rt_static_nba_root &root =
        context->nativeScheduleNBARoots[index];
    GeneratedNBAStorage generated(root.generated_accumulator,
                                  context->twoState());
    totalStages += context->nativeScheduleGeneratedNBAStageCounts[index];
    uint64_t offset = context->nativeScheduleGeneratedNBAOffsets[index];
    markGeneratedNBA256UnknownUnlocked(context, generated, offset);
    if ((offset & 7) == 0)
      changed |= commitGeneratedNBA256ByteAlignedAVX2(
          generated, plan->state_value, plan->state_unknown, offset / 8);
    else if ((plan->state_bit_count + 7) / 8 -
                 static_cast<size_t>(offset / 64) * sizeof(uint64_t) >=
             5 * sizeof(uint64_t))
      changed |= commitGeneratedNBA256ShiftedAVX2(generated, plan->state_value,
                                                  plan->state_unknown, offset);
    else
      changed |= commitStaticNBA256AVX2(
          generated.value, generated.unknown, generated.write_mask, nullptr,
          nullptr, nullptr, offset, plan->state_bit_count, plan->state_value,
          plan->state_unknown, nullptr, nullptr, false, false, false);
    // The batch writes the generated planes only.
    markNativeRangeBitsUnlocked(context, offset, root.bit_width);
    if (talos_rt_status status = syncBoundNativeStateFromScheduleUnlocked(
            context, offset, root.bit_width);
        status != TALOS_RT_OK)
      return status;
    generated.write_mask[0] = 0;
    generated.write_mask[1] = 0;
    generated.write_mask[2] = 0;
    generated.write_mask[3] = 0;
    generated.valid = 0;
  }
  context->nextSchedulerSequence += rootCount;
  context->signalDiagnostics.aotNBAStages += totalStages;
  context->signalDiagnostics.aotNBACommits += rootCount;
  handled = true;
  return TALOS_RT_OK;
}
#endif

/// Commits a root of which the caller knows that updates are pending.
static inline __attribute__((always_inline)) talos_rt_status
commitPendingNBARootUnlocked(talos_rt_context *context, uint32_t root,
                             uint32_t barrierRegion, bool &changed,
                             bool trustedStaticFanout) {
  bool generatedHandled = false;
  if (talos_rt_status status = tryCommitGeneratedNBAScalarUnlocked(
          context, root, barrierRegion, changed, generatedHandled,
          trustedStaticFanout);
      status != TALOS_RT_OK)
    return status;
  if (generatedHandled)
    return TALOS_RT_OK;
  if (talos_rt_status status = tryCommitGeneratedNBA256Unlocked(
          context, root, barrierRegion, changed, generatedHandled);
      status != TALOS_RT_OK)
    return status;
  if (generatedHandled)
    return TALOS_RT_OK;
  return commitStaticNBARootUnlocked(context, root, barrierRegion, changed,
                                     false);
}

/// The same with --debug-check-wakeups: a design task that the commit should
/// have woken and has not is an error.
static __attribute__((noinline, cold)) talos_rt_status
commitCheckedNBARootUnlocked(talos_rt_context *context, uint32_t root,
                             uint32_t barrierRegion, bool &changed,
                             bool trustedStaticFanout) {
  WakeupCheckCommit check(context, root, barrierRegion);
  talos_rt_status status = commitPendingNBARootUnlocked(
      context, root, barrierRegion, changed, trustedStaticFanout);
  if (status == TALOS_RT_OK && !check.finish())
    return context->schedulerStatus;
  return status;
}

template <bool Checked>
static inline __attribute__((always_inline)) talos_rt_status
commitRootRange(talos_rt_context *context, uint32_t rootCount,
                uint32_t barrierRegion, bool &changed) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  bool indexed = plan && plan->nba_dirty_roots && plan->nba_dirty_summary &&
                 rootCount <= plan->nba_root_count;
  bool trustedStaticFanout =
      activeNativeAOTContext == context && canUseStaticAOTFanout(context);
#if defined(__x86_64__) || defined(_M_X64)
  if (!indexed) {
    bool batchHandled = false;
    if (talos_rt_status status = tryCommitGeneratedNBA256BatchUnlocked(
            context, rootCount, barrierRegion, changed, batchHandled);
        status != TALOS_RT_OK || batchHandled)
      return status;
  }
#endif
  auto commitRoot = [&](uint32_t root) -> talos_rt_status {
    // A generated callback may already have consumed the root while leaving
    // its dirty bit for this canonical index owner to clear. Avoid descending
    // through all three commit variants merely to rediscover that neither
    // accumulator has pending state.
    if (root >= context->nativeScheduleNBARootCount ||
        root >= context->staticNBAAccumulators.size())
      return TALOS_RT_INVALID_DESIGN;
    const talos_rt_static_nba_root &rootPlan =
        context->nativeScheduleNBARoots[root];
    bool generatedPending =
        hasGeneratedNBASlots(rootPlan) ||
        (rootPlan.generated_accumulator &&
         hasGeneratedNBAStages(GeneratedNBAStorage(
             rootPlan.generated_accumulator, context->twoState())));
    bool accumulatorPending = context->staticNBAAccumulators[root].valid;
    if (!generatedPending && !accumulatorPending)
      return TALOS_RT_OK;
    if constexpr (Checked)
      return commitCheckedNBARootUnlocked(context, root, barrierRegion, changed,
                                          trustedStaticFanout);
    return commitPendingNBARootUnlocked(context, root, barrierRegion, changed,
                                        trustedStaticFanout);
  };
  if (!indexed) {
    for (uint32_t root = 0; root != rootCount; ++root)
      if (talos_rt_status status = commitRoot(root); status != TALOS_RT_OK)
        return status;
    return TALOS_RT_OK;
  }

  // Traverse the compiler-owned bitmap like a tiny ordered radix index. The
  // summary level skips empty 64-root leaf pages; roots within a page retain
  // compute-graph order. A root stays indexed when it targets a later event
  // region and is removed only after all of its pending forms are consumed.
  for (uint32_t summaryIndex = 0;
       summaryIndex != plan->nba_dirty_summary_word_count; ++summaryIndex) {
    uint64_t summary = plan->nba_dirty_summary[summaryIndex];
    while (summary != 0) {
      uint32_t summaryBit = static_cast<uint32_t>(__builtin_ctzll(summary));
      uint32_t leafIndex = summaryIndex * 64 + summaryBit;
      if (leafIndex >= plan->nba_dirty_word_count)
        break;
      uint64_t roots = plan->nba_dirty_roots[leafIndex];
      while (roots != 0) {
        uint32_t rootBit = static_cast<uint32_t>(__builtin_ctzll(roots));
        uint32_t root = leafIndex * 64 + rootBit;
        if (root >= rootCount)
          break;
        if (talos_rt_status status = commitRoot(root); status != TALOS_RT_OK)
          return status;
        const talos_rt_static_nba_root &rootPlan =
            context->nativeScheduleNBARoots[root];
        bool generatedPending =
            hasGeneratedNBASlots(rootPlan) ||
            (rootPlan.generated_accumulator &&
             hasGeneratedNBAStages(GeneratedNBAStorage(
                 rootPlan.generated_accumulator, context->twoState())));
        bool accumulatorPending =
            root < context->staticNBAAccumulators.size() &&
            context->staticNBAAccumulators[root].valid;
        uint64_t rootMask = uint64_t{1} << rootBit;
        if (!generatedPending && !accumulatorPending)
          plan->nba_dirty_roots[leafIndex] &= ~rootMask;
        roots &= roots - 1;
      }
      uint64_t leafMask = uint64_t{1} << summaryBit;
      if (plan->nba_dirty_roots[leafIndex] == 0)
        plan->nba_dirty_summary[summaryIndex] &= ~leafMask;
      summary &= summary - 1;
    }
  }
  return TALOS_RT_OK;
}

static __attribute__((noinline, cold)) talos_rt_status
commitCheckedRootRange(talos_rt_context *context, uint32_t rootCount,
                       uint32_t barrierRegion, bool &changed) {
  return commitRootRange<true>(context, rootCount, barrierRegion, changed);
}

talos_rt_status commitStaticNBARootRangeUnlocked(talos_rt_context *context,
                                                 uint32_t rootCount,
                                                 uint32_t barrierRegion,
                                                 bool &changed) {
  if (context->wakeupCheck) [[unlikely]]
    return commitCheckedRootRange(context, rootCount, barrierRegion, changed);
  return commitRootRange<false>(context, rootCount, barrierRegion, changed);
}

talos_rt_status commitStaticNBAAccumulatorsUnlocked(talos_rt_context *context,
                                                    uint32_t barrierRegion,
                                                    bool &changed) {
  if (!context->nativeSchedulePlan)
    return TALOS_RT_OK;
  talos_rt_status status = TALOS_RT_OK;
  bool orderedPending = context->nativeSchedulePlan->nba_ordered_count &&
                        *context->nativeSchedulePlan->nba_ordered_count != 0 &&
                        barrierRegion == TALOS_RT_REGION_NBA;
  // A compiled barrier publishes through its Tier-1 state/fanout contract.
  // After whole-plan fallback, native fragments can still stage generated
  // accumulators, but their commits must use canonical runtime publication.
  // Re-entering the compiled barrier here can clear the dirty index without
  // consuming an accumulator and leave the fine scheduler spinning forever.
  if (context->nativeSchedulePlan->nba_commit &&
      (!context->nativeScheduleDeoptimized ||
       (context->nativeSchedulePlan->nba_ordered_count &&
        *context->nativeSchedulePlan->nba_ordered_count != 0))) {
    uint32_t callbackChanged = changed ? 1u : 0u;
    NativeWriterScope writer(context, NativeWriter::NBACommit);
    status = context->nativeSchedulePlan->nba_commit(
        context->nativeSchedulePlan->mutable_state, context, barrierRegion,
        &callbackChanged);
    changed = callbackChanged != 0;
  } else {
    status = commitStaticNBARootRangeUnlocked(
        context, static_cast<uint32_t>(context->staticNBAAccumulators.size()),
        barrierRegion, changed);
  }
  if (status == TALOS_RT_OK)
    refreshStaticNBAAccumulatorsPending(context);
  // Generated queue publication sets owner bits directly. Re-enter Active
  // after the barrier before advancing time or running testbench observers
  // (LRM 4.5), just as canonical static fanout does for fixed slots.
  if (status == TALOS_RT_OK && orderedPending &&
      !context->nativeScheduleDeoptimized &&
      (context->nativeSchedulePlan->flags &
       TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    context->nativeScheduleClockIngressPending = true;
  return status;
}

static const NativeStaticState *
orderedNBAState(const talos_rt_context *context,
                const talos_rt_static_nba_root &root) {
  const auto *plan = context->nativeSchedulePlan;
  const auto *state = findNativeStaticState(context, root.static_state);
  if (!state || state->bitWidth != root.bit_width ||
      state->bitOffset > plan->state_bit_count ||
      root.bit_width > plan->state_bit_count - state->bitOffset)
    return nullptr;
  return state;
}

template <typename Capture>
static talos_rt_status
commitOrderedNBAWord(talos_rt_context *context, uint32_t staticState,
                     const NativeStaticState &state, int64_t offset,
                     uint64_t width, uint64_t value, uint64_t unknown,
                     Capture capture) {
  const auto *plan = context->nativeSchedulePlan;
  if (offset <= -int64_t(width) ||
      (offset >= 0 && uint64_t(offset) >= state.bitWidth))
    return TALOS_RT_OK;
  uint64_t source = offset < 0 ? uint64_t(-offset) : 0;
  uint64_t destination = offset < 0 ? 0 : uint64_t(offset);
  width = std::min(width - source, state.bitWidth - destination);
  value >>= source;
  unknown >>= source;
  uint64_t planeBit = state.bitOffset + destination;
  auto overrideMask = [&](const std::vector<uint64_t> &plane) {
    return plane.empty() ? uint64_t{0}
                         : loadPackedBytes(
                               reinterpret_cast<const uint8_t *>(plane.data()),
                               planeBit, width);
  };
  uint64_t mask = packedWidthMask(width) & ~(overrideMask(context->forceMask) |
                                             overrideMask(context->assignMask));
  uint64_t oldValue = loadPackedBytes(plan->state_value, planeBit, width);
  uint64_t oldUnknown = loadPackedBytes(plan->state_unknown, planeBit, width);
  uint64_t newValue = (oldValue & ~mask) | (value & mask);
  uint64_t newUnknown = (oldUnknown & ~mask) | (unknown & mask);
  bool changed = oldValue != newValue || oldUnknown != newUnknown;
  bool boundMirror = nativeImageMatchesNBAPlan(context, plan);
  // On the shared read image a value-only transition cannot invalidate any
  // X/Z proof (6.11.2). Store directly at this FIFO position, then publish
  // with the same old/new values as every other ordered update (4.6(b)).
  bool valueOnly =
      oldUnknown == newUnknown && boundMirror && context->execution &&
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS) &&
      context->stateValue.shared() &&
      reinterpret_cast<const uint8_t *>(context->stateValue.data()) ==
          plan->state_value &&
      reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) ==
          plan->state_unknown &&
      (!context->nativeUnknownSummary ||
       context->nativeUnknownSummary->plane == plan->state_unknown);
  if (valueOnly) {
    if (changed)
      storePackedBytes(plan->state_value, planeBit, width, newValue);
  } else {
    if (context->execution &&
        context->execution->state_bit_count == plan->state_bit_count) {
      auto *canonicalValue =
          reinterpret_cast<uint8_t *>(context->stateValue.data());
      auto *canonicalUnknown =
          reinterpret_cast<uint8_t *>(context->stateUnknown.data());
      if (canonicalValue != plan->state_value)
        storePackedBytes(canonicalValue, planeBit, width, newValue);
      if (canonicalUnknown != plan->state_unknown)
        storePackedBytes(canonicalUnknown, planeBit, width, newUnknown);
    }
    if ((changed || !boundMirror) &&
        !storeNativeScheduleStateUnlocked(context, planeBit, width, newValue,
                                          newUnknown, oldUnknown))
      return TALOS_RT_LAYOUT_MISMATCH;
  }
  ++context->signalDiagnostics.aotNBAStages;
  ++context->signalDiagnostics.aotNBACommits;
  capture(staticState, destination, width, oldValue, oldUnknown, newValue,
          newUnknown);
  return context->schedulerStatus;
}

extern "C" talos_rt_status talos_rt_v1_static_nba_commit_ordered(
    talos_rt_context *context, uint32_t rootIndex, int64_t offset,
    uint64_t width, uint64_t value, uint64_t unknown) {
  if (!context || !context->nativeSchedulePlan || width == 0 || width > 64 ||
      rootIndex >= context->nativeScheduleNBARootCount)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto &root = context->nativeScheduleNBARoots[rootIndex];
  const auto *state = orderedNBAState(context, root);
  if (!state)
    return TALOS_RT_LAYOUT_MISMATCH;
  return commitOrderedNBAWord(
      context, root.static_state, *state, offset, width, value, unknown,
      [&](uint32_t state, uint64_t low, uint64_t bits, uint64_t oldV,
          uint64_t oldU, uint64_t newV, uint64_t newU) {
        if (oldV != newV || oldU != newU)
          talos_rt_v1_scheduler_static_transition(context, state, low, bits,
                                                  oldV, oldU, newV, newU);
      });
}

// At this FIFO position all preceding updates have committed. A packet with
// identical value and X/Z planes cannot produce an edge (4.6(b), 9.4.2).
// Only the shared image can be compared once for the entire assignment.
static bool sharedOrderedPacketImage(const talos_rt_context *context,
                                     const talos_rt_native_schedule_plan *plan,
                                     uint64_t bit) {
  return bit % 8 == 0 && context->execution &&
         context->execution->state_bit_count == plan->state_bit_count &&
         nativeImageMatchesNBAPlan(context, plan) &&
         context->stateValue.shared() &&
         (context->stateUnknown.shared() ||
          (context->twoState() && !plan->state_unknown)) &&
         !context->powerNBAs && !context->overridesActive() &&
         reinterpret_cast<const uint8_t *>(context->stateValue.data()) ==
             plan->state_value &&
         reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) ==
             plan->state_unknown;
}

// The captured shadow becomes CURRENT only in NBA. A change-only receiver
// is sensitive to both planes and to an intermediate round trip. A writable
// observer or a knownness transition uses the ordinary per-root commit.
static std::optional<talos_rt_status>
commitWholeChangeBank(talos_rt_context *context, uint32_t index,
                      const talos_rt_generated_nba_slot &bank, bool &changed) {
  const auto *plan = context->nativeSchedulePlan;
  const auto &root = context->nativeScheduleNBARoots[index];
  const auto *state = orderedNBAState(context, root);
  uint64_t handle = talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                                  root.static_state, 0);
  if (!state || *bank.valid > TALOS_RT_NBA_WHOLE_COMPARED ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      context->nativeScheduleDeoptimized ||
      context->nativeScheduleExternalWritePending ||
      !sharedOrderedPacketImage(context, plan, state->bitOffset) ||
      root.static_state >=
          context->nativeScheduleStaticStateFanoutEdges.size() ||
      (context->nativeScheduleStaticStateFanoutEdges[root.static_state] &
       ~(1U << TALOS_RT_WAIT_EDGE_CHANGE)) ||
      !talos_rt_transition_unconsumed_unlocked(context, handle) ||
      !canUseStaticAOTFanout(context))
    return std::nullopt;
  auto &delta = context->staticNBAAccumulators[index].changed;
  size_t words = (state->bitWidth + 63) / 64;
  if (delta.size() != words)
    return TALOS_RT_LAYOUT_MISMATCH;
  uint8_t *values = plan->state_value + state->bitOffset / 8;
  uint8_t *unknowns = plan->state_unknown
                          ? plan->state_unknown + state->bitOffset / 8
                          : nullptr;
  size_t whole = state->bitWidth / 64;
  unsigned tail = state->bitWidth % 64;
  uint64_t tailMask = tail ? packedWidthMask(tail) : 0;
  // Unchanged X/Z lanes retain every promotion certificate. The general
  // path also handles a nonzero unknown payload in a two-state image.
  if (unknowns && bank.unknown) {
    if (std::memcmp(unknowns, bank.unknown, whole * 8) ||
        (tail && loadPackedBytes(unknowns, whole * 64, tail) !=
                     (bank.unknown[whole] & tailMask)))
      return std::nullopt;
  } else if (bank.unknown) {
    uint64_t any = 0;
    for (size_t i = 0; i != whole; ++i)
      any |= bank.unknown[i];
    if (any || (tail && (bank.unknown[whole] & tailMask)))
      return std::nullopt;
  } else if (unknowns) {
    return std::nullopt;
  }
  const uint64_t *mask = bank.transition;
  bool captured = *bank.valid == TALOS_RT_NBA_WHOLE_COMPARED;
  if (!captured) {
    for (size_t w = 0; w < whole; ++w)
      delta[w] = packedLittleEndian(loadPackedWord<uint64_t>(values + w * 8) ^
                                    bank.value[w]);
    if (tail)
      delta[whole] = packedLittleEndian(
          (loadPackedBytes(values, whole * 64, tail) ^ bank.value[whole]) &
          tailMask);
    if (*bank.valid == TALOS_RT_NBA_WHOLE_REWRITTEN)
      for (size_t w = 0; w < words; ++w)
        delta[w] |=
            packedLittleEndian(bank.transition[w] &
                               ((tail && w == whole) ? tailMask : UINT64_MAX));
    mask = delta.data();
  }
  size_t first = 0, end = words;
  while (first < end && !mask[first])
    ++first;
  if (first != end) {
    while (!mask[end - 1])
      --end;
    size_t fullEnd = std::min(end, whole);
    if (fullEnd > first)
      std::memcpy(values + first * 8, bank.value + first,
                  (fullEnd - first) * 8);
    if (end > whole)
      storePackedBytes(values, whole * 64, tail, bank.value[whole]);
    changed = true;
    uint64_t low = first * 64;
    uint64_t bits = std::min<uint64_t>(end * 64, state->bitWidth) - low;
    const uint8_t *changes = reinterpret_cast<const uint8_t *>(mask + first);
    if (!publishWholeNBAChangeUnlocked(context, root.static_state, low, bits,
                                       changes))
      return TALOS_RT_INVALID_LIFECYCLE;
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
  }
  if (context->signalDiagnosticsEnabled) {
    ++context->wholeChangeBankCommits;
    context->wholeChangeBankRewrites +=
        *bank.valid == TALOS_RT_NBA_WHOLE_REWRITTEN;
  }
  *bank.valid = 0;
  context->signalDiagnostics.aotNBAStages += words;
  context->signalDiagnostics.aotNBACommits += words;
  return context->schedulerStatus;
}

// Both packet formats carry native i64 words. Consume a complete captured
// assignment before delivering its change to any observer (1800-2023 9.4.2).
struct OrderedNBAPlanes {
  const uint8_t *values;
  const uint8_t *unknowns;
  size_t stride;

  uint64_t word(const uint8_t *base, size_t i) const {
    uint64_t result;
    std::memcpy(&result, base + i * stride, sizeof(result));
    return result;
  }
  uint64_t value(size_t i) const { return word(values, i); }
  uint64_t unknown(size_t i) const { return word(unknowns, i); }
};

static bool unchangedOrderedPacket(const talos_rt_native_schedule_plan *plan,
                                   uint64_t bit, uint64_t width,
                                   const OrderedNBAPlanes &planes) {
  const uint8_t *values = plan->state_value + bit / 8;
  const uint8_t *unknowns =
      plan->state_unknown ? plan->state_unknown + bit / 8 : nullptr;
  uint64_t words = width / 64;
  for (uint64_t i = 0; i < words; ++i) {
    uint64_t x = unknowns ? loadPackedWord<uint64_t>(unknowns + i * 8) : 0;
    if (planes.value(i) != loadPackedWord<uint64_t>(values + i * 8) ||
        planes.unknown(i) != x)
      return false;
  }
  unsigned tail = width % 64;
  if (!tail)
    return true;
  uint64_t mask = packedWidthMask(tail);
  return (planes.value(words) & mask) ==
             loadPackedBytes(values, words * 64, tail) &&
         (planes.unknown(words) & mask) ==
             loadPackedBytes(unknowns, words * 64, tail);
}

// A changed packed assignment publishes once at its NBA position. When the
// images coincide and nobody samples the source synchronously, only the edge
// masks have to survive until publication. Changed knownness still uses the
// normal promotion and observer bookkeeping (1800-2023 4.6(b), 9.4.2, 10.4.2).
static std::optional<talos_rt_status>
commitQuietOrderedPacket(talos_rt_context *context,
                         const talos_rt_native_schedule_plan *plan,
                         uint64_t handle, uint64_t absolute, uint64_t width,
                         const OrderedNBAPlanes &planes) {
  if (activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      context->schedulerStatus != TALOS_RT_OK ||
      context->activeLogicalProcessToken || context->schedulerCohortEnabled ||
      !talos_rt_transition_unconsumed_unlocked(context, handle) ||
      !canUseStaticAOTFanout(context))
    return std::nullopt;
  size_t words = (width + 63) / 64;
  std::array<uint64_t, 3 * 32> local;
  std::vector<uint64_t> overflow;
  if (3 * words > local.size())
    overflow.resize(3 * words);
  uint64_t *change = overflow.empty() ? local.data() : overflow.data();
  uint64_t *rise = change + words, *fall = rise + words;
  uint8_t *values = plan->state_value + absolute / 8;
  const uint8_t *unknowns =
      plan->state_unknown ? plan->state_unknown + absolute / 8 : nullptr;
  for (size_t i = 0; i < words; ++i) {
    uint64_t low = i * 64, n = std::min<uint64_t>(64, width - low);
    uint64_t mask = packedWidthMask(n);
    auto load = [&](const uint8_t *plane) {
      return n == 64 ? loadPackedWord<uint64_t>(plane + i * 8)
                     : loadPackedBytes(plane, low, n);
    };
    uint64_t unknown = unknowns ? load(unknowns) : 0;
    if (unknown != (planes.unknown(i) & mask))
      return std::nullopt;
    uint64_t old = load(values);
    uint64_t delta = old ^ (planes.value(i) & mask);
    change[i] = packedLittleEndian(delta);
    rise[i] = packedLittleEndian(delta & ~unknown & ~old);
    fall[i] = packedLittleEndian(delta & ~unknown & old);
  }
  // The caller already excluded an identical image. Check every word before
  // altering the first, then write only the differing lanes.
  for (size_t i = 0; i < words; ++i) {
    if (!change[i])
      continue;
    uint64_t low = i * 64, n = std::min<uint64_t>(64, width - low);
    if (n == 64)
      storePackedWord(values + i * 8, planes.value(i));
    else
      storePackedBytes(values, low, n, planes.value(i));
  }
  auto bytes = [](const uint64_t *word) {
    return reinterpret_cast<const uint8_t *>(word);
  };
  if (publishStaticAOTSignalTransitionUnlocked(context, handle, width,
                                               bytes(change), bytes(rise),
                                               bytes(fall), nullptr)) {
    uint32_t staticState = 0;
    int64_t offset = 0;
    if (context->wakeupCheck && decodeNativeStatic(handle, staticState, offset))
        [[unlikely]]
      talos_rt_check_rows_suffice_unlocked(context, staticState);
  } else if (!talos_rt_publish_signal_transition_batch_unlocked(
                 context, handle, width, bytes(change), bytes(rise),
                 bytes(fall), 0, nullptr)) {
    return context->schedulerStatus;
  }
  if (++context->schedulerEpoch == 0)
    context->schedulerEpoch = 1;
  context->signalDiagnostics.aotNBAStages += words;
  context->signalDiagnostics.aotNBACommits += words;
  if (context->signalDiagnosticsEnabled)
    ++context->orderedSharedPackets;
  return context->schedulerStatus;
}

extern "C" talos_rt_status talos_rt_v1_static_nba_commit_wide_ordered(
    talos_rt_context *context, uint32_t rootIndex, uint64_t width,
    const void *data, uint32_t available) {
  if (!context || !context->nativeSchedulePlan || !data ||
      rootIndex >= context->nativeScheduleNBARootCount || width <= 64 ||
      width > (uint64_t{1} << 15) * 64)
    return TALOS_RT_INVALID_ARGUMENT;
  const uint64_t chunks = (width + 63) / 64;
  if (!available)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *records =
      static_cast<const talos::runtime::EvalNBARecord *>(data);
  const uint64_t first = records[0].site;
  const int64_t offset = static_cast<int64_t>(records[0].offset);
  if (offset > INT64_MAX - int64_t((chunks - 1) * 64))
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *bytes = static_cast<const uint8_t *>(data);
  OrderedNBAPlanes planes;
  if (talos::runtime::isPackedWideNBASite(first)) {
    if (talos::runtime::packedWideNBARecords(chunks) > available)
      return TALOS_RT_INVALID_ARGUMENT;
    planes = {bytes + 16, bytes + 16 + chunks * 8, 8};
  } else {
    if ((first >> 48) != 0x8000 || chunks > available)
      return TALOS_RT_INVALID_ARGUMENT;
    for (uint64_t i = 1; i < chunks; ++i)
      if (records[i].site != (first | (i << 48)) ||
          records[i].offset != uint64_t(offset + int64_t(i * 64)))
        return TALOS_RT_INVALID_ARGUMENT;
    planes = {bytes + 16, bytes + 24, sizeof(*records)};
  }

  const auto &root = context->nativeScheduleNBARoots[rootIndex];
  const auto *state = orderedNBAState(context, root);
  const auto *plan = context->nativeSchedulePlan;
  if (!state || !plan->state_value ||
      (!plan->state_unknown && !context->twoState()))
    return TALOS_RT_LAYOUT_MISMATCH;
  if (offset <= -int64_t(width) ||
      (offset >= 0 && uint64_t(offset) >= root.bit_width))
    return TALOS_RT_OK;
  uint64_t low = offset < 0 ? 0 : uint64_t(offset);
  uint64_t bits = std::min(width - (offset < 0 ? uint64_t(-offset) : 0),
                           root.bit_width - low);
  uint64_t absolute = state->bitOffset + low;
  uint64_t handle = talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                                  root.static_state, low);
  if (handle == UINT64_MAX)
    return TALOS_RT_INVALID_HANDLE;
  // Check the mirror for the complete update before altering its first word.
  if ((context->nativeStateValue || context->nativeStateUnknown ||
       context->nativeStateBitCount) &&
      (!context->nativeStateValue ||
       (!context->nativeStateUnknown && !context->twoState()) ||
       absolute > context->nativeStateBitCount ||
       bits > context->nativeStateBitCount - absolute))
    return TALOS_RT_LAYOUT_MISMATCH;
  bool shared =
      bits == width && sharedOrderedPacketImage(context, plan, absolute);
  if (shared && unchangedOrderedPacket(plan, absolute, width, planes)) {
    context->signalDiagnostics.aotNBAStages += chunks;
    context->signalDiagnostics.aotNBACommits += chunks;
    return context->schedulerStatus;
  }
  TALOS_RT_TRY {
    if (shared)
      if (auto status = commitQuietOrderedPacket(context, plan, handle,
                                                 absolute, width, planes))
        return *status;
    const size_t words = (bits + 63) / 64;
    std::array<uint64_t, 4 * 4> local{};
    std::vector<uint64_t> overflow;
    if (4 * words > local.size())
      overflow.resize(4 * words);
    uint64_t *oldV = overflow.empty() ? local.data() : overflow.data();
    uint64_t *oldU = oldV + words, *newV = oldU + words, *newU = newV + words;
    bool changed = false;
    for (uint64_t i = 0; i < chunks; ++i) {
      auto status = commitOrderedNBAWord(
          context, root.static_state, *state, offset + int64_t(i * 64),
          std::min<uint64_t>(64, width - i * 64), planes.value(i),
          planes.unknown(i),
          [&](uint32_t, uint64_t dest, uint64_t span, uint64_t before,
              uint64_t beforeX, uint64_t after, uint64_t afterX) {
            changed |= before != after || beforeX != afterX;
            uint64_t bit = dest - low;
            if (bit % 64 == 0) {
              oldV[bit / 64] = before;
              oldU[bit / 64] = beforeX;
              newV[bit / 64] = after;
              newU[bit / 64] = afterX;
            } else {
              storePackedBits(oldV, bit, span, before);
              storePackedBits(oldU, bit, span, beforeX);
              storePackedBits(newV, bit, span, after);
              storePackedBits(newU, bit, span, afterX);
            }
          });
      if (status != TALOS_RT_OK)
        return status;
    }
    // 1800-2023 4.6(b), 9.4.2, 10.4.2: observers of a packed assignment
    // sample its complete new value at this FIFO position. A callback may
    // re-enter the scheduler or grow the queue; all record reads are done.
    if (changed)
      talos_rt_v1_scheduler_signal_transition(
          context, handle, bits, reinterpret_cast<const uint8_t *>(oldV),
          reinterpret_cast<const uint8_t *>(oldU),
          reinterpret_cast<const uint8_t *>(newV),
          reinterpret_cast<const uint8_t *>(newU));
    return context->schedulerStatus;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_static_nba_commit_root(talos_rt_context *context,
                                   uint32_t rootIndex, uint32_t barrierRegion,
                                   uint32_t *outChanged) {
  if (!context || !outChanged || !context->nativeSchedulePlan)
    return TALOS_RT_INVALID_ARGUMENT;
  bool changed = *outChanged != 0;
  talos_rt_status status =
      commitStaticNBARootUnlocked(context, rootIndex, barrierRegion, changed);
  *outChanged = changed ? 1u : 0u;
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_static_nba_commit_roots(talos_rt_context *context,
                                    uint32_t rootCount, uint32_t barrierRegion,
                                    uint32_t *outChanged) {
  if (!context || !outChanged ||
      rootCount > context->staticNBAAccumulators.size() ||
      rootCount > context->nativeScheduleNBARootCount)
    return TALOS_RT_INVALID_ARGUMENT;
  bool changed = *outChanged != 0;
  talos_rt_status status = commitStaticNBARootRangeUnlocked(
      context, rootCount, barrierRegion, changed);
  *outChanged = changed ? 1u : 0u;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_static_nba_commit_batch(
    talos_rt_context *context, const uint32_t *roots, uint32_t count,
    uint32_t barrierRegion, uint32_t *outChanged) {
  if (!context || !outChanged || (count && !roots))
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *plan = context->nativeSchedulePlan;
  // A failed guard consumes nothing. The canonical barrier immediately after
  // this region retains force, external observation and mixed-tier semantics.
  if (!plan || barrierRegion != TALOS_RT_REGION_NBA ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      !canUseStaticAOTFanout(context) ||
      !nativeAOTTransientBoundaryClean(context) ||
      !nativeStaticSpecializationEnvironmentClean(context) ||
      !context->stateValue.shared() || !context->stateUnknown.shared() ||
      reinterpret_cast<uint8_t *>(context->stateValue.data()) !=
          plan->state_value ||
      reinterpret_cast<uint8_t *>(context->stateUnknown.data()) !=
          plan->state_unknown ||
      !plan->nba_dirty_roots || !plan->nba_dirty_summary)
    return TALOS_RT_OK;
  ++context->signalDiagnostics.aotNBABatches;
  const bool sharedNative = nativeImageMatchesNBAPlan(context, plan);
  for (uint32_t i = 0; i != count; ++i) {
    uint32_t index = roots[i];
    if ((i && index <= roots[i - 1]) ||
        index >= context->nativeScheduleNBARootCount ||
        index >= context->staticNBAAccumulators.size() ||
        index >= context->staticNBASlowRoots.size() ||
        index >= context->nativeScheduleGeneratedNBAOffsets.size() ||
        index / 64 >= plan->nba_dirty_word_count ||
        index / 4096 >= plan->nba_dirty_summary_word_count)
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t dirtyMask = uint64_t{1} << (index % 64);
    if (!(plan->nba_dirty_roots[index / 64] & dirtyMask))
      continue;
    const auto &root = context->nativeScheduleNBARoots[index];
    GeneratedNBAStorage staged(root.generated_accumulator, context->twoState());
    if (!staged || !staged->valid || staged->exec_region != barrierRegion ||
        context->staticNBAAccumulators[index].valid ||
        context->staticNBASlowRoots[index] || hasGeneratedNBASlots(root) ||
        // Only the general commit reaches an event in an index of its own.
        (index < context->staticNBARootHasFanout.size() &&
         (context->staticNBARootHasFanout[index] & kEventIndexedNBARoot)) ||
        !root.bit_width || root.bit_width > 64)
      continue;
    uint64_t offset = context->nativeScheduleGeneratedNBAOffsets[index];
    if (offset > plan->state_bit_count ||
        root.bit_width > plan->state_bit_count - offset)
      return TALOS_RT_LAYOUT_MISMATCH;
    // A private root can have generated change consumers, but no runtime or
    // edge consumer. Validate the executable fanout before changing storage.
    // The dense range index ends at the last state with a consumer. A later
    // certified root has empty fanout, rather than an unknown observer.
    auto [first, last] =
        root.static_state < context->nativeScheduleFanoutRanges.size()
            ? context->nativeScheduleFanoutRanges[root.static_state]
            : std::pair<uint64_t, uint64_t>{0, 0};
    if (first > last || last > context->nativeScheduleFanoutEntryCount)
      return TALOS_RT_INVALID_DESIGN;
    bool direct = true;
    for (uint64_t f = first; f != last; ++f) {
      const auto &entry = context->nativeScheduleFanoutEntries[f];
      if ((entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK) !=
              TALOS_RT_FANOUT_DIRECT ||
          entry.edge != TALOS_RT_WAIT_EDGE_CHANGE ||
          entry.kernel >= plan->clock_kernel_count ||
          !plan->clock_kernels[entry.kernel].ingress_mask ||
          entry.merged_bit / 64 >=
              plan->clock_kernels[entry.kernel].ingress_word_count) {
        direct = false;
        break;
      }
    }
    if (!direct)
      continue;
    uint64_t mask = staged->write_mask[0] & packedWidthMask(root.bit_width);
    uint64_t oldValue =
        loadPackedBytes(plan->state_value, offset, root.bit_width);
    uint64_t oldUnknown =
        loadPackedBytes(plan->state_unknown, offset, root.bit_width);
    uint64_t value = (oldValue & ~mask) | (staged->value[0] & mask);
    uint64_t unknown = (oldUnknown & ~mask) | (staged->unknown[0] & mask);
    uint64_t changed = (oldValue ^ value) | (oldUnknown ^ unknown) |
                       (staged->transient[0] & mask);
    // This also invalidates/recovers destination knownness certificates on
    // actual X/Z changes and synchronizes any separately bound native mirror.
    // LRM 4.3: an unchanged shared image needs no physical store or knownness
    // recheck. Still consume this NBA and deliver any transient change below.
    if ((!sharedNative || oldValue != value || oldUnknown != unknown) &&
        !storeNativeScheduleStateUnlocked(context, offset, root.bit_width,
                                          value, unknown, oldUnknown))
      return TALOS_RT_LAYOUT_MISMATCH;
    staged->write_mask[0] = 0;
    staged->transient[0] = 0;
    staged->valid = 0;
    plan->nba_dirty_roots[index / 64] &= ~dirtyMask;
    if (!plan->nba_dirty_roots[index / 64])
      plan->nba_dirty_summary[index / 4096] &=
          ~(uint64_t{1} << ((index / 64) % 64));
    ++context->signalDiagnostics.aotNBAStages;
    ++context->signalDiagnostics.aotNBACommits;
    ++context->signalDiagnostics.aotNBAPrivateCommits;
    if (!changed)
      continue;
    *outChanged = 1;
    if (context->wakeupCheck) [[unlikely]]
      talos_rt_check_rows_suffice_unlocked(context, root.static_state);
    for (uint64_t f = first; f != last; ++f) {
      const auto &entry = context->nativeScheduleFanoutEntries[f];
      if (entry.low_bit >= root.bit_width || !entry.bit_width)
        continue;
      uint64_t width =
          std::min(entry.bit_width, root.bit_width - entry.low_bit);
      if (!((changed >> entry.low_bit) & packedWidthMask(width)))
        continue;
      const auto &kernel = plan->clock_kernels[entry.kernel];
      // Already pending consumers need no further leaf/index updates. The
      // region publishes no event history; its proof covers only these bits.
      if (!(kernel.ingress_mask[entry.merged_bit / 64] &
            (uint64_t{1} << (entry.merged_bit % 64))))
        publishClockKernelReady(kernel, entry.merged_bit);
      context->nativeScheduleClockIngressPending = true;
    }
  }
  return context->schedulerStatus;
}

static bool
batchPrecedesCanonicalAccumulator(talos_rt_context *context,
                                  const talos_rt_native_schedule_plan *plan,
                                  uint32_t lastRoot) {
  size_t count = context->staticNBAPendingAccumulatorCount;
  uint32_t pending = context->lastStaticNBAAccumulator;
  if (!count || !context->nativeScheduleNBARoots || context->powerNBAs ||
      talos_rt_vpi_may_observe_updates_unlocked(context) || context->vcdState ||
      context->evcdState)
    return false;

  // The canonical loop visits roots in increasing order. A prefix before
  // the only runtime root already has that order. Otherwise moving a commit
  // past an NBA is equivalent only for distinct variables and when nobody
  // reads between updates (IEEE 1800-2023 4.6(b), 4.9.4, 10.4.2). A clean
  // environment has no condition that is evaluated at a commit, except a
  // disable iff whose complete read set no NBA writes (16.12).
  const bool prefix = count == 1 && pending > lastRoot;
  if (!prefix &&
      (!plan->nba_generated_roots || !hasSharedCalendar(plan) ||
       !context->stateValue.shared() || !context->stateUnknown.shared() ||
       context->generatedNBAsOrdered || context->staticNBASlowRootsPresent ||
       nbaOrderVisibleUnlocked(context) || context->clockingEventOnNBARoot ||
       !nativeStaticSpecializationEnvironmentClean(context) ||
       !nativeAOTTransientBoundaryClean(context)))
    return false;

  // A partial drain may leave a stale link. The chain covers every live
  // root if its length equals the live count and it ends at the sentinel.
  // A cycle or a released root cannot satisfy both tests.
  for (; count; --count) {
    if (pending >= plan->nba_root_count ||
        pending >= context->nativeScheduleNBARootCount ||
        pending >= context->staticNBAAccumulators.size())
      return false;
    const auto &accumulator = context->staticNBAAccumulators[pending];
    if (!accumulator.valid ||
        (!prefix && (accumulator.execRegion != TALOS_RT_REGION_NBA ||
                     plan->nba_generated_roots[pending])))
      return false;
    uint64_t handle = talos_rt_stable_handle_encode(
        TALOS_RT_STABLE_HANDLE_STATIC,
        context->nativeScheduleNBARoots[pending].static_state, 0);
    if (!talos_rt_transition_unconsumed_unlocked(context, handle))
      return false;
    pending = accumulator.previousPending;
  }
  return prefix || pending == UINT32_MAX;
}

static uint32_t staticNBABatchGuard(talos_rt_context *context,
                                    const talos_rt_native_schedule_plan *plan,
                                    uint32_t barrierRegion, uint32_t lastRoot) {
  if (!context || !plan || plan != context->nativeSchedulePlan ||
      barrierRegion != TALOS_RT_REGION_NBA ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      context->schedulerStatus != TALOS_RT_OK ||
      (context->staticNBAAccumulatorsPending &&
       !batchPrecedesCanonicalAccumulator(context, plan, lastRoot)) ||
      context->staticNBASlowRootsPresent || !canUseStaticAOTFanout(context) ||
      !nativeAOTTransientBoundaryClean(context) ||
      !nativeStaticSpecializationEnvironmentClean(context) ||
      !context->stateValue.shared() || !context->stateUnknown.shared() ||
      reinterpret_cast<uint8_t *>(context->stateValue.data()) !=
          plan->state_value ||
      reinterpret_cast<uint8_t *>(context->stateUnknown.data()) !=
          plan->state_unknown ||
      !plan->nba_dirty_roots || !plan->nba_dirty_summary)
    return 0;
  // A detached native mirror requires the canonical store's synchronization.
  return (!context->nativeStateValue && !context->nativeStateUnknown &&
          !context->nativeStateBitCount) ||
         (context->nativeStateValue == plan->state_value &&
          context->nativeStateUnknown == plan->state_unknown &&
          context->nativeStateBitCount == plan->state_bit_count);
}

extern "C" uint32_t
talos_rt_v1_static_nba_batch_guard(talos_rt_context *context,
                                   const talos_rt_native_schedule_plan *plan,
                                   uint32_t barrierRegion) {
  return staticNBABatchGuard(context, plan, barrierRegion, UINT32_MAX);
}

static bool barrierObserversQuiet(talos_rt_context *context) {
  // A compiler-certified plain change consumer runs in the next Active
  // iteration. Before moving its root's capture into this group, exclude
  // consumers that can sample another root at publication time (4.5,
  // 9.4.2.3). The common guard validates overrides, shared planes and the
  // complete read set of any asynchronous assertion disable predicates.
  return context && !context->saif && !context->coverage &&
         !context->vcdState && !context->evcdState &&
         !context->clockOccurrences && !context->exactEvents &&
         !context->observerDepth && !context->observerForcesCanonicalPlane &&
         context->signalValueSnapshots.empty() &&
         context->pendingNativeComputedWaiters.empty() &&
         context->pendingDesignComputedWaiters.empty();
}

extern "C" uint32_t
talos_rt_v1_static_nba_barrier_guard(talos_rt_context *context,
                                     const talos_rt_native_schedule_plan *plan,
                                     uint32_t barrierRegion) {
  return barrierObserversQuiet(context) &&
         staticNBABatchGuard(context, plan, barrierRegion, UINT32_MAX);
}

extern "C" uint32_t talos_rt_v1_static_nba_prefix_guard(
    talos_rt_context *context, const talos_rt_native_schedule_plan *plan,
    uint32_t barrierRegion, uint32_t lastRoot, uint32_t barrierLocal) {
  return context && plan && context->nativeSchedulePlan == plan &&
         lastRoot < plan->nba_root_count &&
         (!barrierLocal || barrierObserversQuiet(context)) &&
         staticNBABatchGuard(context, plan, barrierRegion, lastRoot);
}

extern "C" void talos_rt_v1_static_nba_batch_knownness(
    talos_rt_context *context, uint64_t offset, uint64_t width,
    uint64_t oldUnknown, uint64_t newUnknown) {
  markNativeUnknownBitsUnlocked(context, offset, width, newUnknown);
  publishNativeKnownnessChangeUnlocked(context->nativeSchedulePlan, offset,
                                       width, oldUnknown, newUnknown);
}

extern "C" uint32_t talos_rt_v1_static_nba_batch_word_guard(
    talos_rt_context *context, const talos_rt_native_schedule_plan *plan,
    uint32_t barrierRegion, uint32_t word, uint64_t roots,
    uint32_t barrierLocal) {
  // Consult only the installed plan under its owning lock. A clean subset
  // has no captures to consume and cannot publish even a transient wake.
  if (!context || lockedNativeAOTContext != context || !plan ||
      context->nativeSchedulePlan != plan ||
      word >= plan->nba_dirty_word_count || !plan->nba_dirty_roots ||
      !(plan->nba_dirty_roots[word] & roots))
    return 0;
  return barrierLocal
             ? talos_rt_v1_static_nba_barrier_guard(context, plan,
                                                    barrierRegion)
             : talos_rt_v1_static_nba_batch_guard(context, plan, barrierRegion);
}

static void finishGeneratedNBABatch(talos_rt_context *context, uint64_t stages,
                                    uint64_t commits, uint32_t ingressPending) {
  ++context->signalDiagnostics.aotNBABatches;
  context->signalDiagnostics.aotNBAStages += stages;
  context->signalDiagnostics.aotNBACommits += commits;
  context->nativeScheduleClockIngressPending |= ingressPending != 0;
}

extern "C" void talos_rt_v1_static_nba_batch_finish(talos_rt_context *context,
                                                    uint64_t stages,
                                                    uint64_t commits,
                                                    uint32_t ingressPending) {
  finishGeneratedNBABatch(context, stages, commits, ingressPending);
  context->signalDiagnostics.aotNBAPrivateCommits += commits;
}

extern "C" void talos_rt_v1_static_nba_barrier_finish(talos_rt_context *context,
                                                      uint64_t stages,
                                                      uint64_t commits,
                                                      uint32_t ingressPending) {
  finishGeneratedNBABatch(context, stages, commits, ingressPending);
  context->signalDiagnostics.aotNBABarrierCommits += commits;
}

extern "C" uint32_t
talos_rt_v1_static_nba_direct_commit_guard(talos_rt_context *context) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context || !context->nativeSchedulePlan)
    return 0;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  return (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP |
                         TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND)) != 0 &&
         canUseStaticAOTFanout(context) &&
         !generatedCommitsHideClockingEvents(context) &&
         !context->nativeScheduleExternalWritePending &&
         !context->nativeScheduleDirtyRootsPresent &&
         (!context->staticNBAAccumulatorsPending ||
          batchPrecedesCanonicalAccumulator(context, plan, UINT32_MAX)) &&
         nativeStaticSpecializationEnvironmentClean(context) &&
         (!plan->specialization_fast || *plan->specialization_fast != 0);
}

extern "C" void
talos_rt_v1_static_nba_account_generated_commits(talos_rt_context *context,
                                                 uint32_t count) {
  if (!context || count == 0)
    return;
  context->signalDiagnostics.aotNBAStages += count;
  context->signalDiagnostics.aotNBACommits += count;
}

talos_rt_status resolveClockingDriveConflictsUnlocked(talos_rt_context *context,
                                                      uint32_t barrierRegion) {
  struct RootPosition {
    uint32_t kind;
    uint32_t id;
    int64_t offset;
  };
  auto locate = [](const ScheduledNBA &update, RootPosition &position) -> bool {
    if (decodeNativeAutomatic(update.bitOffset, position.id, position.offset)) {
      position.kind = 2;
      return true;
    }
    if (decodeNativeStatic(update.bitOffset, position.id, position.offset)) {
      position.kind = 1;
      return true;
    }
    if (decodeNativeGlobal(update.bitOffset, position.offset)) {
      position.kind = 0;
      position.id = 0;
      return true;
    }
    return false;
  };
  auto readBit = [](const ScheduledNBA &update, uint64_t bit,
                    bool unknown) -> bool {
    if (update.inlinePacked)
      return (((unknown ? update.inlineUnknown : update.inlineValue) >> bit) &
              uint64_t{1}) != 0;
    const std::vector<uint8_t> &plane = unknown ? update.unknown : update.value;
    return bit / 8 < plane.size() && byteBit(plane.data(), bit);
  };
  // The earlier drive takes both planes of the later one: an inline payload
  // always carries its unknown bits, and an out-of-line payload without an
  // unknown plane, all known, gains one when it takes an unknown bit.
  auto writeBit = [&](ScheduledNBA &update, uint64_t bit, bool value,
                      bool unknown) {
    if (update.inlinePacked) {
      uint64_t mask = uint64_t{1} << bit;
      update.inlineValue =
          value ? update.inlineValue | mask : update.inlineValue & ~mask;
      update.inlineUnknown =
          unknown ? update.inlineUnknown | mask : update.inlineUnknown & ~mask;
      return;
    }
    setByteBit(update.value.data(), bit, value);
    if (unknown && update.unknown.empty())
      update.unknown.assign(update.value.size(), 0);
    if (!update.unknown.empty())
      setByteBit(update.unknown.data(), bit, unknown);
  };

  // IEEE 1800-2023 14.16.2: when several synchronous drives of one clocking
  // output mature in the same Re-NBA region, the last value is the only
  // value driven. Give every earlier drive the last value of the bits a later
  // drive overlaps, so committing them in order never exposes an earlier
  // value, even transiently. Updates are kept in scheduling order, so the
  // last drive overlapping a bit is the last one copied into it.
  for (size_t lhsIndex = 0; lhsIndex != context->scheduledNBAs.size();
       ++lhsIndex) {
    ScheduledNBA &lhs = context->scheduledNBAs[lhsIndex];
    if (lhs.clockingOutput == UINT64_MAX ||
        lhs.dueTime > context->schedulerTime || lhs.execRegion != barrierRegion)
      continue;
    RootPosition lhsPosition{};
    if (!locate(lhs, lhsPosition))
      return TALOS_RT_INVALID_HANDLE;
    for (size_t rhsIndex = lhsIndex + 1;
         rhsIndex != context->scheduledNBAs.size(); ++rhsIndex) {
      ScheduledNBA &rhs = context->scheduledNBAs[rhsIndex];
      if (rhs.clockingOutput != lhs.clockingOutput ||
          rhs.dueTime != lhs.dueTime || rhs.execRegion != barrierRegion)
        continue;
      RootPosition rhsPosition{};
      if (!locate(rhs, rhsPosition))
        return TALOS_RT_INVALID_HANDLE;
      if (lhsPosition.kind != rhsPosition.kind ||
          lhsPosition.id != rhsPosition.id)
        continue;
      __int128 begin =
          std::max<__int128>(lhsPosition.offset, rhsPosition.offset);
      __int128 end = std::min<__int128>(
          static_cast<__int128>(lhsPosition.offset) + lhs.bitWidth,
          static_cast<__int128>(rhsPosition.offset) + rhs.bitWidth);
      // A string or object word is one whole value whose rooted handle is
      // what the commit stores: an earlier drive of the same word takes the
      // later drive's handle, which its record then roots as well.
      if (begin < end && (lhs.stringValue || lhs.managedValue ||
                          rhs.stringValue || rhs.managedValue)) {
        if (lhsPosition.offset != rhsPosition.offset ||
            lhs.bitWidth != rhs.bitWidth ||
            lhs.stringValue != rhs.stringValue ||
            lhs.managedValue != rhs.managedValue)
          return TALOS_RT_INVALID_HANDLE;
        lhs.rootedString = rhs.rootedString;
        lhs.rootedManaged = rhs.rootedManaged;
        lhs.value = rhs.value;
        continue;
      }
      for (__int128 rootBit = begin; rootBit < end; ++rootBit) {
        uint64_t lhsBit = static_cast<uint64_t>(rootBit - lhsPosition.offset);
        uint64_t rhsBit = static_cast<uint64_t>(rootBit - rhsPosition.offset);
        writeBit(lhs, lhsBit, readBit(rhs, rhsBit, false),
                 readBit(rhs, rhsBit, true));
      }
    }
  }
  return TALOS_RT_OK;
}
