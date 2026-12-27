//===- NativeRangeSync.cpp - Stale words of separated planes --------------===//

#include "NativeRangeSync.h"
#include "talos/Runtime/StateMarks.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using talos::runtime::StateMarks;

static uint64_t planeBytes(uint64_t bits) {
  // As in materializeNativeStatePlanes, include the unaligned access guard.
  return (bits + 7) / 8 + sizeof(uint64_t);
}

void NativeRangeSync::bindMarks(uint8_t *storage, uint64_t bytes) {
  if (!storage || !bits || bytes != StateMarks::size(planeBytes(bits))) {
    disable();
    return;
  }
  marks = storage;
  invalidate();
}

void NativeRangeSync::configure(uint64_t bitCount) {
  marks = nullptr;
  bits = bitCount;
  words = (bitCount + 63) / 64;
  offsets.assign(1, 0);
  ranges.clear();
  pendingIn.assign(1, 0);
  pending.clear();
  marked.clear();
  marked.reserve(maximumMarkedRanges);
  actors.clear();
  nbaCommit = whole;
  std::fill(running.begin(), running.end(), whole);
  stale = otherwise;
}

void NativeRangeSync::adopt(NativeRangeSync &&next) noexcept {
  marks = next.marks;
  check = next.check;
  bits = next.bits;
  words = next.words;
  offsets = std::move(next.offsets);
  ranges = std::move(next.ranges);
  pendingIn = std::move(next.pendingIn);
  pending = std::move(next.pending);
  marked = std::move(next.marked);
  actors = std::move(next.actors);
  nbaCommit = next.nbaCommit;
  std::fill(running.begin(), running.end(), whole);
  stale = otherwise;
}

void NativeRangeSync::disable() noexcept {
  marks = nullptr;
  bits = 0;
  words = 0;
  // Footprint 0 (whole) keeps its entries; shrinking allocates nothing.
  offsets.erase(std::min(offsets.begin() + 1, offsets.end()), offsets.end());
  ranges.clear();
  pendingIn.erase(std::min(pendingIn.begin() + 1, pendingIn.end()),
                  pendingIn.end());
  pending.clear();
  marked.clear();
  actors.clear();
  nbaCommit = whole;
  std::fill(running.begin(), running.end(), whole);
  stale = otherwise;
}

NativeRangeSync::WordRange NativeRangeSync::wordsOfBits(uint64_t bitOffset,
                                                        uint64_t bitWidth) {
  if (bitWidth == 0 || bitOffset > UINT64_MAX - bitWidth)
    return {0, 0};
  return {bitOffset / 64, (bitOffset + bitWidth + 63) / 64};
}

NativeRangeSync::Footprint
NativeRangeSync::addFootprint(const std::vector<WordRange> &words) {
  sorted.clear();
  for (WordRange range : words) {
    range.end = std::min(range.end, this->words);
    if (range.begin < range.end)
      sorted.push_back(range);
  }
  std::sort(sorted.begin(), sorted.end(),
            [](const WordRange &lhs, const WordRange &rhs) {
              return lhs.begin < rhs.begin;
            });
  for (const WordRange &range : sorted) {
    if (ranges.size() > offsets.back() && ranges.back().end >= range.begin)
      ranges.back().end = std::max(ranges.back().end, range.end);
    else
      ranges.push_back(range);
  }
  offsets.push_back(ranges.size());
  pendingIn.push_back(0);
  // mark() holds each footprint at most once.
  if (pending.capacity() < offsets.size() - 1)
    pending.reserve(2 * (offsets.size() - 1));
  return static_cast<Footprint>(offsets.size() - 1);
}

void NativeRangeSync::mark(Footprint footprint) noexcept {
  if (footprint == whole || footprint >= offsets.size()) {
    stale |= open;
    return;
  }
  if (pendingIn[footprint] == generation)
    return;
  pendingIn[footprint] = generation;
  pending.push_back(footprint);
}

void NativeRangeSync::markBits(uint64_t bitOffset, uint64_t bitWidth) noexcept {
  if (bitWidth == 0 || stale)
    return;
  if (bitOffset > bits || bitWidth > bits - bitOffset) {
    stale |= otherwise;
    return;
  }
  if (marks) {
    uint64_t begin = bitOffset / 8;
    uint64_t last = (bitOffset + bitWidth - 1) / 8;
    for (auto level = StateMarks::leaves(planeBytes(bits));;
         level = level.next()) {
      begin >>= StateMarks::shift;
      last >>= StateMarks::shift;
      std::memset(marks + level.offset + begin, 1, last - begin + 1);
      if (level.root())
        return;
    }
  }
  WordRange range{bitOffset / 64, (bitOffset + bitWidth + 63) / 64};
  // Repeated writes to a few roots (a clock edge loop) join their ranges.
  for (WordRange &existing : marked)
    if (existing.begin <= range.end && range.begin <= existing.end) {
      existing.begin = std::min(existing.begin, range.begin);
      existing.end = std::max(existing.end, range.end);
      return;
    }
  if (marked.size() == maximumMarkedRanges) {
    stale |= overflow;
    return;
  }
  marked.push_back(range);
}

void NativeRangeSync::synchronized() {
  if (marks)
    std::memset(marks, 0, StateMarks::size(planeBytes(bits)));
  consumed();
}

void NativeRangeSync::consumed() {
  stale = 0;
  pending.clear();
  marked.clear();
  if (++generation == 0) {
    std::fill(pendingIn.begin(), pendingIn.end(), 0);
    generation = 1;
  }
}

