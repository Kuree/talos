//===- ProcessNativeState.cpp - Native static state planes ---------------===//
//
// The static state a native AOT plan owns: locating static roots, decoding and
// range-checking packed handles, importing/exporting and reconciling the
// plan's value/unknown bit planes, and the force/release override entry points
// that write those planes from outside a generated kernel.  Split out of
// Process.cpp.
//
//===----------------------------------------------------------------------===//

#include "ProcessAllocation.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <tuple>

using namespace talos::process;
using namespace talos::runtime;

const NativeStaticState *findNativeStaticState(const talos_rt_context *context,
                                               uint32_t id) {
  if (id < context->nativeScheduleStaticStateIndex.size() &&
      context->nativeScheduleStaticStateIndex[id].bitWidth != 0)
    return &context->nativeScheduleStaticStateIndex[id];
  auto found = context->nativeStaticStates.find(id);
  return found == context->nativeStaticStates.end() ? nullptr : &found->second;
}

static talos_rt_status resolveCheckedNativePackedRangeUnlocked(
    talos_rt_context *context, uint64_t handle, uint64_t globalBitCount,
    uint64_t &rootOffset, uint64_t &rootWidth, int64_t &coordinate) {
  rootOffset = 0;
  rootWidth = globalBitCount;
  uint32_t staticID = 0;
  if (decodeNativeStatic(handle, staticID, coordinate)) {
    const NativeStaticState *state = findNativeStaticState(context, staticID);
    if (!state || state->bitOffset > globalBitCount ||
        state->bitWidth > globalBitCount - state->bitOffset)
      return TALOS_RT_INVALID_HANDLE;
    rootOffset = state->bitOffset;
    rootWidth = state->bitWidth;
    return TALOS_RT_OK;
  }
  return decodeNativeGlobal(handle, coordinate) ? TALOS_RT_OK
                                                : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_vpi_state_validate(talos_rt_context *context,
                                            uint64_t reference,
                                            uint64_t bitWidth) noexcept {
  if (!context || !bitWidth || bitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_stable_handle_v1 decoded{};
  if (!talos_rt_stable_handle_decode(reference, &decoded))
    return TALOS_RT_INVALID_HANDLE;
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return talos_rt_vpi_automatic_validate(context, reference, bitWidth);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->execution)
      return TALOS_RT_INVALID_LIFECYCLE;
    uint64_t root = 0, width = 0;
    int64_t coordinate = 0;
    auto status = resolveCheckedNativePackedRangeUnlocked(
        context, reference, context->execution->state_bit_count, root, width,
        coordinate);
    if (status != TALOS_RT_OK)
      return status;
    if (coordinate < 0 || uint64_t(coordinate) > width ||
        bitWidth > width - uint64_t(coordinate))
      return TALOS_RT_INVALID_ARGUMENT;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status talos_rt_vpi_state_read(talos_rt_context *context,
                                        uint64_t reference, uint64_t bitOffset,
                                        uint64_t bitWidth, uint8_t *outValue,
                                        uint8_t *outUnknown) noexcept {
  if (!context || !outValue || !outUnknown || bitOffset > INT64_MAX ||
      !bitWidth || bitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  const uint64_t bytes = (bitWidth + 7) / 8;
  if (bytes > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  std::memset(outValue, 0, bytes);
  std::memset(outUnknown, 0, bytes);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    reference = talos_rt_stable_handle_offset(reference, bitOffset);
    auto status = talos_rt_vpi_state_validate(context, reference, bitWidth);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_stable_handle_v1 decoded{};
    talos_rt_stable_handle_decode(reference, &decoded);
    if (decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC)
      return talos_rt_vpi_automatic_read(context, reference, 0, bitWidth,
                                         outValue, outUnknown);
    const uint64_t bits = context->execution->state_bit_count;
    const uint8_t *value = context->nativeStateValue;
    const uint8_t *unknown = context->nativeStateUnknown;
    if (context->nativeSchedulePlan) {
      // Validation above checked the selected static or global range under
      // this lock. Keep the native loader's publication overlay, but give it
      // the same current image as a read of the referenced declaration.
      uint64_t offset = static_cast<uint64_t>(decoded.offset);
      if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
        offset += findNativeStaticState(context, decoded.id)->bitOffset;
      const auto *plan =
          selectCanonicalReadPlanesUnlocked(context, offset, bitWidth);
      value = plan ? plan->state_value : nullptr;
      unknown = plan ? plan->state_unknown : nullptr;
    }
    if (!value)
      value = reinterpret_cast<const uint8_t *>(context->stateValue.data());
    if (!unknown)
      unknown = reinterpret_cast<const uint8_t *>(context->stateUnknown.data());
    status = talos_rt_v1_native_state_load_plane(
        context, value, bits, reference, bitWidth, 0, 0, outValue);
    if (status == TALOS_RT_OK)
      status = talos_rt_v1_native_state_load_plane(
          context, unknown, bits, reference, bitWidth, 1, 0, outUnknown);
    return status;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

void releasePassedReferences(talos_rt_context *context,
                             talos_rt_process_instance_v1 *instance) {
  const talos_rt_frame_layout_v1 &layout = *instance->descriptor->frame_layout;
  if (!instance->frame)
    return;
  ContextMutexLock lock(context);
  // The captures come first in a frame.
  for (uint32_t index = 0; index != layout.field_count; ++index) {
    const talos_rt_frame_field_v1 &field = layout.fields[index];
    if (field.kind != TALOS_RT_FRAME_CAPTURE)
      return;
    if (field.flags != TALOS_RT_FRAME_OWNED_REFERENCE)
      continue;
    void *slot = static_cast<uint8_t *>(instance->frame) + field.offset;
    uint64_t handle = 0;
    std::memcpy(&handle, slot, sizeof(handle));
    std::memset(slot, 0, sizeof(handle));
    talos_rt_stable_handle_v1 decoded;
    if (!talos_rt_stable_handle_decode(handle, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_AUTOMATIC)
      continue;
    auto state = context->nativeAutomaticStates.find(decoded.id);
    if (state == context->nativeAutomaticStates.end())
      continue;
    if (--state->second.referenceCount == 0) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, decoded.id);
      context->nativeAutomaticStates.erase(state);
    }
  }
}

void releaseOwnedNativeStates(talos_rt_context *context,
                              talos_rt_process_instance_v1 *instance) {
  if (!context || !instance)
    return;
  ContextMutexLock lock(context);
  if (context->frameReferences)
    if (auto holds =
            context->frameReferences->nativeProcesses.extract(instance);
        !holds.empty())
      talos_rt_drop_frame_reference_holds_unlocked(context, holds.mapped());
  if (auto owned = context->nativeProcessAutomaticStates.find(instance);
      owned != context->nativeProcessAutomaticStates.end()) {
    std::vector<uint32_t> ids = std::move(owned->second.ids);
    context->nativeProcessAutomaticStates.erase(owned);
    for (uint32_t id : ids) {
      auto state = context->nativeAutomaticStates.find(id);
      if (state == context->nativeAutomaticStates.end() ||
          state->second.owner != instance)
        continue;
      state->second.endOwnership();
      if (state->second.referenceCount <= 1) {
        talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
        context->nativeAutomaticStates.erase(state);
      } else {
        --state->second.referenceCount;
      }
    }
  }
  instance->ownership_context = nullptr;
}

static talos_rt_status
initializeNativePlanes(talos_rt_context *context, uint8_t *value,
                       uint8_t *unknown, uint64_t bitCount,
                       const talos_rt_native_state_fill_v1 *fills,
                       uint64_t fillCount, bool sharedBSS) {
  if (!context || !value || (!unknown && !context->twoState()) ||
      value == unknown ||
      (reinterpret_cast<uintptr_t>(value) % alignof(uint64_t)) ||
      (reinterpret_cast<uintptr_t>(unknown) % alignof(uint64_t)) ||
      (fillCount && !fills) ||
      fillCount > SIZE_MAX / sizeof(talos_rt_native_state_fill_v1) ||
      bitCount > UINT64_MAX - 7 || (bitCount + 7) / 8 > SIZE_MAX - 8)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  ContextMutexLock lock(context);
  if (context->nativeStateInitialized || context->nativeStateValue ||
      context->nativeSchedulePlan || !context->nativeStaticStates.empty() ||
      !context->scheduledProcesses.empty())
    return TALOS_RT_INVALID_LIFECYCLE;
  if (context->execution && context->execution->state_bit_count != bitCount)
    return TALOS_RT_LAYOUT_MISMATCH;
  uint64_t end = 0;
  for (uint64_t i = 0; i < fillCount; ++i) {
    const auto &fill = fills[i];
    if (!fill.bit_width || fill.bit_offset < end ||
        fill.bit_offset > bitCount ||
        fill.bit_width > bitCount - fill.bit_offset || fill.value > 1 ||
        fill.unknown > 1)
      return TALOS_RT_INVALID_ARGUMENT;
    end = fill.bit_offset + fill.bit_width;
  }
  // IEEE 1800-2023 4.5, 6.7.1, 6.8: initialize before design activation,
  // including partial bytes and zero padding outside the canonical state.
  size_t bytes = static_cast<size_t>((bitCount + 7) / 8) + 8;
  static std::atomic_flag usedBSS = ATOMIC_FLAG_INIT;
  if (!sharedBSS || usedBSS.test_and_set(std::memory_order_relaxed)) {
    std::memset(value, 0, bytes);
    if (unknown)
      std::memset(unknown, 0, bytes);
  }
  auto set = [](uint8_t *plane, uint64_t begin, uint64_t width) {
    uint64_t end = begin + width;
    size_t first = static_cast<size_t>(begin / 8);
    size_t last = static_cast<size_t>(end / 8);
    unsigned low = begin % 8, high = end % 8;
    if (first == last) {
      plane[first] |= static_cast<uint8_t>(((1u << width) - 1) << low);
      return;
    }
    if (low)
      plane[first++] |= static_cast<uint8_t>(0xffu << low);
    std::memset(plane + first, 0xff, last - first);
    if (high)
      plane[last] |= static_cast<uint8_t>((1u << high) - 1);
  };
  for (uint64_t i = 0; i < fillCount; ++i) {
    const auto &fill = fills[i];
    if (fill.value && (unknown || !fill.unknown))
      set(value, fill.bit_offset, fill.bit_width);
    if (fill.unknown && unknown)
      set(unknown, fill.bit_offset, fill.bit_width);
  }
  // An unbound native NBA compares against the private planes. Their
  // initial value is zero and their unknown bits are all set. Keep untouched
  // value pages sparse. Bytecode has already initialized its driver state,
  // and closed shared-image startup binds the generated planes directly.
  if (!sharedBSS && context->execution && context->stateValue.data() &&
      !(context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE)) {
    uint64_t unknownEnd = 0;
    for (uint64_t i = 0; i < fillCount; ++i) {
      const auto &fill = fills[i];
      if (fill.value && (unknown || !fill.unknown))
        fillPlane(context->stateValue, fill.bit_offset, fill.bit_width, true);
      if (fill.unknown) {
        fillPlane(context->stateUnknown, unknownEnd,
                  fill.bit_offset - unknownEnd, false);
        unknownEnd = fill.bit_offset + fill.bit_width;
      }
    }
    fillPlane(context->stateUnknown, unknownEnd, bitCount - unknownEnd, false);
  }
  context->nativeStateInitialized = true;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_native_state_initialize(talos_rt_context *context, uint8_t *value,
                                    uint8_t *unknown, uint64_t bitCount,
                                    const talos_rt_native_state_fill_v1 *fills,
                                    uint64_t fillCount) {
  return initializeNativePlanes(context, value, unknown, bitCount, fills,
                                fillCount, /*sharedBSS=*/false);
}

// Closed executable startup supplies private, loader-zeroed globals. Leave
// untouched pages sparse on first entry. Subsequent runs still reset the
// complete image, including guard bytes and previous x/z bits (6.8, 6.11).
extern "C" talos_rt_status talos_rt_v1_native_state_initialize_bss(
    talos_rt_context *context, uint8_t *value, uint8_t *unknown,
    uint64_t bitCount, const talos_rt_native_state_fill_v1 *fills,
    uint64_t fillCount) {
  return initializeNativePlanes(context, value, unknown, bitCount, fills,
                                fillCount, /*sharedBSS=*/true);
}

//===----------------------------------------------------------------------===//
// Generated unknown summary
//===----------------------------------------------------------------------===//

namespace {

// A gate whose roots keep differing from their patterns calls the runtime
// again after at most this many failed tests.
constexpr uint32_t maximumUnknownRescanDelay = 1024;

uint64_t lowBits(uint64_t width) {
  return width >= 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
}

/// The bits of `root`'s pattern among the `width` (at most 64) plane bits at
/// `bit`, scanning its ranges from `*cursor`, which advances past ranges that
/// end before `bit`.
uint64_t patternBits(const NativeUnknownSummary &summary,
                     const talos_rt_native_unknown_root_v1 &entry, uint64_t bit,
                     uint64_t width, uint32_t *cursor) {
  if (!entry.pattern_count)
    return 0;
  const uint64_t *ranges = &summary.patterns[2 * entry.first_pattern];
  uint32_t index = cursor ? *cursor : 0;
  if (!cursor && entry.pattern_count > 8) {
    uint32_t end = entry.pattern_count;
    while (index < end) {
      uint32_t middle = index + (end - index) / 2;
      if (ranges[2 * middle] + ranges[2 * middle + 1] <= bit)
        index = middle + 1;
      else
        end = middle;
    }
  } else {
    while (index != entry.pattern_count &&
           ranges[2 * index] + ranges[2 * index + 1] <= bit)
      ++index;
  }
  if (cursor)
    *cursor = index;
  uint64_t mask = 0;
  for (; index != entry.pattern_count && ranges[2 * index] < bit + width;
       ++index) {
    uint64_t begin = std::max(ranges[2 * index], bit);
    uint64_t end =
        std::min(ranges[2 * index] + ranges[2 * index + 1], bit + width);
    mask |= lowBits(end - begin) << (begin - bit);
  }
  return mask;
}

/// Whether `root`'s unknown plane matches its pattern.
bool unknownRootClean(const NativeUnknownSummary &summary, uint32_t root) {
  const talos_rt_native_unknown_root_v1 &entry = summary.roots[root];
  uint64_t end = entry.bit_offset + entry.bit_width;
  uint32_t cursor = 0;
  for (uint64_t bit = entry.bit_offset; bit < end;) {
    uint64_t count = std::min<uint64_t>(64, end - bit);
    if ((loadPackedBytes(summary.plane, bit, count) ^
         patternBits(summary, entry, bit, count, &cursor)) &
        lowBits(count))
      return false;
    bit += count;
  }
  return true;
}

/// unknownRootClean for refresh: first rereads the chunk where the previous
/// refresh found `root` differing. While that chunk still differs the root
/// cannot be clean, so a root that stays X/Z costs one chunk, not a scan of
/// the whole root. Otherwise the full scan decides and records the first
/// differing chunk again.
bool refreshUnknownRoot(NativeUnknownSummary &summary, uint32_t root) {
  const talos_rt_native_unknown_root_v1 &entry = summary.roots[root];
  NativeUnknownSummary::Mismatch &mismatch = summary.mismatches[root];
  uint64_t end = entry.bit_offset + entry.bit_width;
  auto differs = [&](uint64_t bit, uint32_t *cursor) {
    uint64_t count = std::min<uint64_t>(64, end - bit);
    return ((loadPackedBytes(summary.plane, bit, count) ^
             patternBits(summary, entry, bit, count, cursor)) &
            lowBits(count)) != 0;
  };
  if (mismatch.bit != UINT64_MAX) {
    uint32_t cursor = mismatch.cursor;
    if (differs(mismatch.bit, &cursor))
      return false;
  }
  uint32_t cursor = 0;
  for (uint64_t bit = entry.bit_offset; bit < end; bit += 64)
    if (differs(bit, &cursor)) {
      mismatch = {bit, cursor};
      return false;
    }
  mismatch = {};
  return true;
}

/// The roots overlapping plane bits [bitOffset, bitOffset + bitWidth).
template <typename Callback>
void forEachUnknownRoot(NativeUnknownSummary &summary, uint64_t bitOffset,
                        uint64_t bitWidth, Callback callback) {
  uint64_t end =
      bitOffset > UINT64_MAX - bitWidth ? UINT64_MAX : bitOffset + bitWidth;
  const auto &roots = summary.roots;
  // Bursts such as $readmemh initialize adjacent words of one array.
  // A wholly contained write overlaps exactly this root (validated at bind).
  if (summary.lastWriteRoot < roots.size()) {
    const auto &last = roots[summary.lastWriteRoot];
    if (bitOffset >= last.bit_offset &&
        end <= last.bit_offset + last.bit_width) {
      callback(summary.lastWriteRoot);
      return;
    }
  }
  auto first = std::partition_point(
      summary.byOffset.begin(), summary.byOffset.end(), [&](uint32_t root) {
        return roots[root].bit_offset + roots[root].bit_width <= bitOffset;
      });
  for (auto it = first;
       it != summary.byOffset.end() && roots[*it].bit_offset < end; ++it) {
    summary.lastWriteRoot = *it;
    callback(*it);
  }
}

void markUnknownRoot(NativeUnknownSummary &summary, uint32_t root) {
  uint64_t &word = summary.generated[root / 64];
  uint64_t bit = uint64_t{1} << (root % 64);
  summary.markedRoots += (word & bit) == 0;
  word |= bit;
}

} // namespace

/// With TALOS_RT_VERIFY_UNKNOWN_SUMMARY, check that every root whose bit is
/// clear matches its pattern, so a writer that skipped its report fails at
/// the next check instead of letting generated code read a stale pattern.
void verifyNativeUnknownRootsUnlocked(const NativeUnknownSummary &summary) {
  for (uint32_t root = 0; root != summary.roots.size(); ++root)
    if (!(summary.generated[root / 64] & (uint64_t{1} << (root % 64))) &&
        !unknownRootClean(summary, root)) {
      std::fprintf(
          stderr,
          "talos: unknown summary reports root %u (state bits "
          "%llu+%llu) matching its pattern while it differs\n",
          root,
          static_cast<unsigned long long>(summary.roots[root].bit_offset),
          static_cast<unsigned long long>(summary.roots[root].bit_width));
      std::abort();
    }
}

void markNativeUnknownRangeUnlocked(const talos_rt_context *context,
                                    uint64_t bitOffset, uint64_t bitWidth) {
  NativeUnknownSummary *summary =
      context ? context->nativeUnknownSummary.get() : nullptr;
  if (!summary || bitWidth == 0)
    return;
  forEachUnknownRoot(*summary, bitOffset, bitWidth,
                     [&](uint32_t root) { markUnknownRoot(*summary, root); });
}

void markNativeUnknownBitsUnlocked(const talos_rt_context *context,
                                   uint64_t bitOffset, uint64_t bitWidth,
                                   uint64_t unknown, uint64_t written) {
  NativeUnknownSummary *summary =
      context ? context->nativeUnknownSummary.get() : nullptr;
  if (!summary || bitWidth == 0)
    return;
  bitWidth = std::min<uint64_t>(bitWidth, 64);
  // A known write cannot break an all-known pattern. Keep the existing
  // dirty bits until refresh proves the whole root clean (LRM 6.11.2).
  if (summary->patterns.empty() && !(unknown & written & lowBits(bitWidth)))
    return;
  forEachUnknownRoot(*summary, bitOffset, bitWidth, [&](uint32_t root) {
    if (summary->generated[root / 64] & (uint64_t{1} << (root % 64)))
      return;
    const talos_rt_native_unknown_root_v1 &entry = summary->roots[root];
    // The written bits inside this root, relative to `bitOffset`.
    uint64_t begin = std::max(entry.bit_offset, bitOffset);
    uint64_t end =
        std::min(entry.bit_offset + entry.bit_width, bitOffset + bitWidth);
    uint64_t inside = lowBits(end - begin) << (begin - bitOffset) & written;
    uint64_t pattern =
        entry.pattern_count
            ? patternBits(*summary, entry, bitOffset, bitWidth, nullptr)
            : 0;
    if ((unknown ^ pattern) & inside)
      markUnknownRoot(*summary, root);
  });
}

bool designBytecodeReportsWritesUnlocked(const talos_rt_context *context) {
  if (!context || !context->stateValue.shared() ||
      !(context->stateUnknown.shared() || context->twoState()))
    return false;
  // Per-write reports reach a plan's promotion certificates only through
  // the planes it shares (talos_rt_sync_native_state_range_unlocked).
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  return !plan || (plan->state_value == reinterpret_cast<const uint8_t *>(
                                            context->stateValue.data()) &&
                   plan->state_unknown == context->nativeStateUnknown);
}

void markNativeUnknownAllUnlocked(const talos_rt_context *context) {
  NativeUnknownSummary *summary =
      context ? context->nativeUnknownSummary.get() : nullptr;
  if (!summary)
    return;
  ++summary->markedAll;
  for (uint64_t root = 0; root < summary->roots.size(); root += 64)
    summary->generated[root / 64] = lowBits(summary->roots.size() - root);
}

extern "C" talos_rt_status talos_rt_v1_native_state_bind_unknown_summary(
    talos_rt_context *context, uint8_t *unknown, uint64_t bitCount,
    uint64_t *summary, const talos_rt_native_unknown_root_v1 *roots,
    uint64_t rootCount, const uint64_t *patterns, uint64_t patternCount) {
  if (!context || !unknown || !summary || (rootCount && !roots) ||
      (patternCount && !patterns) || rootCount > UINT32_MAX ||
      patternCount > UINT32_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->nativeUnknownSummary)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto bound = std::make_unique<NativeUnknownSummary>();
    bound->generated = summary;
    bound->plane = unknown;
    bound->planeBits = bitCount;
    bound->roots.assign(roots, roots + rootCount);
    bound->patterns.assign(patterns, patterns + 2 * patternCount);
    // Each root lies inside the plane; its pattern ranges are sorted,
    // disjoint and inside it.
    for (const talos_rt_native_unknown_root_v1 &root : bound->roots) {
      if (!root.bit_width || root.bit_offset > bitCount ||
          root.bit_width > bitCount - root.bit_offset ||
          root.first_pattern > patternCount ||
          root.pattern_count > patternCount - root.first_pattern)
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t position = root.bit_offset;
      for (uint32_t index = 0; index != root.pattern_count; ++index) {
        const uint64_t *range = &patterns[2 * (root.first_pattern + index)];
        if (!range[1] || range[0] < position ||
            range[0] > root.bit_offset + root.bit_width ||
            range[1] > root.bit_offset + root.bit_width - range[0])
          return TALOS_RT_INVALID_ARGUMENT;
        position = range[0] + range[1];
      }
    }
    bound->mismatches.resize(rootCount);
    bound->byOffset.resize(rootCount);
    for (uint32_t root = 0; root != rootCount; ++root)
      bound->byOffset[root] = root;
    std::sort(bound->byOffset.begin(), bound->byOffset.end(),
              [&](uint32_t lhs, uint32_t rhs) {
                return roots[lhs].bit_offset < roots[rhs].bit_offset;
              });
    for (size_t index = 1; index < bound->byOffset.size(); ++index) {
      const auto &previous = roots[bound->byOffset[index - 1]];
      if (previous.bit_offset + previous.bit_width >
          roots[bound->byOffset[index]].bit_offset)
        return TALOS_RT_INVALID_ARGUMENT;
    }
    const char *verify = std::getenv("TALOS_RT_VERIFY_UNKNOWN_SUMMARY");
    bound->verify = verify && *verify && std::strcmp(verify, "0") != 0;
    context->nativeUnknownSummary = std::move(bound);
    // Initialization may have stored X/Z anywhere (IEEE 1800-2023 6.8).
    markNativeUnknownAllUnlocked(context);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" uint32_t talos_rt_v1_native_state_refresh_unknown_summary(
    talos_rt_context *context, const uint64_t *gate, uint64_t wordCount,
    uint64_t *backoff) {
  if (!context || (wordCount && !gate))
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    NativeUnknownSummary *summary = context->nativeUnknownSummary.get();
    if (!summary)
      return 0;
    verifyNativeUnknownSummaryUnlocked(context);
    ++summary->refreshes;
    uint64_t summaryWords = (summary->roots.size() + 63) / 64;
    bool clean = true;
    for (uint64_t index = 0; index != wordCount; ++index) {
      uint64_t word = gate[2 * index], mask = gate[2 * index + 1];
      if (word >= summaryWords)
        return 0;
      uint64_t dirty = summary->generated[word] & mask;
      while (dirty) {
        unsigned bit = static_cast<unsigned>(__builtin_ctzll(dirty));
        dirty &= dirty - 1;
        uint32_t root = static_cast<uint32_t>(word * 64 + bit);
        if (root >= summary->roots.size())
          return 0;
        ++summary->rescans;
        if (refreshUnknownRoot(*summary, root)) {
          summary->generated[word] &= ~(uint64_t{1} << bit);
          ++summary->cleared;
        } else {
          clean = false;
        }
      }
    }
    if (backoff) {
      uint64_t delay = clean ? 0
                             : std::min<uint64_t>(2 * (*backoff >> 32) + 1,
                                                  maximumUnknownRescanDelay);
      *backoff = delay << 32 | delay;
    }
    return clean;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" void talos_rt_v1_native_state_mark_unknown(talos_rt_context *context,
                                                      uint64_t bitOffset,
                                                      uint64_t bitWidth) {
  if (!context)
    return;
  ContextMutexLock lock(context);
  markNativeUnknownRangeUnlocked(context, bitOffset, bitWidth);
}

bool validNativeStatePlanesUnlocked(const talos_rt_context *context,
                                    const uint8_t *value,
                                    const uint8_t *unknown, uint64_t bitCount) {
  return context && value && (unknown || context->twoState()) &&
         context->execution &&
         context->execution->state_bit_count == bitCount &&
         context->stateValue.size() == (bitCount + 63) / 64 &&
         context->stateUnknown.size() == context->stateValue.size() &&
         (!context->stateValue.shared() ||
          (value ==
               reinterpret_cast<const uint8_t *>(context->stateValue.data()) &&
           unknown == reinterpret_cast<const uint8_t *>(
                          context->stateUnknown.data())));
}

const talos_rt_native_schedule_plan *
directStateReadPlanUnlocked(const talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) ||
      context->nativeScheduleDeoptimized ||
      !validNativeStatePlanesUnlocked(context, plan->state_value,
                                      plan->state_unknown,
                                      plan->state_bit_count))
    return nullptr;
  return plan;
}

static bool executionHasBytecodeState(const talos_rt_context *context) {
  return context->execution &&
         (context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE) != 0;
}

static bool hasBoundNativeStatePlanes(const talos_rt_context *context,
                                      uint64_t bitCount) {
  return context->nativeStateValue &&
         (context->nativeStateUnknown || context->twoState()) &&
         context->nativeStateBitCount >= bitCount;
}

// Invariant: after an import, every runtime-visible byte of the canonical
// planes equals its authoritative value. That is the generated planes' byte,
// except for dirty roots, whose newer canonical value the caller reconciles
// into the generated planes first. Shared planes are one image. Apart, the
// range sync copies the words that generated code or a runtime write to the
// generated planes alone may have changed since the last import
// (NativeRangeSync.h); any other source, or no tracker, copies everything.
template <bool BeneathRun>
__attribute__((always_inline)) static inline bool
importPlanesUnlocked(talos_rt_context *context, const uint8_t *value,
                     const uint8_t *unknown, uint64_t bitCount) {
  if (!validNativeStatePlanesUnlocked(context, value, unknown, bitCount))
    return false;
  if (context->stateValue.shared())
    return true;
#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(_WIN32)
  NativeRangeSync *sync = context->nativeRangeSync.get();
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (sync && plan && value == plan->state_value &&
      unknown == plan->state_unknown && bitCount == sync->bitCount()) {
    if constexpr (BeneathRun)
      return sync->importBeneathRun(context->stateValue, context->stateUnknown,
                                    value, unknown);
    sync->import(context->stateValue, context->stateUnknown, value, unknown);
    return true;
  }
  // The canonical planes now copy another image.
  if (sync)
    sync->invalidate();
  size_t byteCount = static_cast<size_t>((bitCount + 7) / 8);
  if (byteCount != 0) {
    std::memcpy(context->stateValue.data(), value, byteCount);
    if (auto *destination = context->stateUnknown.data()) {
      if (unknown)
        std::memcpy(destination, unknown, byteCount);
      else
        std::memset(destination, 0, byteCount);
    }
  }
#else
  if (NativeRangeSync *sync = context->nativeRangeSync.get())
    sync->invalidate();
  std::fill(context->stateValue.begin(), context->stateValue.end(), 0);
  std::fill(context->stateUnknown.begin(), context->stateUnknown.end(), 0);
  for (uint64_t bit = 0; bit != bitCount; ++bit) {
    uint64_t mask = uint64_t{1} << (bit % 64);
    if (byteBit(value, bit))
      context->stateValue[bit / 64] |= mask;
    if (byteBit(unknown, bit))
      context->stateUnknown[bit / 64] |= mask;
  }
#endif
  if (bitCount % 64 != 0 && !context->stateValue.empty()) {
    uint64_t mask = (uint64_t{1} << (bitCount % 64)) - 1;
    context->stateValue.back() &= mask;
    context->stateUnknown.back() &= mask;
  }
  return true;
}

bool importNativeStatePlanesUnlocked(talos_rt_context *context,
                                     const uint8_t *value,
                                     const uint8_t *unknown,
                                     uint64_t bitCount) {
  return importPlanesUnlocked</*BeneathRun=*/false>(context, value, unknown,
                                                   bitCount);
}

bool importNativeStatePlanesBeneathRunUnlocked(talos_rt_context *context,
                                               const uint8_t *value,
                                               const uint8_t *unknown,
                                               uint64_t bitCount) {
  return importPlanesUnlocked</*BeneathRun=*/true>(context, value, unknown,
                                                  bitCount);
}

// Adds the footprints of `plan`'s writers to `sync`, which tracks its planes.
static void
addNativeRangeSyncFootprintsUnlocked(talos_rt_context *context,
                                     const talos_rt_native_schedule_plan *plan,
                                     NativeRangeSync &sync) {
  const talos_rt_static_actor_root *rows = plan->actor_roots;
  uint64_t rowCount = rows ? plan->actor_root_count : 0;
  using WordRange = NativeRangeSync::WordRange;
  auto addRoot = [&](std::vector<WordRange> &words, uint32_t id) {
    // The root's container lies in the words of its bits: a container of at
    // most 64 bits is aligned to its size, and a wider root is its own.
    if (const NativeStaticState *state = findNativeStaticState(context, id))
      words.push_back(
          NativeRangeSync::wordsOfBits(state->bitOffset, state->bitWidth));
  };
  // verify-native-write-footprints checks each footprint against the
  // generated stores: the WRITE rows of an actor whose writes are complete
  // (COMPLETE, or WRITES_COMPLETE when only its reads are unknown), and the
  // NBA roots for the NBA commit. The coordinator's is open (whole).
  std::vector<WordRange> words;
  sync.actors.assign(plan->actor_capacity, NativeRangeSync::whole);
  for (uint64_t index = 0; index != rowCount;) {
    uint32_t slot = rows[index].actor_slot;
    bool complete = false;
    words.clear();
    for (; index != rowCount && rows[index].actor_slot == slot; ++index) {
      if (rows[index].static_state == 0)
        complete = rows[index].flags == TALOS_RT_STATIC_ROOT_COMPLETE ||
                   (rows[index].flags & TALOS_RT_STATIC_ROOT_WRITES_COMPLETE);
      else if (rows[index].flags & TALOS_RT_STATIC_ROOT_WRITE)
        addRoot(words, rows[index].static_state);
    }
    if (complete)
      sync.actors[slot] = sync.addFootprint(words);
  }
  words.clear();
  for (uint32_t index = 0; index != plan->nba_root_count; ++index)
    addRoot(words, plan->nba_roots[index].static_state);
  sync.nbaCommit = sync.addFootprint(words);
}

// Build the whole tracker aside. A failed allocation leaves no partial
// proof, and an existing tracker's address stays valid for writer scopes.
template <typename Configure>
static void installRangeSync(talos_rt_context *context, uint64_t bits,
                             Configure configure) noexcept {
  TALOS_RT_TRY {
    NativeRangeSync next(bits);
    configure(next);
    if (context->wakeupCheck || std::getenv("TALOS_RT_CHECK_IMPORTS"))
      next.checkImports();
    if (!context->nativeRangeSync)
      context->nativeRangeSync = std::make_unique<NativeRangeSync>();
    context->nativeRangeSync->adopt(std::move(next));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    if (context->nativeRangeSync)
      context->nativeRangeSync->disable();
  }
}

extern "C" void talos_rt_v1_native_state_bind_marks(talos_rt_context *context,
                                                    uint8_t *marks,
                                                    uint64_t bytes) {
  if (!context)
    return;
  ContextMutexLock lock(context);
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || context->stateValue.shared() || context->nativeScheduleRunActive ||
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WHOLE_IMPORTS))
    return;
  installRangeSync(context, plan->state_bit_count, [&](NativeRangeSync &sync) {
    sync.bindMarks(marks, bytes);
  });
}

void installNativeRangeSyncUnlocked(
    talos_rt_context *context,
    const talos_rt_native_schedule_plan *plan) noexcept {
  // Nothing counts the generated writers before a VPI application can run
  // (talos_rt_vpi_applications_may_run_unlocked), so no footprint is needed.
  if (!context->vpiApplicationsMayRun ||
      (plan && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WHOLE_IMPORTS))) {
    if (context->nativeRangeSync)
      context->nativeRangeSync->disable();
    return;
  }
  const talos_rt_static_actor_root *rows = plan ? plan->actor_roots : nullptr;
  uint64_t rowCount = rows ? plan->actor_root_count : 0;
  // Without scope records the rows are no complete write footprints. The
  // installer has validated the rows (sorted, scope records for every slot).
  bool scoped = false;
  for (uint64_t index = 0; index != rowCount && !scoped; ++index)
    scoped = rows[index].static_state == 0;
  if (!scoped || plan->state_bit_count == 0) {
    if (context->nativeRangeSync)
      context->nativeRangeSync->disable();
    return;
  }
  installRangeSync(context, plan->state_bit_count, [&](NativeRangeSync &sync) {
    addNativeRangeSyncFootprintsUnlocked(context, plan, sync);
  });
}

