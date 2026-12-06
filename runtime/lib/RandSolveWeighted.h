//===- RandSolveWeighted.h - Exact distribution metadata ------------------===//

#pragma once

#include "talos/Runtime/Runtime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace talos::runtime {

struct WeightedInterval {
  struct Captures {
    uint32_t lower;
    uint32_t upper;
  };

  uint64_t lower = 0;
  // Zero is the complete 64-bit domain, whose count is 2^64.
  uint64_t cardinality = 0;
  std::optional<Captures> captures;
};

struct WeightedItem {
  uint64_t identity;
  uint32_t weightCapture;
  bool perRange;
  std::vector<WeightedInterval> intervals;
  bool isDefault = false;
  bool expressionWeight = false;
};

struct WeightedGroup {
  // An expression target has no assignment field; its value is exported by
  // END_DIST_TARGET_BIT and targetOffset is zero on the wire.
  uint32_t targetOffset;
  unsigned width;
  uint32_t constraintBlock;
  // UINT32_MAX denotes a hard distribution.
  uint32_t softPriority;
  bool isSigned;
  bool expressionTarget;
  bool hasExpressionBounds = false;
  std::vector<WeightedItem> items;
};

/// Parse the raw mass policy independently of host packing and endianness.
/// The caller supplies only this footer's bytes, excluding later sections.
inline bool parseWeightedGroups(const uint8_t *bytes, size_t size,
                                uint32_t aggregateWidth, uint32_t captureCount,
                                std::vector<WeightedGroup> &groups) {
  auto read16 = [](const uint8_t *p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
  };
  auto read32 = [](const uint8_t *p) {
    uint32_t value = 0;
    for (unsigned byte = 0; byte != 4; ++byte)
      value |= uint32_t(p[byte]) << (byte * 8);
    return value;
  };
  auto read64 = [](const uint8_t *p) {
    uint64_t value = 0;
    for (unsigned byte = 0; byte != 8; ++byte)
      value |= uint64_t(p[byte]) << (byte * 8);
    return value;
  };
  if (size < TALOS_RT_RANDOM_DIST_HEADER_SIZE)
    return false;
  uint32_t count = read32(bytes);
  uint32_t records = read32(bytes + 4);
  if (count == 0 || count > records ||
      records != (size - TALOS_RT_RANDOM_DIST_HEADER_SIZE) /
                     TALOS_RT_RANDOM_DIST_RECORD_SIZE ||
      (size - TALOS_RT_RANDOM_DIST_HEADER_SIZE) %
              TALOS_RT_RANDOM_DIST_RECORD_SIZE !=
          0)
    return false;
  groups.assign(count, {});
  std::vector<std::unordered_map<uint64_t, size_t>> items(count);
  const uint8_t *record = bytes + TALOS_RT_RANDOM_DIST_HEADER_SIZE;
  for (uint32_t index = 0; index != records;
       ++index, record += TALOS_RT_RANDOM_DIST_RECORD_SIZE) {
    uint32_t groupIndex = read32(record);
    uint32_t block = read32(record + 4);
    uint32_t offset = read32(record + 8);
    unsigned width = read16(record + 12);
    unsigned soft = read16(record + 14);
    uint64_t lower = read64(record + 16);
    uint64_t cardinality = read64(record + 24);
    uint64_t identity = read64(record + 32);
    uint32_t capture = read32(record + 40);
    uint32_t flags = read32(record + 44);
    bool expressionTarget =
        (flags & TALOS_RT_RANDOM_DIST_EXPRESSION_TARGET) != 0;
    if (groupIndex >= count || width == 0 || width > 64 ||
        (expressionTarget
             ? offset != 0
             : offset > aggregateWidth || width > aggregateWidth - offset) ||
        (block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 && block >= 64) ||
        capture >= captureCount || !(flags & TALOS_RT_RANDOM_DIST_RAW_WEIGHT) ||
        (flags &
         ~(TALOS_RT_RANDOM_DIST_RAW_WEIGHT | TALOS_RT_RANDOM_DIST_PER_RANGE |
           TALOS_RT_RANDOM_DIST_TARGET_SIGNED |
           TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL |
           TALOS_RT_RANDOM_DIST_DEFAULT_COMPLEMENT |
           TALOS_RT_RANDOM_DIST_EXPRESSION_WEIGHT |
           TALOS_RT_RANDOM_DIST_EXPRESSION_TARGET)))
      return false;
    uint64_t mask = width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
    bool captured = (flags & TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL) != 0;
    bool isDefault = (flags & TALOS_RT_RANDOM_DIST_DEFAULT_COMPLEMENT) != 0;
    if (captured ? lower >= captureCount || cardinality >= captureCount
                 : lower > mask ||
                       (cardinality == 0 ? width != 64 || lower != 0
                                         : cardinality - 1 > mask - lower))
      return false;
    bool signedTarget = (flags & TALOS_RT_RANDOM_DIST_TARGET_SIGNED) != 0;
    bool perRange = (flags & TALOS_RT_RANDOM_DIST_PER_RANGE) != 0;
    bool expressionWeight =
        (flags & TALOS_RT_RANDOM_DIST_EXPRESSION_WEIGHT) != 0;
    if ((captured && !perRange) ||
        (isDefault &&
         (captured || !perRange || lower != 0 || cardinality != mask + 1)))
      return false;
    WeightedGroup &group = groups[groupIndex];
    uint32_t softPriority = soft == 0 ? UINT32_MAX : soft - 1;
    if (group.items.empty()) {
      group.targetOffset = offset;
      group.width = width;
      group.constraintBlock = block;
      group.softPriority = softPriority;
      group.isSigned = signedTarget;
      group.expressionTarget = expressionTarget;
    } else if (group.targetOffset != offset || group.width != width ||
               group.constraintBlock != block ||
               group.softPriority != softPriority ||
               group.isSigned != signedTarget ||
               group.expressionTarget != expressionTarget) {
      return false;
    }
    auto [found, inserted] =
        items[groupIndex].try_emplace(identity, group.items.size());
    if (inserted) {
      if (isDefault &&
          std::any_of(group.items.begin(), group.items.end(),
                      [](const WeightedItem &item) { return item.isDefault; }))
        return false;
      group.items.push_back(
          {identity, capture, perRange, {}, isDefault, expressionWeight});
    } else if (!perRange ||
               group.items[found->second].weightCapture != capture ||
               !group.items[found->second].perRange || isDefault ||
               group.items[found->second].isDefault ||
               group.items[found->second].expressionWeight !=
                   expressionWeight) {
      return false;
    }
    auto &intervals = group.items[found->second].intervals;
    if (captured) {
      intervals.push_back(
          {0, 0,
           WeightedInterval::Captures{uint32_t(lower), uint32_t(cardinality)}});
    } else {
      intervals.push_back({lower, cardinality, std::nullopt});
    }
  }
  for (const WeightedGroup &group : groups)
    if (group.items.empty())
      return false;
  return true;
}

