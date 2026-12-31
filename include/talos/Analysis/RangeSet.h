//===- RangeSet.h - Root-keyed bit ranges and a persistent set --*- C++ -*-===//
//
// Sorted, coalesced bit ranges of storage roots, and a persistent set of them
// for dense dataflow states that carry thousands of roots through every CFG
// edge: copies share the structure, an update copies one path, and a join
// costs only what the two states do not share.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_RANGESET_H
#define TALOS_ANALYSIS_RANGESET_H

#include "mlir/Support/LLVM.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/IntrusiveRefCntPtr.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <cstdint>
#include <tuple>
#include <utility>

namespace talos::analysis {

/// `width` bits of root `root` from bit `low`.
struct Range {
  uint64_t root, low, width;
  bool operator==(const Range &other) const {
    return root == other.root && low == other.low && width == other.width;
  }
};
using Ranges = llvm::SmallVector<Range>;

inline void normalize(Ranges &ranges) {
  llvm::sort(ranges, [](const Range &a, const Range &b) {
    return std::tie(a.root, a.low, a.width) < std::tie(b.root, b.low, b.width);
  });
  Ranges merged;
  for (const Range &r : ranges) {
    if (!r.width)
      continue;
    if (!merged.empty() && merged.back().root == r.root &&
        r.low <= merged.back().low + merged.back().width) {
      auto &last = merged.back();
      last.width = std::max(last.low + last.width, r.low + r.width) - last.low;
    } else
      merged.push_back(r);
  }
  ranges = std::move(merged);
}
// Every range set below is sorted by (root, low), with overlapping and
// adjacent intervals coalesced. Merge the sets linearly: a fused activation
// can have thousands of roots at every CFG join.
inline void appendRange(Ranges &result, Range range) {
  if (!range.width)
    return;
  if (!result.empty() && result.back().root == range.root &&
      range.low <= result.back().low + result.back().width) {
    auto &last = result.back();
    last.width =
        std::max(last.low + last.width, range.low + range.width) - last.low;
  } else
    result.push_back(range);
}
/// Adds `incoming`, which must not be a part of `target`. The ranges in front of
/// the first incoming one stay in place, so a loop that adds one array element
/// after the other does not copy all earlier ones each time.
inline void unite(Ranges &target, llvm::ArrayRef<Range> incoming) {
  if (incoming.empty())
    return;
  auto starts = [](const Range &a, const Range &b) {
    return std::tie(a.root, a.low) < std::tie(b.root, b.low);
  };
  auto *split = llvm::lower_bound(target, incoming.front(), starts);
  Ranges rest(split, target.end());
  target.erase(split, target.end());
  size_t a = 0, b = 0;
  while (a != rest.size() || b != incoming.size()) {
    bool takeA = b == incoming.size() ||
                 (a != rest.size() && starts(rest[a], incoming[b]));
    appendRange(target, takeA ? rest[a++] : incoming[b++]);
  }
}
/// The ranges from the first one that reaches past the start of `start`. A
/// client that asks for one object after the other does not walk all ranges in
/// front of it each time.
inline llvm::ArrayRef<Range> dropBefore(llvm::ArrayRef<Range> ranges,
                                        const Range &start) {
  return llvm::ArrayRef<Range>(
      llvm::partition_point(ranges,
                            [&](const Range &range) {
                              return range.root < start.root ||
                                     (range.root == start.root &&
                                      range.low + range.width <= start.low);
                            }),
      ranges.end());
}
inline Ranges intersect(llvm::ArrayRef<Range> a, llvm::ArrayRef<Range> b) {
  Ranges result;
  if (a.empty() || b.empty())
    return result;
  a = dropBefore(a, b.front());
  if (!a.empty())
    b = dropBefore(b, a.front());
  size_t i = 0, j = 0;
  while (i != a.size() && j != b.size()) {
    const auto &x = a[i];
    const auto &y = b[j];
    if (x.root < y.root) {
      ++i;
      continue;
    }
    if (y.root < x.root) {
      ++j;
      continue;
    }
    uint64_t low = std::max(x.low, y.low);
    uint64_t high = std::min(x.low + x.width, y.low + y.width);
    if (low < high)
      appendRange(result, {x.root, low, high - low});
    if (x.low + x.width <= y.low + y.width)
      ++i;
    else
      ++j;
  }
  return result;
}
inline Ranges subtract(llvm::ArrayRef<Range> a, llvm::ArrayRef<Range> b) {
  Ranges result;
  if (!a.empty())
    b = dropBefore(b, a.front());
  size_t j = 0;
  for (const Range &x : a) {
    uint64_t cursor = x.low, end = x.low + x.width;
    while (j != b.size() &&
           (b[j].root < x.root ||
            (b[j].root == x.root && b[j].low + b[j].width <= cursor)))
      ++j;
    for (size_t k = j; k != b.size() && b[k].root == x.root && b[k].low < end;
         ++k) {
      const Range &y = b[k];
      if (cursor < y.low)
        result.push_back({x.root, cursor, y.low - cursor});
      cursor = std::min(end, std::max(cursor, y.low + y.width));
      if (cursor == end)
        break;
    }
    if (cursor < end)
      result.push_back({x.root, cursor, end - cursor});
  }
  return result;
}
/// A persistent set of root lanes for the dense activation state. It is a
/// big-endian Patricia trie (Okasaki and Gill, "Fast Mergeable Integer Maps")
/// over the bit positions, ordered by root and then by offset. Every node
/// covers an aligned span of 2^level positions. A leaf holds one 64-bit word
/// of positions, or a larger span whose positions are all in the set; two full
/// halves always merge into one leaf. The trie of a set is therefore unique,
/// in-order traversal yields exactly the normalized Ranges form, and an
/// interval takes a number of nodes logarithmic in its width.
///
/// A fused activation carries thousands of written roots, or thousands of
/// written elements of one root, through every CFG edge and loop iteration.
/// Copies share the trie, an update copies one path, and unions and
/// intersections return shared or unchanged subtrees as they are. A join
/// therefore costs only what the two states do not share.
class RangeSet {
  static constexpr unsigned wordLevel = 6;
  static constexpr unsigned rootLevel = 64;
  struct Node : llvm::RefCountedBase<Node> {
    /// The first position of the span.
    uint64_t root = 0, low = 0;
    /// The positions of a leaf of one word; all ones for a larger leaf.
    uint64_t bits = ~uint64_t(0);
    /// Both halves of a branch; null for a leaf.
    llvm::IntrusiveRefCntPtr<const Node> left, right;
    unsigned level = wordLevel;
    bool isLeaf() const { return !left; }
    bool isFull() const { return isLeaf() && !~bits; }
    /// The offset of the last position of a span within one root.
    uint64_t last() const { return low | lowMask(level); }
    /// Whether the span contains the position. A larger span that contains one
    /// position of an aligned span contains all of it.
    bool contains(uint64_t otherRoot, uint64_t otherLow) const {
      if (level >= rootLevel)
        return !((root ^ otherRoot) & ~lowMask(level - rootLevel));
      return root == otherRoot && !((low ^ otherLow) & ~lowMask(level));
    }
    /// The half of a branch in which the position is.
    bool isLeft(uint64_t otherRoot, uint64_t otherLow) const {
      return !(level > rootLevel ? otherRoot >> (level - rootLevel - 1) & 1
                                 : otherLow >> (level - 1) & 1);
    }
  };
  using Ptr = llvm::IntrusiveRefCntPtr<const Node>;
  Ptr root;