void talos_rt_vpi_applications_may_run_unlocked(
    talos_rt_context *context) noexcept {
  if (!context || context->vpiApplicationsMayRun)
    return;
  context->vpiApplicationsMayRun = true;
  if (context->nativeRangeSync && context->nativeRangeSync->tracksStores())
    return;
  // The writers so far went uncounted: its first import copies everything
  // (NativeRangeSync::configure). One still running would stay uncounted
  // after its bracket began, so while the generated schedule runs, the range
  // sync waits for the run's next step; until then every import copies
  // everything.
  if (context->nativeScheduleRunActive)
    context->nativeRangeSyncDeferred = true;
  else if (context->nativeSchedulePlan)
    installNativeRangeSyncUnlocked(context, context->nativeSchedulePlan);
}

void installDeferredNativeRangeSyncUnlocked(
    talos_rt_context *context) noexcept {
  if (!context->nativeRangeSyncDeferred)
    return;
  context->nativeRangeSyncDeferred = false;
  if (context->nativeSchedulePlan)
    installNativeRangeSyncUnlocked(context, context->nativeSchedulePlan);
}

bool importNativeRootInitializerPlanesUnlocked(talos_rt_context *context) {
  if (!context || !context->nativeStateValue ||
      (!context->nativeStateUnknown && !context->twoState()))
    return true;
  if (!context->execution ||
      context->nativeStateBitCount < context->execution->state_bit_count)
    return false;
  // IEEE 1800-2017 Clause 31.7 conditions are sampled when the monitored
  // event is published. Native root initialization deliberately stores
  // directly into the generated planes without publishing transitions, so
  // mirror that one-time initialized state into the canonical runtime plane
  // before any spawned timing-check coordinator can observe an event.
  return importNativeStatePlanesUnlocked(context, context->nativeStateValue,
                                         context->nativeStateUnknown,
                                         context->execution->state_bit_count);
}