/// Resolve captured endpoints and the default complement after captures have
/// been laid out. The reader returns the unsigned value of a 64-bit capture.
template <typename ReadCapture>
inline bool resolveWeightedIntervals(WeightedGroup &group,
                                     ReadCapture readCapture) {
  uint64_t mask =
      group.width == 64 ? UINT64_MAX : (uint64_t{1} << group.width) - 1;
  std::vector<std::pair<uint64_t, uint64_t>> explicitIntervals;
  WeightedItem *defaultItem = nullptr;
  for (WeightedItem &item : group.items) {
    if (item.isDefault) {
      defaultItem = &item;
      continue;
    }
    std::vector<WeightedInterval> resolved;
    for (const WeightedInterval &interval : item.intervals) {
      uint64_t lower = interval.lower;
      uint64_t upper = lower + interval.cardinality - 1;
      if (interval.captures) {
        if (!readCapture(interval.captures->lower, lower) ||
            !readCapture(interval.captures->upper, upper) || lower > mask ||
            upper > mask)
          return false;
        if (upper < lower)
          continue;
      }
      resolved.push_back({lower, upper - lower + 1, std::nullopt});
      explicitIntervals.emplace_back(lower, upper);
    }
    item.intervals = std::move(resolved);
  }
  if (!defaultItem)
    return true;
  std::sort(explicitIntervals.begin(), explicitIntervals.end());
  defaultItem->intervals.clear();
  uint64_t next = 0;
  bool exhausted = false;
  for (auto [lower, upper] : explicitIntervals) {
    if (next < lower)
      defaultItem->intervals.push_back({next, lower - next, std::nullopt});
    if (upper == mask) {
      exhausted = true;
      break;
    }
    next = std::max(next, upper + 1);
  }
  if (!exhausted)
    defaultItem->intervals.push_back({next, mask - next + 1, std::nullopt});
  return true;
}

} // namespace talos::runtime