  static uint64_t lowMask(unsigned count) {
    return count >= 64 ? ~uint64_t(0) : (uint64_t(1) << count) - 1;
  }
  static Ptr leaf(uint64_t root, uint64_t low, unsigned level,
                  uint64_t bits = ~uint64_t(0)) {
    if (!bits)
      return nullptr;
    auto node = llvm::makeIntrusiveRefCnt<Node>();
    node->root = root;
    node->low = low;
    node->level = level;
    node->bits = bits;
    return node;
  }
  /// The node of `level` with the given halves, either of which may be empty.
  static Ptr branch(unsigned level, Ptr left, Ptr right) {
    if (!left)
      return right;
    if (!right)
      return left;
    if (level <= rootLevel && left->isFull() && right->isFull() &&
        left->level == level - 1 && right->level == level - 1)
      return leaf(left->root, left->low, level);
    auto node = llvm::makeIntrusiveRefCnt<Node>();
    node->root =
        left->root & ~lowMask(level > rootLevel ? level - rootLevel : 0);
    node->low = level >= rootLevel ? 0 : left->low & ~lowMask(level);
    node->level = level;
    node->left = std::move(left);
    node->right = std::move(right);
    return node;
  }
  /// Joins two disjoint spans below the smallest span that contains both.
  static Ptr link(Ptr a, Ptr b) {
    uint64_t roots = a->root ^ b->root;
    unsigned level = roots ? rootLevel + 64 - llvm::countl_zero(roots)
                           : 64 - llvm::countl_zero(a->low ^ b->low);
    if (std::tie(b->root, b->low) < std::tie(a->root, a->low))
      std::swap(a, b);
    return branch(level, std::move(a), std::move(b));
  }
  /// One half of a full leaf above the word level.
  static Ptr half(const Node &node, bool left) {
    uint64_t low = left ? node.low : node.low | uint64_t(1) << (node.level - 1);
    return leaf(node.root, low, node.level - 1);
  }
  /// The trie of one range.
  static Ptr interval(const Range &range) {
    Ptr result;
    uint64_t low = range.low, width = range.width;
    while (width) {
      unsigned offset = low & lowMask(wordLevel);
      Ptr piece;
      uint64_t size;
      if (offset || width < 64) {
        size = std::min<uint64_t>(width, 64 - offset);
        piece =
            leaf(range.root, low - offset, wordLevel, lowMask(size) << offset);
      } else {
        unsigned level = std::min<unsigned>(low ? llvm::countr_zero(low) : 63,
                                            63 - llvm::countl_zero(width));
        size = uint64_t(1) << level;
        piece = leaf(range.root, low, level);
      }
      result = uniteNodes(result, piece);
      low += size;
      width -= size;
    }
    return result;
  }
  static Ptr uniteNodes(const Ptr &s, const Ptr &t) {
    if (s == t || !t)
      return s;
    if (!s)
      return t;
    if (s->level < t->level)
      return uniteNodes(t, s);
    if (!s->contains(t->root, t->low))
      return link(s, t);
    if (s->isFull())
      return s;
    if (s->level > t->level) {
      bool inLeft = s->isLeft(t->root, t->low);
      const Ptr &child = inLeft ? s->left : s->right;
      Ptr joined = uniteNodes(child, t);
      if (joined == child)
        return s;
      return inLeft ? branch(s->level, std::move(joined), s->right)
                    : branch(s->level, s->left, std::move(joined));
    }
    if (t->isFull())
      return t;
    if (s->isLeaf()) {
      uint64_t bits = s->bits | t->bits;
      return bits == s->bits   ? s
             : bits == t->bits ? t
                               : leaf(s->root, s->low, wordLevel, bits);
    }
    Ptr left = uniteNodes(s->left, t->left);
    Ptr right = uniteNodes(s->right, t->right);
    if (left == s->left && right == s->right)
      return s;
    if (left == t->left && right == t->right)
      return t;
    return branch(s->level, std::move(left), std::move(right));
  }
  static Ptr intersectNodes(const Ptr &s, const Ptr &t) {
    if (s == t || !s)
      return s;
    if (!t)
      return t;
    if (s->level < t->level)
      return intersectNodes(t, s);
    if (!s->contains(t->root, t->low))
      return nullptr;
    if (s->isFull())
      return t;
    if (s->level > t->level)
      return intersectNodes(s->isLeft(t->root, t->low) ? s->left : s->right, t);
    if (t->isFull())
      return s;
    if (s->isLeaf()) {
      uint64_t bits = s->bits & t->bits;
      return bits == s->bits   ? s
             : bits == t->bits ? t
                               : leaf(s->root, s->low, wordLevel, bits);
    }
    Ptr left = intersectNodes(s->left, t->left);
    Ptr right = intersectNodes(s->right, t->right);
    if (left == s->left && right == s->right)
      return s;
    if (left == t->left && right == t->right)
      return t;
    return branch(s->level, std::move(left), std::move(right));
  }
  /// s \ t
  static Ptr subtractNodes(const Ptr &s, const Ptr &t) {
    if (s == t)
      return nullptr;
    if (!s || !t)
      return s;
    if (s->level < t->level) {
      if (!t->contains(s->root, s->low))
        return s;
      if (t->isLeaf())
        return nullptr;
      return subtractNodes(s, t->isLeft(s->root, s->low) ? t->left : t->right);
    }
    if (!s->contains(t->root, t->low))
      return s;
    if (s->level == t->level && t->isFull())
      return nullptr;
    if (s->level == wordLevel) {
      uint64_t bits = s->bits & ~t->bits;
      return bits == s->bits ? s : leaf(s->root, s->low, wordLevel, bits);
    }
    Ptr oldLeft = s->isLeaf() ? half(*s, true) : s->left;
    Ptr oldRight = s->isLeaf() ? half(*s, false) : s->right;
    Ptr left, right;
    if (s->level == t->level) {
      left = subtractNodes(oldLeft, t->left);
      right = subtractNodes(oldRight, t->right);
    } else {
      bool inLeft = s->isLeft(t->root, t->low);
      left = inLeft ? subtractNodes(oldLeft, t) : oldLeft;
      right = inLeft ? oldRight : subtractNodes(oldRight, t);
    }
    return left == oldLeft && right == oldRight
               ? s
               : branch(s->level, std::move(left), std::move(right));
  }
  static bool equal(const Node *a, const Node *b) {
    if (a == b)
      return true;
    if (!a || !b || a->level != b->level || a->root != b->root ||
        a->low != b->low || a->isLeaf() != b->isLeaf())
      return false;
    if (a->isLeaf())
      return a->bits == b->bits;
    return equal(a->left.get(), b->left.get()) &&
           equal(a->right.get(), b->right.get());
  }
  /// Whether the span has a position of `root` in [low, last].
  static bool meets(const Node &node, uint64_t root, uint64_t low,
                    uint64_t last) {
    if (node.level > rootLevel)
      return node.contains(root, low);
    return node.root == root && node.low <= last && low <= node.last();
  }
  /// Appends the ranges of a subtree. Stops when `result` has more than `limit`
  /// ranges.
  static void append(const Node *node, Ranges &result,
                     size_t limit = ~size_t(0)) {
    if (!node || result.size() > limit)
      return;
    if (!node->isLeaf()) {
      append(node->left.get(), result, limit);
      append(node->right.get(), result, limit);
      return;
    }
    // A full leaf never spans 2^64 bits: no root is that wide.
    if (node->isFull())
      appendRange(result,
                  {node->root, node->low, node->last() - node->low + 1});
    else
      appendRuns(*node, node->bits, result);
  }
  static void appendRuns(const Node &node, uint64_t bits, Ranges &result) {
    while (bits) {
      unsigned first = llvm::countr_zero(bits);
      unsigned width = llvm::countr_one(bits >> first);
      appendRange(result, {node.root, node.low + first, width});
      bits &= ~(lowMask(width) << first);
    }
  }
  /// The positions of a word that are in [low, last], which meets the word.
  static uint64_t wordMask(const Node &node, uint64_t low, uint64_t last) {
    unsigned first = low > node.low ? low - node.low : 0;
    unsigned end = last < node.last() ? last - node.low + 1 : 64;
    return lowMask(end) & ~lowMask(first);
  }
  /// Appends the part of the subtree in [low, last] of `root`.
  static void appendWithin(const Node *node, uint64_t root, uint64_t low,
                           uint64_t last, Ranges &result) {
    if (!node || !meets(*node, root, low, last))
      return;
    if (!node->isLeaf()) {
      appendWithin(node->left.get(), root, low, last, result);
      appendWithin(node->right.get(), root, low, last, result);
      return;
    }
    if (node->level == wordLevel) {
      appendRuns(*node, node->bits & wordMask(*node, low, last), result);
      return;
    }
    uint64_t first = std::max(low, node->low);
    appendRange(result,
                {root, first, std::min(last, node->last()) - first + 1});
  }
  static bool overlaps(const Node *node, uint64_t root, uint64_t low,
                       uint64_t last) {
    if (!node || !meets(*node, root, low, last))
      return false;
    if (node->isLeaf())
      return node->level != wordLevel ||
             (node->bits & wordMask(*node, low, last));
    return overlaps(node->left.get(), root, low, last) ||
           overlaps(node->right.get(), root, low, last);
  }
  static bool covers(const Node *node, uint64_t root, uint64_t low,
                     uint64_t last) {
    while (node && node->contains(root, low)) {
      if (node->level <= rootLevel && node->last() < last)
        return false;
      if (node->isLeaf())
        return node->level != wordLevel ||
               !(wordMask(*node, low, last) & ~node->bits);
      bool inLeft = node->isLeft(root, low);
      if (node->level <= rootLevel && inLeft != node->isLeft(root, last)) {
        uint64_t middle = node->low | uint64_t(1) << (node->level - 1);
        return covers(node->left.get(), root, low, middle - 1) &&
               covers(node->right.get(), root, middle, last);
      }
      node = (inLeft ? node->left : node->right).get();
    }
    return false;
  }

public:
  RangeSet() = default;
  bool operator==(const RangeSet &other) const {
    return equal(root.get(), other.root.get());
  }
  bool operator!=(const RangeSet &other) const { return !(*this == other); }
  void unite(llvm::ArrayRef<Range> ranges) {
    for (const Range &range : ranges)
      if (range.width)
        root = uniteNodes(root, interval(range));
  }
  /// Returns `ranges \ this`, matching `subtract(ranges, toRanges())`.
  Ranges subtractFrom(llvm::ArrayRef<Range> ranges) const {
    Ranges result;
    for (const Range &range : ranges) {
      llvm::append_range(result, subtract({range}, intersectWith({range})));
    }
    return result;
  }
  /// Returns `ranges ∩ this`, matching `intersect(ranges, toRanges())`.
  Ranges intersectWith(llvm::ArrayRef<Range> ranges) const {
    Ranges result;
    for (const Range &range : ranges)
      if (range.width)
        appendWithin(root.get(), range.root, range.low,
                     range.low + (range.width - 1), result);
    if (ranges.size() > 1)
      normalize(result);
    return result;
  }
  /// Joins `other` into this set. Returns whether this set changed.
  bool uniteWith(const RangeSet &other) {
    Ptr joined = uniteNodes(root, other.root);
    bool changed = !equal(joined.get(), root.get());
    root = std::move(joined);
    return changed;
  }
  bool intersectWith(const RangeSet &other) {
    Ptr joined = intersectNodes(root, other.root);
    bool changed = !equal(joined.get(), root.get());
    root = std::move(joined);
    return changed;
  }
  Ranges toRanges() const {
    Ranges result;
    append(root.get(), result);
    return result;
  }
  /// Whether toRanges() has more than `count` ranges.
  bool hasMoreRangesThan(size_t count) const {
    Ranges result;
    append(root.get(), result, count);
    return result.size() > count;
  }
  /// Whether `range` is not empty and all of it is in the set.
  bool covers(const Range &range) const {
    return range.width && covers(root.get(), range.root, range.low,
                                 range.low + (range.width - 1));
  }
  /// Whether a bit of `range` is in the set.
  bool overlaps(const Range &range) const {
    return range.width && overlaps(root.get(), range.root, range.low,
                                   range.low + (range.width - 1));
  }
  void erase(llvm::ArrayRef<Range> ranges) {
    for (const Range &range : ranges)
      if (range.width)
        root = subtractNodes(root, interval(range));
  }
  bool empty() const { return !root; }
  void clear() { root = nullptr; }
  /// Whether both sets share the same tree. Equal sets built separately may
  /// differ in identity.
  bool sameAs(const RangeSet &other) const { return root == other.root; }
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_RANGESET_H