#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(_WIN32)
/// Copies the canonical unknown plane into `unknown`, the plane the unknown
/// summary describes. Only the roots over a 64-bit word whose bits the copy
/// changes can change their summary state, so only those are marked. A block
/// of words that already matches is neither copied nor marked.
static void copyCanonicalUnknownUnlocked(const talos_rt_context *context,
                                         uint8_t *unknown, uint64_t bitCount) {
  const auto *source =
      reinterpret_cast<const uint8_t *>(context->stateUnknown.data());
  size_t byteCount = static_cast<size_t>((bitCount + 7) / 8);
  if (!context->nativeUnknownSummary) {
    std::memcpy(unknown, source, byteCount);
    return;
  }
  uint64_t words = (bitCount + 63) / 64, run = UINT64_MAX;
  auto close = [&](uint64_t word) {
    if (run != UINT64_MAX)
      markNativeUnknownRangeUnlocked(context, run * 64,
                                     std::min(word * 64, bitCount) - run * 64);
    run = UINT64_MAX;
  };
  for (uint64_t begin = 0; begin < words; begin += 64) {
    uint64_t end = std::min(words, begin + 64);
    size_t first = begin * 8, last = std::min<size_t>(end * 8, byteCount);
    if (!std::memcmp(unknown + first, source + first, last - first)) {
      close(begin);
      continue;
    }
    for (uint64_t word = begin; word != end; ++word) {
      uint64_t bits = std::min<uint64_t>(64, bitCount - word * 64);
      uint64_t mask = bits == 64 ? ~uint64_t{0} : (uint64_t{1} << bits) - 1;
      uint64_t current = 0, next = 0;
      std::memcpy(&current, unknown + word * 8, (bits + 7) / 8);
      std::memcpy(&next, source + word * 8, (bits + 7) / 8);
      if ((current ^ next) & mask) {
        if (run == UINT64_MAX)
          run = word;
      } else {
        close(word);
      }
    }
    std::memcpy(unknown + first, source + first, last - first);
  }
  close(words);
}
#endif