void NativeRangeSync::copyWords(CanonicalPlane &value, CanonicalPlane &unknown,
                                const uint8_t *nativeValue,
                                const uint8_t *nativeUnknown, uint64_t begin,
                                uint64_t end) {
  end = std::min(end, words);
  if (begin >= end)
    return;
  size_t byteCount = static_cast<size_t>((bits + 7) / 8);
  size_t first = static_cast<size_t>(begin * 8);
  size_t last = std::min(static_cast<size_t>(end * 8), byteCount);
  auto *valueBytes = reinterpret_cast<uint8_t *>(value.data());
  std::memcpy(valueBytes + first, nativeValue + first, last - first);
  if (auto *unknownBytes = reinterpret_cast<uint8_t *>(unknown.data())) {
    if (nativeUnknown)
      std::memcpy(unknownBytes + first, nativeUnknown + first, last - first);
    else
      std::memset(unknownBytes + first, 0, last - first);
  }
  // The canonical planes keep no bits past the state.
  if (end == words && bits % 64 != 0) {
    uint64_t mask = (uint64_t{1} << (bits % 64)) - 1;
    value[words - 1] &= mask;
    unknown[words - 1] &= mask;
  }
  counts.copiedWords += end - begin;
}

bool NativeRangeSync::importBeneathRun(CanonicalPlane &value,
                                       CanonicalPlane &unknown,
                                       const uint8_t *nativeValue,
                                       const uint8_t *nativeUnknown) {
  if (runningUnsuspended())
    return false;
  import(value, unknown, nativeValue, nativeUnknown);
  return true;
}

// Visit only the children of marked parents. Each level has a possibly
// short last group. Consecutive leaves form one copy, clipped by copyWords.
template <typename Copy>
static void visitMarks(uint8_t *marks, StateMarks::Level level, Copy copy) {
  // Each parent removes seven bits of a 64-bit address.
  StateMarks::Level levels[64 / StateMarks::shift + 1];
  unsigned root = 0;
  levels[0] = level;
  while (!levels[root].root()) {
    levels[root + 1] = levels[root].next();
    ++root;
  }
  auto visit = [&](auto &self, unsigned depth, uint64_t begin,
                   uint64_t end) -> void {
    auto level = levels[depth];
    uint8_t *base = marks + level.offset;
    uint8_t *at = base + begin;
    uint8_t *limit = base + std::min(end, level.count);
    while ((at = static_cast<uint8_t *>(std::memchr(at, 1, limit - at)))) {
      uint64_t first = at - base;
      do {
        *at++ = 0;
      } while (at < limit && *at);
      uint64_t low = first * StateMarks::block;
      uint64_t high = (at - base) * StateMarks::block;
      if (depth)
        self(self, depth - 1, low, high);
      else
        copy(low, high);
    }
  };
  visit(visit, root, 0, levels[root].count);
}

void NativeRangeSync::compare(const CanonicalPlane &value,
                              const CanonicalPlane &unknown,
                              const uint8_t *nativeValue,
                              const uint8_t *nativeUnknown) const {
  auto verify = [&](const CanonicalPlane &plane, const uint8_t *source,
                    const char *name) {
    const auto *bytes = reinterpret_cast<const uint8_t *>(plane.data());
    // A known-zero destination has no storage even on a full import.
    if (!bytes)
      return;
    size_t n = bits / 8;
    size_t i = source && !std::memcmp(bytes, source, n) ? n : 0;
    for (; i < (bits + 7) / 8; ++i) {
      uint8_t expected = source ? source[i] : 0;
      if (i == n)
        expected &= (1u << (bits % 8)) - 1;
      if (bytes[i] != expected) {
        std::fprintf(stderr,
                     "talos: internal error: ranged import of %s "
                     "plane at byte %zu: got %02x, expected %02x\n",
                     name, i, bytes[i], expected);
        std::abort();
      }
    }
  };
  verify(value, nativeValue, "value");
  verify(unknown, nativeUnknown, "unknown");
}

uint64_t NativeRangeSync::import(CanonicalPlane &value, CanonicalPlane &unknown,
                                 const uint8_t *nativeValue,
                                 const uint8_t *nativeUnknown) {
  uint64_t before = counts.copiedWords;
  auto first = running.begin() + static_cast<std::ptrdiff_t>(suspended);
  if (untracked != untrackedSuspended ||
      std::find(first, running.end(), whole) != running.end())
    stale |= open;
  if (marks && marks[0])
    invalidate();
  if (stale) {
    counts.openFootprintImports += (stale & open) != 0;
    counts.overflowImports += (stale & overflow) != 0;
    ++counts.wholeImports;
    copyWords(value, unknown, nativeValue, nativeUnknown, 0, words);
    synchronized();
    return counts.copiedWords - before;
  }
  ++counts.rangedImports;
  auto copyFootprint = [&](Footprint footprint) {
    for (size_t index = offsets[footprint - 1]; index != offsets[footprint];
         ++index)
      copyWords(value, unknown, nativeValue, nativeUnknown, ranges[index].begin,
                ranges[index].end);
  };
  for (Footprint footprint : pending)
    copyFootprint(footprint);
  // A running writer may have written before this import; it is pending
  // again when it ends or is suspended.
  for (auto writer = first; writer != running.end(); ++writer)
    if (pendingIn[*writer] != generation)
      copyFootprint(*writer);
  for (const WordRange &range : marked)
    copyWords(value, unknown, nativeValue, nativeUnknown, range.begin,
              range.end);
  if (marks)
    visitMarks(marks, StateMarks::leaves(planeBytes(bits)),
               [&](uint64_t begin, uint64_t end) {
                 copyWords(value, unknown, nativeValue, nativeUnknown,
                           begin / 8, end / 8);
               });
  if (check)
    compare(value, unknown, nativeValue, nativeUnknown);
  consumed();
  counts.rangedWords += counts.copiedWords - before;
  return counts.copiedWords - before;
}
