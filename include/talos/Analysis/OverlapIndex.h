//===- OverlapIndex.h - Bit ranges found by overlap -------------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_OVERLAPINDEX_H
#define TALOS_ANALYSIS_OVERLAPINDEX_H

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <utility>

namespace talos::analysis {

/// Bit ranges of one object, each with a value, that are looked up by overlap.
/// The ranges are sorted by their first bit below a tree of the largest ends,
/// so a lookup costs a logarithmic number of steps for each range that it
/// finds and none for the others. No object has a bit UINT64_MAX, so the end of
/// a range always fits.
template <typename T> class OverlapIndex {
public:
  /// Adds a range. All ranges are added before the first lookup.
  void add(uint64_t low, uint64_t width, T value) {
    assert(ends.empty() && "the index is complete");
    if (width)
      entries.push_back({low, getEnd(low, width), std::move(value)});
  }
  void finish() {
    llvm::stable_sort(
        entries, [](const Entry &a, const Entry &b) { return a.low < b.low; });
    leaves = llvm::PowerOf2Ceil(std::max<size_t>(entries.size(), 1));
    ends.assign(2 * leaves, 0);
    for (auto [index, entry] : llvm::enumerate(entries))
      ends[leaves + index] = entry.end;
    for (size_t node = leaves; --node;)
      ends[node] = std::max(ends[2 * node], ends[2 * node + 1]);
  }
  /// Whether `matches` holds for a range that shares a bit with the given one,
  /// and for its value. A range that goes on after the last number ends there.
  bool any(uint64_t low, uint64_t width,
           llvm::function_ref<bool(uint64_t low, uint64_t width, const T &)>
               matches) const {
    return width &&
           visit(1, 0, leaves, low, getEnd(low, width), [&](size_t index) {
             const Entry &entry = entries[index];
             return matches(entry.low, entry.end - entry.low, entry.value);
           });
  }
  /// Removes the ranges that share a bit with the given one, and hands over
  /// each with its value. A client that needs each value once so never meets
  /// it again.
  void take(uint64_t low, uint64_t width,
            llvm::function_ref<void(uint64_t low, uint64_t width, T &)> use) {
    if (!width)
      return;
    llvm::SmallVector<size_t> found;
    visit(1, 0, leaves, low, getEnd(low, width), [&](size_t index) {
      found.push_back(index);
      return false;
    });
    for (size_t index : found) {
      size_t node = leaves + index;
      ends[node] = 0;
      while (node /= 2)
        ends[node] = std::max(ends[2 * node], ends[2 * node + 1]);
      Entry &entry = entries[index];
      use(entry.low, entry.end - entry.low, entry.value);
    }
  }

private:
  struct Entry {
    uint64_t low, end;
    T value;
  };
  static uint64_t getEnd(uint64_t low, uint64_t width) {
    return low + std::min(width, std::numeric_limits<uint64_t>::max() - low);
  }
  /// Calls `use` for each entry below `node` that overlaps [low, end), in
  /// order, until it returns true.
  bool visit(size_t node, size_t first, size_t count, uint64_t low,
             uint64_t end, llvm::function_ref<bool(size_t)> use) const {
    assert(!ends.empty() && "the index is not complete");
    if (first >= entries.size() || ends[node] <= low ||
        entries[first].low >= end)
      return false;
    if (count == 1)
      return use(first);
    count /= 2;
    return visit(2 * node, first, count, low, end, use) ||
           visit(2 * node + 1, first + count, count, low, end, use);
  }

  llvm::SmallVector<Entry, 0> entries;
  /// The largest end below each node; the children of node n are 2n and 2n+1.
  llvm::SmallVector<uint64_t, 0> ends;
  size_t leaves = 0;
};

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_OVERLAPINDEX_H