bool exportNativeStatePlanesUnlocked(const talos_rt_context *context,
                                     uint8_t *value, uint8_t *unknown,
                                     uint64_t bitCount) {
  if (!validNativeStatePlanesUnlocked(context, value, unknown, bitCount))
    return false;
  if (context->stateValue.shared())
    return true;
  // The generated planes now equal the canonical planes; nothing written
  // before is stale. A writer still running is copied by the next import.
  if (NativeRangeSync *sync = context->nativeRangeSync.get();
      sync && context->nativeSchedulePlan &&
      value == context->nativeSchedulePlan->state_value &&
      unknown == context->nativeSchedulePlan->state_unknown &&
      bitCount == sync->bitCount())
    sync->synchronized();
  size_t byteCount = static_cast<size_t>((bitCount + 7) / 8);
#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(_WIN32)
  if (!unknown || !context->stateUnknown.data())
    markNativeUnknownAllUnlocked(context);
  if (byteCount != 0) {
    std::memcpy(value, context->stateValue.data(), byteCount);
    if (unknown) {
      if (context->stateUnknown.data())
        copyCanonicalUnknownUnlocked(context, unknown, bitCount);
      else
        std::memset(unknown, 0, byteCount);
    }
    if (bitCount % 8 != 0) {
      uint8_t mask = static_cast<uint8_t>((1u << (bitCount % 8)) - 1);
      value[byteCount - 1] &= mask;
      if (unknown)
        unknown[byteCount - 1] &= mask;
    }
  }
#else
  markNativeUnknownAllUnlocked(context);
  std::fill_n(value, byteCount, uint8_t{0});
  if (unknown)
    std::fill_n(unknown, byteCount, uint8_t{0});
  for (uint64_t bit = 0; bit != bitCount; ++bit) {
    uint64_t mask = uint64_t{1} << (bit % 64);
    setByteBit(value, bit, (context->stateValue[bit / 64] & mask) != 0);
    setByteBit(unknown, bit, (context->stateUnknown[bit / 64] & mask) != 0);
  }
#endif
  return true;
}

bool reconcileNativeRootToPlanesUnlocked(
    const talos_rt_context *context, const talos_rt_native_schedule_plan *plan,
    uint32_t id) {
  if (!context || !plan ||
      !validNativeStatePlanesUnlocked(context, plan->state_value,
                                      plan->state_unknown,
                                      plan->state_bit_count))
    return false;
  const NativeStaticState *state = findNativeStaticState(context, id);
  if (!state || state->bitOffset > plan->state_bit_count ||
      state->bitWidth > plan->state_bit_count - state->bitOffset)
    return false;
  for (uint64_t local = 0; local < state->bitWidth; local += 64) {
    uint64_t absolute = state->bitOffset + local;
    uint64_t width = std::min<uint64_t>(64, state->bitWidth - local);
    uint64_t oldUnknown = loadPackedBytes(plan->state_unknown, absolute, width);
    uint64_t newUnknown =
        loadPackedBits(context->stateUnknown, absolute, width);
    // IEEE 1800-2023 6.8, 9.4.2: a runtime write may already have replaced
    // the shared unknown bits. Conservatively invalidate unknown bits and
    // request rechecking known bits rather than retaining a stale proof.
    if (context->stateUnknown.shared())
      oldUnknown = ~newUnknown;
    storePackedBytes(plan->state_value, absolute, width,
                     loadPackedBits(context->stateValue, absolute, width));
    storePackedBytes(plan->state_unknown, absolute, width, newUnknown);
    markNativeUnknownBitsUnlocked(context, absolute, width, newUnknown);
    // Notify only actual canonical changes, before any dependent execution.
    // IEEE 1800-2023 6.8/9.4.2: recovery is a real X/Z-to-known transition;
    // it must also make a cached failed proof eligible for rechecking.
    publishNativeKnownnessChangeUnlocked(plan, absolute, width, oldUnknown,
                                         newUnknown);
  }
  return true;
}

bool importGeneratedPlanesUnlocked(talos_rt_context *context) {
  // IEEE 1800-2023 4.5, 38.36: with SAIF, coverage or a VPI observer the
  // runtime reads and publishes its own planes, which the generated code does
  // not write. Shared planes need nothing.
  const talos_rt_native_schedule_plan *plan =
      context ? context->nativeSchedulePlan : nullptr;
  if (!plan || plan->state_bit_count == 0 || context->stateValue.shared())
    return true;
  return reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) &&
         importNativeStatePlanesUnlocked(context, plan->state_value,
                                         plan->state_unknown,
                                         plan->state_bit_count);
}

// A selected word can straddle clean and dirty roots, including aliases.
// Copy only clean bits. A range read neither reconciles dirty roots nor
// consumes any NativeRangeSync marks: suspended writers can still have
// pending stores elsewhere and running writers can store again on return.
void refreshCleanStateRangeUnlocked(talos_rt_context *context,
                                    const uint8_t *value,
                                    const uint8_t *unknown, uint64_t offset,
                                    uint64_t width) {
  if (context->stateValue.shared())
    return;
  const uint64_t end = offset + width;
  while (offset < end) {
    const uint64_t count = std::min<uint64_t>(64, end - offset);
    uint64_t dirty = 0;
    if (context->nativeScheduleDirtyRootsPresent) {
      auto protect = [&](const auto &roots) {
        for (uint32_t id : roots) {
          const auto *root = findNativeStaticState(context, id);
          if (!root)
            continue;
          const uint64_t first = std::max(offset, root->bitOffset);
          const uint64_t last =
              std::min(offset + count, root->bitOffset + root->bitWidth);
          if (first < last)
            dirty |= packedWidthMask(last - first) << (first - offset);
        }
      };
      protect(context->nativeScheduleTransientDirtyRoots);
      protect(context->nativeSchedulePersistentDirtyRoots);
    }
    auto refresh = [&](CanonicalPlane &plane, const uint8_t *source) {
      uint64_t bits = loadPackedBytes(source, offset, count);
      if (dirty)
        bits = (bits & ~dirty) | (loadPackedBits(plane, offset, count) & dirty);
      storePackedBits(plane, offset, count, bits);
    };
    if (dirty != packedWidthMask(count)) {
      refresh(context->stateValue, value);
      refresh(context->stateUnknown, unknown);
    }
    offset += count;
  }
}

// Timers in both scheduler loops can precede the next import, even after a
// silent generated clock edge. Reads and initial watch snapshots need the
// current simulation value (IEEE 1800-2023 38.15, 38.36.1, lrm-2023.txt:
// 71845-71849, 74040-74048). A lease takes over publication, but splitting
// an already private image copies nothing. Materialize its requested range
// here, under the mutex, even if the lease began inside this callback.
const talos_rt_native_schedule_plan *
selectCanonicalReadPlanesUnlocked(talos_rt_context *context, uint64_t offset,
                                  uint64_t width) {
  const auto *plan = directStateReadPlanUnlocked(context);
  if (!plan)
    return nullptr;
  if (context->vpiObservationDemand ||
      context->nativeScheduleDirtyRootsPresent) {
    refreshCleanStateRangeUnlocked(context, plan->state_value,
                                   plan->state_unknown, offset, width);
    return nullptr;
  }
  // A null unknown plane in a two-state plan represents all zeros.
  return plan;
}

// IEEE 1800-2023 38.34, 9.4.2: a VPI put compares with the object's current
// value, and a deposit then hands its whole root back to the generated planes
// (talos_rt_aot_external_deposit_unlocked). Bound generated planes hold the
// current value of every clean root. While the runtime keeps a copy of its
// own (a VPI observer, SAIF or coverage), that copy can be older than a
// generated store, so the write first takes its clean roots from the
// generated planes. A write that marks a root dirty leaves its current value
// in the runtime copy. A watch alone does not change that authority: the
// publishing barrier must read any earlier staged generated NBA from the
// generated planes (10.4.2, 38.36.1, lrm-2023.txt:16255-16258, 74042-74048).
void refreshCleanRootsFromGeneratedPlanesUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth,
    const talos_rt_native_schedule_plan *plan) {
  if (!context || !context->execution || context->stateValue.shared())
    return;
  const uint64_t stateBitCount = context->execution->state_bit_count;
  if (!bitWidth || bitOffset > stateBitCount ||
      bitWidth > stateBitCount - bitOffset)
    return;
  if (!plan && !hasBoundNativeStatePlanes(context, stateBitCount))
    return;

  // Each root intersects the original selection, so their union with it
  // is one interval. Include even bits without a static handle, and visit
  // aliased bits just once. Never expand the search to adjacent roots.
  const uint64_t end = bitOffset + bitWidth;
  uint64_t first = bitOffset, last = end;
  auto include = [&](uint64_t begin, uint64_t limit) {
    if (begin < end && bitOffset < limit && limit <= stateBitCount) {
      first = std::min(first, begin);
      last = std::max(last, limit);
    }
  };
  if (!context->nativeStaticStateRangesValid) {
    for (const auto &entry : context->nativeStaticStates) {
      const auto &state = entry.second;
      include(state.bitOffset, state.bitOffset + state.bitWidth);
    }
  } else {
    const auto &ranges = context->nativeStaticStateRanges;
    auto upper = std::lower_bound(
        ranges.begin(), ranges.end(), end,
        [](const NativeStaticStateRange &range, uint64_t limit) {
          return range.bitOffset < limit;
        });
    while (upper != ranges.begin()) {
      const auto &range = *--upper;
      if (range.prefixEnd <= bitOffset)
        break;
      include(range.bitOffset, range.bitEnd);
    }
  }
  refreshCleanStateRangeUnlocked(
      context, plan ? plan->state_value : context->nativeStateValue,
      plan ? plan->state_unknown : context->nativeStateUnknown, first,
      last - first);
}

bool reconcileNativeDirtyRootsToPlanesUnlocked(
    const talos_rt_context *context,
    const talos_rt_native_schedule_plan *plan) {
  if (!context || !plan)
    return false;
  for (uint32_t id : context->nativeScheduleTransientDirtyRoots)
    if (!reconcileNativeRootToPlanesUnlocked(context, plan, id))
      return false;
  for (uint32_t id : context->nativeSchedulePersistentDirtyRoots)
    if (!reconcileNativeRootToPlanesUnlocked(context, plan, id))
      return false;
  return true;
}

bool nativeMaskIntersectsRange(const std::vector<uint64_t> &mask,
                               uint64_t bitOffset, uint64_t bitWidth) {
  if (bitWidth == 0 || bitOffset > UINT64_MAX - bitWidth)
    return false;
  uint64_t end = bitOffset + bitWidth;
  uint64_t firstLimb = bitOffset / 64;
  uint64_t lastLimb = (end - 1) / 64;
  if (firstLimb >= mask.size())
    return false;
  // Most updates touch a single word. A force or assign elsewhere in
  // the design need not make them scan a range (10.6.1, 10.6.2).
  if (firstLimb == lastLimb)
    return ((mask[firstLimb] >> (bitOffset % 64)) &
            packedWidthMask(bitWidth)) != 0;
  lastLimb = std::min<uint64_t>(lastLimb, mask.size() - 1);
  for (uint64_t limb = firstLimb; limb <= lastLimb; ++limb) {
    uint64_t selected = UINT64_MAX;
    if (limb == firstLimb)
      selected &= UINT64_MAX << (bitOffset % 64);
    if (limb == (end - 1) / 64 && end % 64 != 0)
      selected &= (uint64_t{1} << (end % 64)) - 1;
    if ((mask[limb] & selected) != 0)
      return true;
  }
  return false;
}

