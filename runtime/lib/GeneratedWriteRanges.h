//===- GeneratedWriteRanges.h - Bits generated code may write ---*- C++ -*-===//
//
// The bits of the static roots that the generated executors and NBA commits
// of an installed plan may write. While the generated clock loop owns the
// calendar, such a write reaches no runtime subscription, so before the loop
// takes ownership the runtime looks for a live waiter on any of these bits.
// The table is built once per plan and read at every periodic re-entry, where
// most waiters watch a root without a row: one hash probe then answers.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_GENERATEDWRITERANGES_H
#define TALOS_RUNTIME_LIB_GENERATEDWRITERANGES_H

#include "FlatU64Table.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

class GeneratedWriteRanges {
public:
  void clear() {
    ranges.clear();
    roots.clear();
  }
  bool empty() const { return ranges.empty(); }

  /// Adds the bits [low, low + width) of static root `state`. Call finish()
  /// after the last addition.
  void add(uint32_t state, uint64_t low, uint64_t width) {
    ranges.push_back({state, low, end(low, width)});
  }

  /// Sorts the ranges, joins those that overlap or touch and indexes them by
  /// root.
  void finish() {
    std::sort(
        ranges.begin(), ranges.end(), [](const Range &lhs, const Range &rhs) {
          return std::tie(lhs.state, lhs.low) < std::tie(rhs.state, rhs.low);
        });
    size_t count = 0;
    for (const Range &range : ranges)
      if (count && ranges[count - 1].state == range.state &&
          range.low <= ranges[count - 1].end)
        ranges[count - 1].end = std::max(ranges[count - 1].end, range.end);
      else
        ranges[count++] = range;
    ranges.resize(count);
    for (size_t index = 0; index != count; ++index)
      roots.emplace(ranges[index].state, {index, index}).first->second.second =
          index + 1;
  }

  /// Whether generated code may write any of the bits [low, low + width) of
  /// `state`.
  bool overlaps(uint32_t state, uint64_t low, uint64_t width) const {
    auto root = roots.find(state);
    if (root == roots.end())
      return false;
    // The joined ranges of a root also ascend by their ends.
    auto last = ranges.begin() + root->second.second;
    auto found = std::partition_point(
        ranges.begin() + root->second.first, last,
        [low](const Range &range) { return range.end <= low; });
    return found != last && found->low < end(low, width);
  }

private:
  struct Range {
    uint32_t state;
    uint64_t low;
    uint64_t end;
  };

  static uint64_t end(uint64_t low, uint64_t width) {
    return width > UINT64_MAX - low ? UINT64_MAX : low + width;
  }

  std::vector<Range> ranges;
  /// The first and the past-the-end index in `ranges` for each root.
  talos::runtime::FlatU64Map<std::pair<size_t, size_t>> roots;
};

#endif // TALOS_RUNTIME_LIB_GENERATEDWRITERANGES_H
