//===- RealTransitions.h - Changes of real aggregate members -----*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_REALTRANSITIONS_H
#define TALOS_RUNTIME_LIB_REALTRANSITIONS_H

#include "BitRange.h"
#include "ProcessPacking.h"
#include "RuntimeInternal.h"

#include <utility>
#include <vector>

struct RealSpanAdjustment {
  bool addedNaN = false;
  bool unionNaN = false;
  bool clearedSignZero = false;
  std::pair<uint64_t, uint32_t> inlineSignZeros[4];
  uint32_t inlineSignZeroCount = 0;
  std::vector<std::pair<uint64_t, uint32_t>> extraSignZeros;

  bool hasExtras() const { return clearedSignZero || unionNaN; }

  void addSignZero(uint64_t bit, uint32_t width) {
    clearedSignZero = true;
    if (inlineSignZeroCount < 4)
      inlineSignZeros[inlineSignZeroCount++] = {bit, width};
    else
      extraSignZeros.emplace_back(bit, width);
  }

  template <typename Fn> bool forEachSignZero(Fn &&fn) const {
    for (uint32_t i = 0; i < inlineSignZeroCount; ++i)
      if (!fn(inlineSignZeros[i].first, inlineSignZeros[i].second))
        return false;
    for (const auto &entry : extraSignZeros)
      if (!fn(entry.first, entry.second))
        return false;
    return true;
  }
};

// Returns true as soon as `pred(bitOffset, bitWidth, flags)` returns true for
// any leaf in a validated real-span table.
template <typename Pred>
static bool anyRealSpanRange(const talos_rt_real_span_v1 *spans, uint32_t first,
                             uint32_t end, uint64_t baseOffset, Pred &&pred) {
  for (uint32_t i = first; i < end;) {
    const talos_rt_real_span_v1 &s = spans[i];
    if (s.bit_width == 0) {
      uint32_t bodyFirst = i + 1;
      uint32_t bodyEnd = bodyFirst + static_cast<uint32_t>(s.bit_offset);
      for (uint32_t r = 0; r < s.repeat_count; ++r)
        if (anyRealSpanRange(spans, bodyFirst, bodyEnd,
                             baseOffset + uint64_t{r} * s.bit_stride, pred))
          return true;
      i = bodyEnd;
      continue;
    }
    for (uint32_t r = 0; r < s.repeat_count; ++r)
      if (pred(baseOffset + s.bit_offset + uint64_t{r} * s.bit_stride,
               s.bit_width, s.flags))
        return true;
    ++i;
  }
  return false;
}

template <typename ReadNew>
static bool realSpansHaveNaN(const talos_rt_real_span_v1 *spans, uint32_t count,
                             ReadNew &&readNew) {
  return anyRealSpanRange(
      spans, 0, count, 0,
      [&](uint64_t bit, uint32_t width, uint16_t) {
        return realBitsAreNaN(readNew(bit, width), width);
      });
}

struct RealSliceChange {
  bool changed = false;
  bool realSignOnly = false;
};

// Classify a write to a single scalar real/shortreal value (IEEE 1800-2023
// 6.12, 9.4.2, 20.5).
static inline RealSliceChange
classifyRealScalarChange(const uint8_t *oldBytes, const uint8_t *newBytes,
                         uint32_t bitWidth, bool bytesChanged) {
  uint64_t newBits = loadPackedBytes(newBytes, 0, bitWidth);
  if (!bytesChanged)
    return {realBitsAreNaN(newBits, bitWidth), false};
  uint64_t oldBits = loadPackedBytes(oldBytes, 0, bitWidth);
  return {true, realBitsBothZero(oldBits, newBits, bitWidth)};
}

[[gnu::noinline]] static RealSliceChange classifyRealMultiSpanChange(
    const uint8_t *oldPlane, uint64_t oldBitOffset, const uint8_t *newValue,
    uint64_t bitWidth, const talos_rt_real_span_v1 *spans, uint32_t count) {
  bool hasZero = anyRealSpanRange(
      spans, 0, count, 0, [&](uint64_t b, uint32_t w, uint16_t flags) {
        return !(flags & TALOS_RT_REAL_SPAN_UNION) &&
               realBitsAreZero(loadPackedBytes(newValue, b, w), w);
      });
  if (!hasZero)
    return {true, false};
  std::vector<uint8_t> before((bitWidth + 7) / 8);
  talos::runtime::copyBitRange(before.data(), 0, oldPlane, oldBitOffset,
                               bitWidth);
  bool anySignFlip = false;
  forEachRealSpan(
      spans, count, [&](uint64_t b, uint32_t w, uint16_t flags) {
        if (flags & TALOS_RT_REAL_SPAN_UNION)
          return;
        uint64_t oldBits = loadPackedBytes(before.data(), b, w);
        uint64_t newBits = loadPackedBytes(newValue, b, w);
        if (oldBits != newBits && realBitsBothZero(oldBits, newBits, w)) {
          storePackedBytes(before.data(), b, w, newBits);
          anySignFlip = true;
        }
      });
  return {true,
          anySignFlip &&
              !talos::runtime::bitRangeDiffers(before.data(), 0, newValue,
                                               bitWidth)};
}