void talos_rt_sync_native_state_range_unlocked(talos_rt_context *context,
                                               uint64_t begin, uint64_t width) {
  if (!context || !context->nativeStateValue ||
      (!context->nativeStateUnknown && !context->twoState()) ||
      begin >= context->nativeStateBitCount)
    return;
  uint64_t end = begin + std::min(width, context->nativeStateBitCount - begin);
  const auto *plan = context->nativeSchedulePlan;
  for (uint64_t bit = begin; bit != end;) {
    uint64_t count = std::min<uint64_t>(64, end - bit);
    uint64_t oldUnknown =
        loadPackedBytes(context->nativeStateUnknown, bit, count);
    uint64_t newUnknown = loadPackedBits(context->stateUnknown, bit, count);
    if (context->stateUnknown.shared())
      oldUnknown = ~newUnknown;
    // Capture the delta before overwriting the native plane. A later deposit
    // reconciliation sees the new plane already and cannot recover this loss
    // of knownness (IEEE 1800-2023 6.8 and 38.34).
    if (plan && plan->state_unknown == context->nativeStateUnknown)
      publishNativeKnownnessChangeUnlocked(plan, bit, count, oldUnknown,
                                           newUnknown);
    storePackedBytes(context->nativeStateValue, bit, count,
                     loadPackedBits(context->stateValue, bit, count));
    storePackedBytes(context->nativeStateUnknown, bit, count, newUnknown);
    markNativeUnknownBitsUnlocked(context, bit, count, newUnknown);
    bit += count;
  }
}

bool storeNativeScheduleStateUnlocked(talos_rt_context *context,
                                      uint64_t bitOffset, uint64_t bitWidth,
                                      uint64_t value, uint64_t unknown,
                                      std::optional<uint64_t> previousUnknown) {
  if (!context || bitWidth == 0 || bitWidth > 64)
    return false;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (plan && plan->state_bit_count != 0) {
    if (!plan->state_value || (!plan->state_unknown && !context->twoState()) ||
        bitOffset > plan->state_bit_count ||
        bitWidth > plan->state_bit_count - bitOffset)
      return false;
  }

  // The generated coroutine plane can remain bound while bytecode owns the
  // canonical state (or while another native tier owns the schedule plan).
  // Keep that mirror coherent at every shared commit point so later sampled
  // reads, coverage reference formals, and tier handoffs cannot observe an
  // older value.
  if (context->nativeStateValue || context->nativeStateUnknown ||
      context->nativeStateBitCount != 0) {
    if (!context->nativeStateValue ||
        (!context->nativeStateUnknown && !context->twoState()) ||
        bitOffset > context->nativeStateBitCount ||
        bitWidth > context->nativeStateBitCount - bitOffset)
      return false;
  }

  if (plan && plan->state_bit_count != 0) {
    // LRM 6.11.2, 38.34: invalidate/recover proofs for actual X/Z changes.
    // NBA commits can supply the plane captured before writing canonical
    // storage. Other shared-plane callers may already have overwritten it,
    // so retain their conservative invalidation/recheck behavior.
    uint64_t oldUnknown =
        previousUnknown ? *previousUnknown
        : context->stateUnknown.shared()
            ? ~unknown
            : loadPackedBytes(plan->state_unknown, bitOffset, bitWidth);
    publishNativeKnownnessChangeUnlocked(plan, bitOffset, bitWidth, oldUnknown,
                                         unknown);
    storePackedBytes(plan->state_value, bitOffset, bitWidth, value);
    storePackedBytes(plan->state_unknown, bitOffset, bitWidth, unknown);
  }
  if (context->nativeStateValue || context->nativeStateUnknown ||
      context->nativeStateBitCount != 0) {
    if (!plan || context->nativeStateValue != plan->state_value)
      storePackedBytes(context->nativeStateValue, bitOffset, bitWidth, value);
    if (!plan || context->nativeStateUnknown != plan->state_unknown)
      storePackedBytes(context->nativeStateUnknown, bitOffset, bitWidth,
                       unknown);
  }
  markNativeUnknownBitsUnlocked(context, bitOffset, bitWidth, unknown);
  return true;
}

namespace {

bool staticOverrideRange(talos_rt_context *context, uint64_t handle,
                         uint64_t width, uint64_t &absolute) {
  uint32_t id = 0;
  int64_t offset = 0;
  if (!decodeNativeStatic(handle, id, offset) || offset < 0)
    return false;
  auto found = context->nativeStaticStates.find(id);
  if (found == context->nativeStaticStates.end() ||
      static_cast<uint64_t>(offset) > found->second.bitWidth ||
      width > found->second.bitWidth - static_cast<uint64_t>(offset))
    return false;
  absolute = found->second.bitOffset + static_cast<uint64_t>(offset);
  return context->execution &&
         absolute <= context->execution->state_bit_count &&
         width <= context->execution->state_bit_count - absolute &&
         context->stateValue.size() ==
             (context->execution->state_bit_count + 63) / 64 &&
         context->stateUnknown.size() == context->stateValue.size();
}

} // namespace

void talos_rt_claim_override_range_unlocked(
    talos_rt_context *context, uint64_t begin, uint64_t width, bool assign,
    uint64_t owner, std::vector<uint64_t> &retiredOwners) {
  auto &owners =
      assign ? context->dynamicAssignOwners : context->dynamicForceOwners;
  for (uint64_t offset = 0; offset != width; ++offset) {
    uint64_t bit = begin + offset;
    auto previous = owners.find(bit);
    if (previous != owners.end() && previous->second != owner)
      retiredOwners.push_back(previous->second);
    if (owner != 0)
      owners[bit] = owner;
    else if (previous != owners.end())
      owners.erase(previous);
  }
}

void talos_rt_release_override_range_unlocked(
    talos_rt_context *context, uint64_t begin, uint64_t width, bool assign,
    std::vector<uint64_t> &retiredOwners) {
  talos_rt_claim_override_range_unlocked(context, begin, width, assign, 0,
                                         retiredOwners);
}

void talos_rt_release_reevaluated_bits_unlocked(talos_rt_context *context,
                                                uint64_t begin,
                                                uint64_t width) {
  for (uint64_t bit = begin; bit != begin + width; ++bit) {
    if (!context->isOverridden(/*assign=*/false, bit))
      continue;
    const uint64_t limb = bit / 64, mask = uint64_t{1} << (bit % 64);
    const bool evaluated =
        context->isOverridden(/*assign=*/true, bit)
            ? context->dynamicAssignOwners.count(bit) != 0
            : limb < context->continuousMask.size() &&
                  (context->continuousMask[limb] & mask) != 0;
    if (evaluated)
      context->clearForceBits(limb, mask);
  }
}

bool talos_rt_override_owner_matches_unlocked(const talos_rt_context *context,
                                              uint64_t bit, bool assign,
                                              uint64_t owner) {
  const auto &owners =
      assign ? context->dynamicAssignOwners : context->dynamicForceOwners;
  auto found = owners.find(bit);
  return found != owners.end() && found->second == owner;
}

talos_rt_status
talos_rt_retire_override_owners(talos_rt_context *context,
                                std::vector<uint64_t> retiredOwners) {
  std::sort(retiredOwners.begin(), retiredOwners.end());
  retiredOwners.erase(std::unique(retiredOwners.begin(), retiredOwners.end()),
                      retiredOwners.end());
  for (uint64_t owner : retiredOwners) {
    if (owner == 0)
      continue;
    {
      ContextMutexLock lock(context);
      auto stillOwned = [&](const auto &owners) {
        return std::any_of(
            owners.begin(), owners.end(),
            [&](const auto &entry) { return entry.second == owner; });
      };
      if (stillOwned(context->dynamicForceOwners) ||
          stillOwned(context->dynamicAssignOwners))
        continue;
      bool managedOwned = false;
      for (const auto &[identity, fields] : context->managedOverrides) {
        (void)identity;
        for (const auto &[offset, state] : fields) {
          (void)offset;
          managedOwned |= state.forceActive && state.forceOwner == owner;
          managedOwned |= state.assignActive && state.assignOwner == owner;
          if (managedOwned)
            break;
        }
        if (managedOwned)
          break;
      }
      if (managedOwned)
        continue;
    }
    talos_rt_process_control_disposition disposition =
        TALOS_RT_PROCESS_CONTROL_CONTINUE;
    talos_rt_status status = talos_rt_v1_process_control(
        context, owner, TALOS_RT_PROCESS_CONTROL_KILL, &disposition);
    if (status != TALOS_RT_OK && status != TALOS_RT_INVALID_HANDLE)
      return status;
  }
  return TALOS_RT_OK;
}

bool talos_rt_publish_native_signal_transition_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    const uint8_t *oldValue, const uint8_t *oldUnknown, const uint8_t *newValue,
    const uint8_t *newUnknown, bool indexedExternalDeposit,
    bool establishesOverride) {
  uint64_t sequence = 0;
  // The exact static-AOT deposit path delivers the static fanout table alone
  // and returns before the ordinary native publisher. Take it only when that
  // table is the object's sole consumer. A runtime-owned process of a
  // runtime-calendar plan keeps an ordinary subscription, and must be
  // scheduled by the same update (IEEE 1800-2023 4.5, 9.4.2;
  // lrm-2023.txt:3797-3799, 14752-14753). So must coverage, SAIF, clocking,
  // conditional and observer consumers, which the ordinary publisher records
  // at the same commit point.
  if (indexedExternalDeposit &&
      talos_rt_transition_unconsumed_unlocked(context, stableID) &&
      publishStaticAOTSignalTransitionUnlocked(context, stableID, bitWidth,
                                               changed, posedge, negedge,
                                               &sequence, true)) {
    talos_rt_invalidate_signal_snapshots_unlocked(context, stableID, bitWidth);
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return context->schedulerStatus == TALOS_RT_OK;
  }
  return publishNativeSignalTransitionUnlocked(
      context, stableID, bitWidth, changed, posedge, negedge, oldValue,
      oldUnknown, newValue, newUnknown, establishesOverride);
}

static talos_rt_status
nativeOverride(talos_rt_context *context, uint8_t *globalValue,
               uint8_t *globalUnknown, uint64_t globalBitCount, uint64_t handle,
               uint64_t bitWidth, uint32_t descriptorKind, uint32_t assign,
               bool dynamic, uint64_t ownerProcess, bool claim,
               const uint8_t *value, const uint8_t *unknown) {
  if (!context || !globalValue || (!globalUnknown && !context->twoState()) ||
      !value || bitWidth == 0 || bitWidth > UINT64_MAX - 7 || assign > 1 ||
      (dynamic && ownerProcess == 0) ||
      (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE &&
       descriptorKind != TALOS_RT_DESCRIPTOR_NET) ||
      (assign && descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE) ||
      !context->execution ||
      context->execution->state_bit_count != globalBitCount)
    return TALOS_RT_INVALID_ARGUMENT;
  context->managedValueOverridePossible.store(true, std::memory_order_relaxed);
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint64_t absolute = 0;
    std::vector<uint64_t> retiredOwners;
    uint64_t byteCount = (bitWidth + 7) / 8;
    if (byteCount > std::numeric_limits<size_t>::max())
      return TALOS_RT_INVALID_ARGUMENT;
    if (descriptorKind == TALOS_RT_DESCRIPTOR_NET) {
      {
        ContextMutexLock lock(context);
        if (!staticOverrideRange(context, handle, bitWidth, absolute))
          return TALOS_RT_INVALID_HANDLE;
      }
      talos_rt_status status = TALOS_RT_OK;
      if (!dynamic || claim) {
        status = talos_rt_force_design_nets(context, absolute, bitWidth, value,
                                            unknown);
        if (status == TALOS_RT_OK) {
          ContextMutexLock lock(context);
          for (uint64_t offset = 0; offset != bitWidth; ++offset)
            talos_rt_claim_override_range_unlocked(
                context,
                talos_rt_canonical_net_bit_unlocked(context, absolute + offset),
                1, assign != 0, dynamic ? ownerProcess : 0, retiredOwners);
        }
      } else {
        uint64_t offset = 0;
        while (offset != bitWidth) {
          {
            ContextMutexLock lock(context);
            while (offset != bitWidth &&
                   !talos_rt_override_owner_matches_unlocked(
                       context,
                       talos_rt_canonical_net_bit_unlocked(context,
                                                           absolute + offset),
                       assign != 0, ownerProcess))
              ++offset;
          }
          if (offset == bitWidth)
            break;
          uint64_t runBegin = offset;
          {
            ContextMutexLock lock(context);
            while (offset != bitWidth &&
                   talos_rt_override_owner_matches_unlocked(
                       context,
                       talos_rt_canonical_net_bit_unlocked(context,
                                                           absolute + offset),
                       assign != 0, ownerProcess))
              ++offset;
          }
          uint64_t runWidth = offset - runBegin;
          std::vector<uint8_t> runValue(static_cast<size_t>((runWidth + 7) / 8),
                                        0);
          std::vector<uint8_t> runUnknown(
              static_cast<size_t>((runWidth + 7) / 8), 0);
          for (uint64_t bit = 0; bit != runWidth; ++bit) {
            setByteBit(runValue.data(), bit, byteBit(value, runBegin + bit));
            if (unknown)
              setByteBit(runUnknown.data(), bit,
                         byteBit(unknown, runBegin + bit));
          }
          status = talos_rt_force_design_nets(
              context, absolute + runBegin, runWidth, runValue.data(),
              unknown ? runUnknown.data() : nullptr);
          if (status != TALOS_RT_OK)
            break;
        }
      }
      if (status != TALOS_RT_OK)
        return status;
      return talos_rt_retire_override_owners(context, std::move(retiredOwners));
    }
    // Keep both values and their X/Z bits until the transition has
    // been published (4.9.2). A word needs no allocation on each update.
    uint8_t word[4 * sizeof(uint64_t)]{};
    std::vector<uint8_t> wide;
    if (byteCount > sizeof(uint64_t)) {
      if (byteCount > std::numeric_limits<size_t>::max() / 4)
        return TALOS_RT_INVALID_ARGUMENT;
      wide.resize(static_cast<size_t>(byteCount) * 4);
    }
    uint8_t *oldValue = wide.empty() ? word : wide.data();
    uint8_t *oldUnknown = oldValue + byteCount;
    uint8_t *publishedValue = oldUnknown + byteCount;
    uint8_t *publishedUnknown = publishedValue + byteCount;
    {
      ContextMutexLock lock(context);
      if (!staticOverrideRange(context, handle, bitWidth, absolute))
        return TALOS_RT_INVALID_HANDLE;
      if (!dynamic || claim) {
        talos_rt_claim_override_range_unlocked(
            context, absolute, bitWidth, assign != 0,
            dynamic ? ownerProcess : 0, retiredOwners);
        if (context->proceduralSpecifyPaths)
          context->cancelProceduralTarget(absolute, bitWidth);
      }
      size_t limbs = context->stateValue.size();
      if (assign) {
        if (context->assignMask.empty()) {
          context->assignMask.assign(limbs, 0);
          context->assignValue.assign(limbs, 0);
          if (context->twoState())
            context->assignUnknown.assignZero(limbs);
          else
            context->assignUnknown.assign(limbs, 0);
        }
      } else if (context->forceMask.empty()) {
        context->forceMask.assign(limbs, 0);
      }
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        uint64_t destination = absolute + bit;
        uint64_t mask = uint64_t{1} << (destination % 64);
        uint64_t limb = destination / 64;
        bool oldV = (context->stateValue[limb] & mask) != 0;
        bool oldU = (context->stateUnknown[limb] & mask) != 0;
        bool nextV = byteBit(value, bit);
        bool nextU = unknown && byteBit(unknown, bit);
        setByteBit(oldValue, bit, oldV);
        setByteBit(oldUnknown, bit, oldU);
        if (dynamic && !claim &&
            !talos_rt_override_owner_matches_unlocked(
                context, destination, assign != 0, ownerProcess)) {
          setByteBit(publishedValue, bit, oldV);
          setByteBit(publishedUnknown, bit, oldU);
          continue;
        }
        if (assign) {
          context->setAssignBits(limb, mask);
          context->assignValue[limb] = nextV
                                           ? context->assignValue[limb] | mask
                                           : context->assignValue[limb] & ~mask;
          context->assignUnknown[limb] =
              nextU ? context->assignUnknown[limb] | mask
                    : context->assignUnknown[limb] & ~mask;
          if (limb < context->forceMask.size() &&
              (context->forceMask[limb] & mask) != 0) {
            nextV = oldV;
            nextU = oldU;
          }
        } else {
          context->setForceBits(limb, mask);
        }
        context->stateValue[limb] = nextV ? context->stateValue[limb] | mask
                                          : context->stateValue[limb] & ~mask;
        context->stateUnknown[limb] = nextU
                                          ? context->stateUnknown[limb] | mask
                                          : context->stateUnknown[limb] & ~mask;
        setByteBit(globalValue, destination, nextV);
        setByteBit(globalUnknown, destination, nextU);
        setByteBit(publishedValue, bit, nextV);
        setByteBit(publishedUnknown, bit, nextU);
      }
      talos_rt_aot_external_write_range_unlocked(context, absolute, bitWidth,
                                                 true);
    }
    publishOverrideTransition(context, handle, bitWidth, oldValue, oldUnknown,
                              publishedValue, publishedUnknown);
    return talos_rt_retire_override_owners(context, std::move(retiredOwners));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_native_override(talos_rt_context *context, uint8_t *globalValue,
                            uint8_t *globalUnknown, uint64_t globalBitCount,
                            uint64_t handle, uint64_t bitWidth,
                            uint32_t descriptorKind, uint32_t assign,
                            const uint8_t *value, const uint8_t *unknown) {
  return nativeOverride(context, globalValue, globalUnknown, globalBitCount,
                        handle, bitWidth, descriptorKind, assign, false, 0,
                        true, value, unknown);
}