// Classify a write of `bitWidth` bits (`newValue` over `oldPlane` at
// `oldBitOffset`) whose real leaves are described by `spans[0..count)`
// (IEEE 1800-2023 6.12, 9.4.2, 20.5). `bytesChanged` tells whether the value
// plane differed bitwise.
static inline RealSliceChange classifyRealSliceChange(
    const uint8_t *oldPlane, uint64_t oldBitOffset, const uint8_t *newValue,
    uint64_t bitWidth, bool bytesChanged, const talos_rt_real_span_v1 *spans,
    uint32_t count) {
  if (!count)
    return {bytesChanged, false};
  if (!bytesChanged)
    return {realSpansHaveNaN(spans, count,
                             [&](uint64_t b, uint32_t w) {
                               return loadPackedBytes(newValue, b, w);
                             }),
            false};
  if (count == 1 && spans[0].repeat_count == 1 && spans[0].bit_offset == 0 &&
      spans[0].bit_width == bitWidth && !spans[0].flags) {
    uint64_t oldBits = loadPackedBytes(oldPlane, oldBitOffset, bitWidth);
    uint64_t newBits = loadPackedBytes(newValue, 0, bitWidth);
    return {true, realBitsBothZero(oldBits, newBits, bitWidth)};
  }
  return classifyRealMultiSpanChange(oldPlane, oldBitOffset, newValue, bitWidth,
                                     spans, count);
}

// Reconcile bitwise transition masks for real/shortreal spans inside an
// aggregate write (IEEE 1800-2023 6.12, 7.3, 9.4.2, 20.5):
// - Ordinary non-zero non-NaN values already match bitwise equality.
// - Repeated identical NaNs force a value change (or computed-waiter queue for
//   untagged unions so integer arms do not wake).
// - Sign-only flips between +0.0 and -0.0 in non-union fields are removed from
//   the value-change mask and published separately to bit-sensitive readers.
template <typename ReadNew>
static RealSpanAdjustment
reconcileRealTransitionSpans(const talos_rt_real_span_v1 *spans, uint32_t count,
                             ReadNew &&readNew, const uint8_t *stored,
                             uint8_t *changed, uint8_t *posedge,
                             uint8_t *negedge) {
  RealSpanAdjustment result;
  forEachRealSpan(
      spans, count, [&](uint64_t bit, uint32_t width, uint16_t flags) {
        uint64_t newBits = readNew(bit, width);
        if (!realBitsSpecial(newBits, width))
          return;
        if (stored && !anyPackedBits(stored, bit, width))
          return;
        uint64_t delta = loadPackedBytes(changed, bit, width);
        if (realBitsAreNaN(newBits, width)) {
          if (delta != 0)
            return;
          if (flags & TALOS_RT_REAL_SPAN_UNION) {
            result.unionNaN = true;
            return;
          }
          storePackedBytes(changed, bit, width, packedWidthMask(width));
          result.addedNaN = true;
          return;
        }
        if (flags & TALOS_RT_REAL_SPAN_UNION)
          return;
        uint64_t signMask = uint64_t{1} << (width - 1);
        if (delta == signMask) {
          storePackedBytes(changed, bit, width, 0);
          storePackedBytes(posedge, bit, width, 0);
          storePackedBytes(negedge, bit, width, 0);
          result.addSignZero(bit, width);
        }
      });
  return result;
}

template <typename ReadNew>
static bool publishRealSpanExtrasUnlocked(
    talos_rt_context *context, uint64_t handle,
    const talos_rt_real_span_v1 *spans, uint32_t count, ReadNew &&readNew,
    const uint8_t *stored, const uint8_t *changed,
    const RealSpanAdjustment &adj) {
  if (!adj.forEachSignZero([&](uint64_t bit, uint32_t width) {
        if (bit > static_cast<uint64_t>(INT64_MAX))
          return true;
        uint64_t spanHandle =
            nativeHandleOffset(handle, static_cast<int64_t>(bit));
        return spanHandle == UINT64_MAX ||
               talos_rt_publish_real_sign_occurrence_unlocked(context,
                                                              spanHandle, width);
      }))
    return false;
  if (!adj.unionNaN)
    return true;
  bool ok = true;
  forEachRealSpan(
      spans, count, [&](uint64_t bit, uint32_t width, uint16_t flags) {
        if (!ok || !(flags & TALOS_RT_REAL_SPAN_UNION) ||
            !realBitsAreNaN(readNew(bit, width), width) ||
            (stored && !anyPackedBits(stored, bit, width)) ||
            anyPackedBits(changed, bit, width) ||
            bit > static_cast<uint64_t>(INT64_MAX))
          return;
        uint64_t spanHandle =
            nativeHandleOffset(handle, static_cast<int64_t>(bit));
        if (spanHandle != UINT64_MAX)
          ok = talos_rt_queue_computed_waiters_unlocked(context, spanHandle,
                                                        width);
      });
  return ok;
}

#endif