extern "C" talos_rt_status talos_rt_v1_native_dynamic_override(
    talos_rt_context *context, uint8_t *globalValue, uint8_t *globalUnknown,
    uint64_t globalBitCount, uint64_t handle, uint64_t bitWidth,
    uint32_t descriptorKind, uint32_t assign, uint64_t ownerProcess,
    uint32_t claim, const uint8_t *value, const uint8_t *unknown) {
  if (claim > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  return nativeOverride(context, globalValue, globalUnknown, globalBitCount,
                        handle, bitWidth, descriptorKind, assign, true,
                        ownerProcess, claim != 0, value, unknown);
}

extern "C" talos_rt_status talos_rt_v1_native_release_override(
    talos_rt_context *context, uint8_t *globalValue, uint8_t *globalUnknown,
    uint64_t globalBitCount, uint64_t handle, uint64_t bitWidth,
    uint32_t descriptorKind, uint32_t kind) {
  const bool assign = kind == TALOS_RT_DB_OVERRIDE_ASSIGN;
  const bool reevaluated = kind == TALOS_RT_DB_OVERRIDE_REEVALUATED;
  if (!context || !globalValue || (!globalUnknown && !context->twoState()) ||
      bitWidth == 0 || bitWidth > UINT64_MAX - 7 ||
      (kind != TALOS_RT_DB_OVERRIDE_FORCE && !assign && !reevaluated) ||
      (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE &&
       descriptorKind != TALOS_RT_DESCRIPTOR_NET) ||
      ((assign || reevaluated) &&
       descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE) ||
      !context->execution ||
      context->execution->state_bit_count != globalBitCount)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint64_t absolute = 0;
    std::vector<uint64_t> retiredOwners;
    uint64_t byteCount = (bitWidth + 7) / 8;
    if (byteCount > std::numeric_limits<size_t>::max())
      return TALOS_RT_INVALID_ARGUMENT;
    if (descriptorKind == TALOS_RT_DESCRIPTOR_NET) {
      {
        ContextMutexLock lock(context);
        if (!staticOverrideRange(context, handle, bitWidth, absolute))
          return TALOS_RT_INVALID_HANDLE;
        for (uint64_t offset = 0; offset != bitWidth; ++offset)
          talos_rt_release_override_range_unlocked(
              context,
              talos_rt_canonical_net_bit_unlocked(context, absolute + offset),
              1, assign != 0, retiredOwners);
      }
      talos_rt_status status =
          talos_rt_release_design_nets(context, absolute, bitWidth);
      if (status != TALOS_RT_OK)
        return status;
      return talos_rt_retire_override_owners(context, std::move(retiredOwners));
    }
    if (reevaluated) {
      ContextMutexLock lock(context);
      if (!staticOverrideRange(context, handle, bitWidth, absolute))
        return TALOS_RT_INVALID_HANDLE;
      talos_rt_release_reevaluated_bits_unlocked(context, absolute, bitWidth);
      return TALOS_RT_OK;
    }
    std::vector<uint8_t> oldValue(static_cast<size_t>(byteCount), 0);
    std::vector<uint8_t> oldUnknown(static_cast<size_t>(byteCount), 0);
    std::vector<uint8_t> publishedValue(static_cast<size_t>(byteCount), 0);
    std::vector<uint8_t> publishedUnknown(static_cast<size_t>(byteCount), 0);
    bool changed = false;
    {
      ContextMutexLock lock(context);
      if (!staticOverrideRange(context, handle, bitWidth, absolute))
        return TALOS_RT_INVALID_HANDLE;
      talos_rt_release_override_range_unlocked(context, absolute, bitWidth,
                                               assign != 0, retiredOwners);
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        uint64_t destination = absolute + bit;
        uint64_t mask = uint64_t{1} << (destination % 64);
        uint64_t limb = destination / 64;
        bool oldV = (context->stateValue[limb] & mask) != 0;
        bool oldU = (context->stateUnknown[limb] & mask) != 0;
        setByteBit(oldValue.data(), bit, oldV);
        setByteBit(oldUnknown.data(), bit, oldU);
        bool nextV = oldV, nextU = oldU;
        const bool released = context->isOverridden(assign, destination);
        if (released) {
          if (assign)
            context->clearAssignBits(limb, mask);
          else
            context->clearForceBits(limb, mask);
        }
        bool forced = limb < context->forceMask.size() &&
                      (context->forceMask[limb] & mask) != 0;
        bool assigned = limb < context->assignMask.size() &&
                        (context->assignMask[limb] & mask) != 0;
        bool retained = limb < context->continuousMask.size() &&
                        (context->continuousMask[limb] & mask) != 0;
        if (released && !forced && (assigned || retained)) {
          if (assigned) {
            nextV = (context->assignValue[limb] & mask) != 0;
            nextU = (context->assignUnknown[limb] & mask) != 0;
          } else {
            nextV = (context->continuousValue[limb] & mask) != 0;
            nextU = (context->continuousUnknown[limb] & mask) != 0;
          }
          context->stateValue[limb] = nextV ? context->stateValue[limb] | mask
                                            : context->stateValue[limb] & ~mask;
          context->stateUnknown[limb] =
              nextU ? context->stateUnknown[limb] | mask
                    : context->stateUnknown[limb] & ~mask;
          setByteBit(globalValue, destination, nextV);
          setByteBit(globalUnknown, destination, nextU);
          markNativeUnknownBitsUnlocked(context, destination, 1, nextU);
          changed |= oldV != nextV || oldU != nextU;
        }
        setByteBit(publishedValue.data(), bit, nextV);
        setByteBit(publishedUnknown.data(), bit, nextU);
      }
      talos_rt_aot_release_range_unlocked(context, absolute, bitWidth);
    }
    if (changed)
      publishOverrideTransition(context, handle, bitWidth, oldValue.data(),
                                oldUnknown.data(), publishedValue.data(),
                                publishedUnknown.data());
    return talos_rt_retire_override_owners(context, std::move(retiredOwners));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

static void applyClockConditionPublicationView(talos_rt_context *context,
                                               uint64_t handle,
                                               uint64_t bitWidth,
                                               bool unknownPlane,
                                               uint8_t *outValue) {
  // IEEE 1800-2017 31.7 samples a computed condition in the controlled
  // event. Merge only the bits that its captured load actually requests from
  // this publication's post-transition plane. This is constant-storage and
  // O(capture width), rather than copying a potentially huge primary vector
  // for every timing check; ordinary loads leave on the first branch above.
  for (uint64_t bit = 0; bit != bitWidth; ++bit) {
    bool value = false;
    bool unknown = false;
    if (talos_rt_read_clock_condition_publication_bit_unlocked(
            context, handle, bit, value, unknown))
      setByteBit(outValue, bit, unknownPlane ? unknown : value);
  }
}

extern "C" talos_rt_status talos_rt_v1_native_state_load_plane(
    talos_rt_context *context, const uint8_t *globalPlane,
    uint64_t globalBitCount, uint64_t handle, uint64_t bitWidth,
    uint32_t unknownPlane, uint32_t fallback, uint8_t *outValue) {
  if (!context || (!globalPlane && !(unknownPlane && context->twoState())) ||
      !outValue || bitWidth == 0 || bitWidth > UINT64_MAX - 7 ||
      unknownPlane > 1 || fallback > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (byteCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  if (unknownPlane && context->twoState()) {
    std::memset(outValue, 0, static_cast<size_t>(byteCount));
    return TALOS_RT_OK;
  }
  std::memset(outValue, fallback ? UINT8_MAX : 0,
              static_cast<size_t>(byteCount));
  auto maskPadding = [&] {
    if (uint32_t remainder = static_cast<uint32_t>(bitWidth % 8))
      outValue[byteCount - 1] &= static_cast<uint8_t>((1u << remainder) - 1);
  };
  if (handle == UINT64_MAX) {
    maskPadding();
    return TALOS_RT_OK;
  }
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint32_t id = 0;
    int64_t offset = 0;
    if (decodeNativeAutomatic(handle, id, offset)) {
      auto found = context->nativeAutomaticStates.find(id);
      if (found == context->nativeAutomaticStates.end()) {
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
        return TALOS_RT_INVALID_HANDLE;
      }
      const NativeAutomaticState &state = found->second;
      if (state.managedRootRegistered) {
        if (unknownPlane != 0 || offset != 0 || bitWidth != 64)
          return TALOS_RT_INVALID_HANDLE;
        talos_rt_managed_word_v1 word =
            talos_rt_managed_word_from_object(state.managedValue);
        std::memcpy(outValue, &word, sizeof(word));
        return TALOS_RT_OK;
      }
      const std::vector<uint8_t> &plane =
          unknownPlane ? state.unknown : state.value;
      // In-bounds views copy whole words (two-tier B5): task arguments and
      // fork locals are automatic states read on every access.
      if (offset >= 0 && static_cast<uint64_t>(offset) <= state.bitWidth &&
          bitWidth <= state.bitWidth - static_cast<uint64_t>(offset) &&
          !plane.empty() &&
          (static_cast<uint64_t>(offset) + bitWidth + 7) / 8 <= plane.size()) {
        for (uint64_t bit = 0; bit < bitWidth; bit += 64) {
          uint64_t width = std::min<uint64_t>(64, bitWidth - bit);
          storePackedBytes(outValue, bit, width,
                           loadPackedBytes(plane.data(),
                                           static_cast<uint64_t>(offset) + bit,
                                           width));
        }
        maskPadding();
        return TALOS_RT_OK;
      }
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        int64_t source = 0;
        if (addHandleOffset(offset, bit, source) && source >= 0 &&
            static_cast<uint64_t>(source) < state.bitWidth && !plane.empty())
          setByteBit(outValue, bit,
                     byteBit(plane.data(), static_cast<uint64_t>(source)));
      }
      maskPadding();
      return TALOS_RT_OK;
    }
    uint64_t rootOffset = 0;
    uint64_t rootWidth = 0;
    int64_t globalOffset = 0;
    talos_rt_status rangeStatus = resolveCheckedNativePackedRangeUnlocked(
        context, handle, globalBitCount, rootOffset, rootWidth, globalOffset);
    if (rangeStatus != TALOS_RT_OK) {
      context->schedulerStatus = rangeStatus;
      return rangeStatus;
    }
    // A bound canonical plane and its generated view can be the same storage.
    // With no publication overlay, copy an in-bounds slice directly. Clipped
    // ranges retain the configured fallback bits, and an observer of an
    // intermediate publication keeps its source-order view (7.4.1, 9.4.2).
    const auto &shared =
        unknownPlane ? context->stateUnknown : context->stateValue;
    if (shared.shared() &&
        globalPlane == reinterpret_cast<const uint8_t *>(shared.data()) &&
        context->execution &&
        context->execution->state_bit_count == globalBitCount &&
        shared.size() == (globalBitCount + 63) / 64 &&
        !(context->observerForcesCanonicalPlane &&
          context->conditionPublication) &&
        globalOffset >= 0 && uint64_t(globalOffset) <= rootWidth &&
        bitWidth <= rootWidth - uint64_t(globalOffset)) {
      uint64_t source = rootOffset + uint64_t(globalOffset);
      if (source % 8 == 0 && bitWidth % 8 == 0) {
        std::memmove(outValue, globalPlane + source / 8,
                     static_cast<size_t>(byteCount));
        return TALOS_RT_OK;
      }
      if (bitWidth <= 64) {
        uint64_t value = loadPackedBits(shared, source, bitWidth);
        if (byteCount == 1)
          *outValue = static_cast<uint8_t>(value);
        else
          storePackedSpan(outValue, byteCount, value);
        return TALOS_RT_OK;
      }
    }
    // Native-only generic execution does not import generated initializers
    // into the canonical image. Bytecode, an explicit native-plane binding,
    // or an observer request makes that image authoritative for reads.
    bool layoutMatches = context->execution &&
                         context->execution->state_bit_count == globalBitCount;
    bool canonical =
        layoutMatches && (executionHasBytecodeState(context) ||
                          hasBoundNativeStatePlanes(context, globalBitCount) ||
                          context->observerForcesCanonicalPlane);
    const CanonicalPlane *canonicalPlane = nullptr;
    if (canonical) {
      canonicalPlane =
          unknownPlane ? &context->stateUnknown : &context->stateValue;
      if (canonicalPlane->size() != (globalBitCount + 63) / 64)
        return TALOS_RT_INVALID_DESIGN;
    }
    // A generated native schedule owns the current planes. Its unwatched
    // writes need not update the canonical mirror before an event sampler
    // reads another root. Use the owned plane, then apply the publication
    // overlay below. An unrelated native buffer still uses canonical state.
    const auto *plan = context->nativeSchedulePlan;
    bool ownedGeneratedPlane =
        plan && plan->state_bit_count == globalBitCount &&
        globalPlane == (unknownPlane ? plan->state_unknown : plan->state_value);
    // A generic native activation owns its generated plane. If planes
    // are bound, identify that plane by address and preserve an explicit
    // canonical observer read. A bytecode caller can pass the same address
    // while its newer reference value is still in the canonical image.
    bool nativeGeneric =
        layoutMatches && !plan && context->activeNativeProcess &&
        context->activeNativeProcess->tier == TALOS_RT_TIER_NATIVE;
    if (nativeGeneric) {
      if (hasBoundNativeStatePlanes(context, globalBitCount))
        nativeGeneric =
            !context->observerForcesCanonicalPlane &&
            globalPlane == (unknownPlane ? context->nativeStateUnknown
                                         : context->nativeStateValue);
      else
        nativeGeneric = !executionHasBytecodeState(context);
    }
    bool readGlobalPlane =
        !canonical || ownedGeneratedPlane || nativeGeneric ||
        (!context->observerForcesCanonicalPlane && isStaticControlAOT(context));
    // IEEE 1800-2023 7.4.1: packed arrays are contiguous vectors. Wide packed
    // roots use the same plane layout as scalars. Avoid a bit
    // loop for ordinary in-bounds reads (large RTL arrays exercise this on
    // every activation). Keep the override/publication view below for reads
    // whose source is selected per bit.
    if (bitWidth > 64 && globalOffset >= 0 &&
        static_cast<uint64_t>(globalOffset) <= rootWidth &&
        bitWidth <= rootWidth - static_cast<uint64_t>(globalOffset) &&
        !context->overridesActive() &&
        !(context->observerForcesCanonicalPlane &&
          context->conditionPublication)) {
      uint64_t source = rootOffset + static_cast<uint64_t>(globalOffset);
      for (uint64_t bit = 0; bit < bitWidth; bit += 64) {
        uint64_t width = std::min<uint64_t>(64, bitWidth - bit);
        uint64_t value =
            readGlobalPlane
                ? loadPackedBytes(globalPlane, source + bit, width)
                : loadPackedBits(*canonicalPlane, source + bit, width);
        storePackedBytes(outValue, bit, width, value);
      }
      maskPadding();
      return TALOS_RT_OK;
    }
    // Scalar in-bounds reads take one word (two-tier B5): from the global
    // plane, or from the canonical plane with the override overlay. Without
    // canonical state readGlobalPlane holds, which is all the bit loop below
    // would read.
    if (bitWidth <= 64 && globalOffset >= 0 &&
        static_cast<uint64_t>(globalOffset) <= rootWidth &&
        bitWidth <= rootWidth - static_cast<uint64_t>(globalOffset)) {
      uint64_t source = rootOffset + static_cast<uint64_t>(globalOffset);
      uint64_t value;
      if (readGlobalPlane) {
        value = loadPackedBytes(globalPlane, source, bitWidth);
      } else {
        value = loadPackedBits(*canonicalPlane, source, bitWidth);
        uint64_t overrideMask = 0;
        if (!context->forceMask.empty())
          overrideMask |= loadPackedBits(context->forceMask, source, bitWidth);
        if (!context->assignMask.empty())
          overrideMask |= loadPackedBits(context->assignMask, source, bitWidth);
        if (overrideMask)
          value =
              (value & ~overrideMask) |
              (loadPackedBytes(globalPlane, source, bitWidth) & overrideMask);
      }
      for (uint64_t byte = 0; byte != byteCount; ++byte)
        outValue[byte] = static_cast<uint8_t>(value >> (byte * 8));
      if (context->observerForcesCanonicalPlane &&
          context->conditionPublication)
        applyClockConditionPublicationView(context, handle, bitWidth,
                                           unknownPlane != 0, outValue);
      maskPadding();
      return TALOS_RT_OK;
    }
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      int64_t coordinate = 0;
      if (addHandleOffset(globalOffset, bit, coordinate) && coordinate >= 0 &&
          static_cast<uint64_t>(coordinate) < rootWidth) {
        uint64_t source = rootOffset + static_cast<uint64_t>(coordinate);
        uint64_t sourceMask = uint64_t{1} << (source % 64);
        bool overridden =
            (source / 64 < context->forceMask.size() &&
             (context->forceMask[source / 64] & sourceMask) != 0) ||
            (source / 64 < context->assignMask.size() &&
             (context->assignMask[source / 64] & sourceMask) != 0);
        setByteBit(
            outValue, bit,
            readGlobalPlane || overridden
                ? byteBit(globalPlane, source)
                : (((*canonicalPlane)[source / 64] >> (source % 64)) & 1) != 0);
      }
    }
    if (context->observerForcesCanonicalPlane && context->conditionPublication)
      applyClockConditionPublicationView(context, handle, bitWidth,
                                         unknownPlane != 0, outValue);
    maskPadding();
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

static talos_rt_status nativeStateStorePlane(
    talos_rt_context *context, uint8_t *globalPlane, uint64_t globalBitCount,
    uint64_t handle, uint64_t bitWidth, uint32_t unknownPlane,
    const uint8_t *value, uint8_t *outChanged, bool continuous) {
  if (!context || (!globalPlane && !(unknownPlane && context->twoState())) ||
      !value || !outChanged || bitWidth == 0 || bitWidth > UINT64_MAX - 7 ||
      unknownPlane > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (byteCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  *outChanged = 0;
  if (unknownPlane && context->twoState())
    return TALOS_RT_OK;
  if (handle == UINT64_MAX)
    return TALOS_RT_OK;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint32_t id = 0;
    int64_t offset = 0;
    const bool automatic = decodeNativeAutomatic(handle, id, offset);
    // IEEE 1800-2023 4.4.2.9: the Postponed region writes no net or variable.
    // The activation of a display that runs in it still has variables of its
    // own.
    if (!automatic && talos_rt_runs_postponed(context))
      return talos_rt_refuse_postponed(context, "changes a variable or net");
    if (automatic) {
      auto found = context->nativeAutomaticStates.find(id);
      if (found == context->nativeAutomaticStates.end()) {
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
        return TALOS_RT_INVALID_HANDLE;
      }
      NativeAutomaticState &state = found->second;
      if (state.managedRootRegistered) {
        if (unknownPlane != 0 || offset != 0 || bitWidth != 64)
          return TALOS_RT_INVALID_HANDLE;
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, value, sizeof(word));
        talos_rt_object_v1 *managed = talos_rt_object_from_managed_word(word);
        if (word != talos_rt_managed_word_from_object(managed))
          return TALOS_RT_INVALID_HANDLE;
        if (!talos_rt_managed_object_belongs_to(context, managed))
          return TALOS_RT_INVALID_HANDLE;
        *outChanged = managed != state.managedValue;
        state.managedValue = managed;
        return TALOS_RT_OK;
      }
      std::vector<uint8_t> &plane = unknownPlane ? state.unknown : state.value;
      if (plane.empty())
        return TALOS_RT_INVALID_HANDLE;
      // In-bounds views write whole words (two-tier B5).
      if (offset >= 0 && static_cast<uint64_t>(offset) <= state.bitWidth &&
          bitWidth <= state.bitWidth - static_cast<uint64_t>(offset) &&
          (static_cast<uint64_t>(offset) + bitWidth + 7) / 8 <= plane.size()) {
        for (uint64_t bit = 0; bit < bitWidth; bit += 64) {
          uint64_t width = std::min<uint64_t>(64, bitWidth - bit);
          uint64_t destination = static_cast<uint64_t>(offset) + bit;
          uint64_t next = loadPackedBytes(value, bit, width);
          *outChanged |=
              loadPackedBytes(plane.data(), destination, width) != next;
          storePackedBytes(plane.data(), destination, width, next);
        }
        return TALOS_RT_OK;
      }
      for (uint64_t bit = 0; bit != bitWidth; ++bit) {
        int64_t coordinate = 0;
        if (!addHandleOffset(offset, bit, coordinate) || coordinate < 0 ||
            static_cast<uint64_t>(coordinate) >= state.bitWidth)
          continue;
        uint64_t destination = static_cast<uint64_t>(coordinate);
        bool old = byteBit(plane.data(), destination);
        bool next = byteBit(value, bit);
        *outChanged |= old != next;
        setByteBit(plane.data(), destination, next);
      }
      return TALOS_RT_OK;
    }
    uint64_t rootOffset = 0;
    uint64_t rootWidth = 0;
    int64_t globalOffset = 0;
    talos_rt_status rangeStatus = resolveCheckedNativePackedRangeUnlocked(
        context, handle, globalBitCount, rootOffset, rootWidth, globalOffset);
    if (rangeStatus != TALOS_RT_OK) {
      context->schedulerStatus = rangeStatus;
      return rangeStatus;
    }
    // Writes mirror canonical state only after it has an authoritative image.
    // A native observer uses canonical reads, so its bookkeeping writes must
    // follow the same authority rule even without a bytecode image/binding.
    bool canonical = context->execution &&
                     context->execution->state_bit_count == globalBitCount &&
                     (executionHasBytecodeState(context) ||
                      hasBoundNativeStatePlanes(context, globalBitCount) ||
                      context->observerForcesCanonicalPlane);
    CanonicalPlane *canonicalPlane = nullptr;
    if (canonical) {
      canonicalPlane =
          unknownPlane ? &context->stateUnknown : &context->stateValue;
      if (canonicalPlane->size() != (globalBitCount + 63) / 64)
        return TALOS_RT_INVALID_DESIGN;
      if (continuous)
        context->ensureContinuousHistory();
      // Bound generated planes hold the current value of every clean root.
      // While the runtime keeps a copy of its own (a VPI observer, SAIF or
      // coverage), that copy is a mirror the next import refreshes and the
      // rejoin discards. A store addressed to the copy, by bytecode or an NBA
      // it queued, therefore stores the generated planes too; on the copy
      // alone it would be lost although the write has happened (IEEE
      // 1800-2023 4.5, 13.5.2).
      if (!canonicalPlane->shared() &&
          globalPlane == reinterpret_cast<uint8_t *>(canonicalPlane->data()) &&
          hasBoundNativeStatePlanes(context, globalBitCount))
        globalPlane = unknownPlane ? context->nativeStateUnknown
                                   : context->nativeStateValue;
    }
    // IEEE 1800-2023 6.11.2 and 9.4.2: a generic captured-handle store must
    // invalidate cached two-state proofs when it introduces X/Z, and permit
    // rechecking on recovery. Unlike a statically specialized store, its
    // compiler cannot name the destination proof roots. Capture the previous
    // native unknown bits before overwriting them; transition publication
    // still belongs to the caller after the complete value/unknown write.
    auto publishKnownness = [&](uint64_t destination, uint64_t width,
                                uint64_t next) {
      if (!unknownPlane)
        return;
      const auto *plan = context->nativeSchedulePlan;
      if (plan && plan->state_unknown == globalPlane) {
        uint64_t old = loadPackedBytes(globalPlane, destination, width);
        // The generated unknown bits are still the pre-store value here.
        // An unchanged X/Z footprint cannot invalidate a clean root.
        if (old == next &&
            (!context->nativeUnknownSummary ||
             context->nativeUnknownSummary->plane == globalPlane))
          return;
        publishNativeKnownnessChangeUnlocked(plan, destination, width, old,
                                             next);
      }
      markNativeUnknownBitsUnlocked(context, destination, width, next);
    };
    auto retain = [&](uint64_t destination, uint64_t width, uint64_t next) {
      auto &plane =
          unknownPlane ? context->continuousUnknown : context->continuousValue;
      storePackedBits(plane, destination, width, next);
      storePackedBits(context->continuousMask, destination, width,
                      packedWidthMask(width));
    };
    // IEEE 1800-2023 9.4.2: an event observes a change in the expression's
    // value. Keep one changed result for the complete write: its caller
    // publishes one transition, even for a multi-word payload. This changes
    // neither statement order (4.6(a)) nor NBA execution order (4.6(b)).
    // In-bounds wide writes, and every in-bounds write without canonical
    // state (whose bit loop below neither retains continuous values nor skips
    // overridden bits), take whole words (two-tier B5).
    if (globalOffset >= 0 && static_cast<uint64_t>(globalOffset) <= rootWidth &&
        bitWidth <= rootWidth - static_cast<uint64_t>(globalOffset) &&
        (!canonical || (bitWidth > 64 && !context->overridesActive()))) {
      uint64_t destination = rootOffset + static_cast<uint64_t>(globalOffset);
      for (uint64_t bit = 0; bit < bitWidth; bit += 64) {
        uint64_t width = std::min<uint64_t>(64, bitWidth - bit);
        uint64_t next = loadPackedBytes(value, bit, width);
        uint64_t old =
            canonical
                ? loadPackedBits(*canonicalPlane, destination + bit, width)
                : loadPackedBytes(globalPlane, destination + bit, width);
        *outChanged |= old != next;
        if (canonical && continuous)
          retain(destination + bit, width, next);
        publishKnownness(destination + bit, width, next);
        storePackedBytes(globalPlane, destination + bit, width, next);
        if (canonical)
          storePackedBits(*canonicalPlane, destination + bit, width, next);
      }
      return TALOS_RT_OK;
    }
    if (canonical && bitWidth <= 64 && globalOffset >= 0 &&
        static_cast<uint64_t>(globalOffset) <= rootWidth &&
        bitWidth <= rootWidth - static_cast<uint64_t>(globalOffset)) {
      uint64_t destination = rootOffset + static_cast<uint64_t>(globalOffset);
      bool masked =
          (!context->forceMask.empty() &&
           (loadPackedBits(context->forceMask, destination, bitWidth) != 0 ||
            // A held VPI put (38.34) allocates forceMask too.
            (!context->netDepositHolds.empty() &&
             loadPackedBits(context->netDepositWatchMask, destination,
                            bitWidth) != 0))) ||
          (!context->assignMask.empty() &&
           loadPackedBits(context->assignMask, destination, bitWidth) != 0);
      uint64_t next = 0;
      for (uint64_t byte = 0; byte != byteCount; ++byte)
        next |= uint64_t{value[byte]} << (byte * 8);
      next &= packedWidthMask(bitWidth);
      if (continuous)
        retain(destination, bitWidth, next);
      if (!masked) {
        uint64_t old =
            isStaticControlAOT(context)
                ? loadPackedBytes(globalPlane, destination, bitWidth)
                : loadPackedBits(*canonicalPlane, destination, bitWidth);
        *outChanged = old != next;
        publishKnownness(destination, bitWidth, next);
        storePackedBytes(globalPlane, destination, bitWidth, next);
        storePackedBits(*canonicalPlane, destination, bitWidth, next);
        return TALOS_RT_OK;
      }
    }
    // The design bits this store writes, clipped to its root.
    const __int128 storeFirst = std::max<__int128>(globalOffset, 0);
    const __int128 storeLast = std::min<__int128>(
        static_cast<__int128>(globalOffset) + bitWidth, rootWidth);
    const uint64_t storeBegin = rootOffset + static_cast<uint64_t>(storeFirst);
    const uint64_t storeEnd =
        rootOffset + static_cast<uint64_t>(std::max(storeLast, storeFirst));
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      int64_t coordinate = 0;
      if (!addHandleOffset(globalOffset, bit, coordinate) || coordinate < 0 ||
          static_cast<uint64_t>(coordinate) >= rootWidth)
        continue;
      uint64_t destination = rootOffset + static_cast<uint64_t>(coordinate);
      uint64_t destinationMask = uint64_t{1} << (destination % 64);
      bool forced =
          destination / 64 < context->forceMask.size() &&
          (context->forceMask[destination / 64] & destinationMask) != 0;
      bool assigned =
          destination / 64 < context->assignMask.size() &&
          (context->assignMask[destination / 64] & destinationMask) != 0;
      bool next = byteBit(value, bit);
      if (canonical && continuous) {
        auto &retained = unknownPlane ? context->continuousUnknown
                                      : context->continuousValue;
        auto retainedLimb = retained[destination / 64];
        retainedLimb = next ? retainedLimb | destinationMask
                            : retainedLimb & ~destinationMask;
        context->continuousMask[destination / 64] |= destinationMask;
      }
      // IEEE 1800-2023 38.34: a held put on a net also keeps its bits until
      // a driver of the net changes.
      bool held = canonical && !context->netDepositHolds.empty() &&
                  talos_rt_net_deposit_holds_unlocked(context, destination,
                                                      storeBegin, storeEnd);
      if (canonical && (forced || assigned || held))
        continue;
      bool old =
          canonical
              ? (((*canonicalPlane)[destination / 64] >> (destination % 64)) &
                 1) != 0
              : byteBit(globalPlane, destination);
      *outChanged |= old != next;
      publishKnownness(destination, 1, next);
      setByteBit(globalPlane, destination, next);
      if (canonical) {
        uint64_t mask = uint64_t{1} << (destination % 64);
        auto limb = (*canonicalPlane)[destination / 64];
        limb = next ? limb | mask : limb & ~mask;
      }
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

extern "C" talos_rt_status talos_rt_v1_native_state_store_plane(
    talos_rt_context *context, uint8_t *globalPlane, uint64_t globalBitCount,
    uint64_t handle, uint64_t bitWidth, uint32_t unknownPlane,
    const uint8_t *value, uint8_t *outChanged) {
  return nativeStateStorePlane(context, globalPlane, globalBitCount, handle,
                               bitWidth, unknownPlane, value, outChanged,
                               false);
}

extern "C" talos_rt_status talos_rt_v1_native_state_store_continuous_plane(
    talos_rt_context *context, uint8_t *globalPlane, uint64_t globalBitCount,
    uint64_t handle, uint64_t bitWidth, uint32_t unknownPlane,
    const uint8_t *value, uint8_t *outChanged) {
  return nativeStateStorePlane(context, globalPlane, globalBitCount, handle,
                               bitWidth, unknownPlane, value, outChanged, true);
}

extern "C" void *talos_rt_v1_aggregate_buffer_allocate(uint64_t size) {
  void *buffer = size > SIZE_MAX ? nullptr : std::malloc(size);
  if (!buffer) {
    std::fprintf(stderr, "talos: out of memory for a value of %llu bytes\n",
                 static_cast<unsigned long long>(size));
    std::abort();
  }
  return buffer;
}

extern "C" void talos_rt_v1_aggregate_buffer_release(void *buffer) {
  std::free(buffer);
}
