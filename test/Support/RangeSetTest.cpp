//===- RangeSetTest.cpp - The persistent set of storage lanes -------------===//
//
// Compares the set with plain bit vectors, under random updates and joins of
// sets that share structure.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/RangeSet.h"

#include "gtest/gtest.h"

#include <random>
#include <vector>

using talos::analysis::Range;
using talos::analysis::Ranges;
using talos::analysis::RangeSet;

namespace {
constexpr uint64_t roots[] = {0, 1, 5, uint64_t(1) << 62};
constexpr uint64_t bases[] = {0, uint64_t(1) << 40};
constexpr unsigned window = 600;

/// The bits of every window [base, base + window) of every root.
using Model = std::vector<bool>;

unsigned position(unsigned root, unsigned base, unsigned bit) {
  return (root * std::size(bases) + base) * window + bit;
}

Ranges toRanges(const Model &model) {
  Ranges result;
  for (unsigned r = 0; r != std::size(roots); ++r)
    for (unsigned b = 0; b != std::size(bases); ++b)
      for (unsigned bit = 0; bit != window; ++bit)
        if (model[position(r, b, bit)])
          talos::analysis::appendRange(result, {roots[r], bases[b] + bit, 1});
  return result;
}

TEST(RangeSet, MatchesBitVectors) {
  std::mt19937 random(1);
  struct State {
    RangeSet set;
    Model model = Model(std::size(roots) * std::size(bases) * window);
  };
  std::vector<State> states(6);
  for (unsigned step = 0; step != 20000; ++step) {
    State &state = states[random() % states.size()];
    const State &other = states[random() % states.size()];
    unsigned r = random() % std::size(roots), b = random() % std::size(bases);
    unsigned grain = 1u << random() % 9;
    unsigned low = random() % window / grain * grain;
    unsigned width = std::min<unsigned>(
        random() % 3 ? grain : random() % window, window - low);
    Range range{roots[r], bases[b] + low, width};
    Model before = state.model;
    auto forEachBit = [&](auto function) {
      for (unsigned bit = low; bit != low + width; ++bit)
        function(position(r, b, bit));
    };
    switch (random() % 8) {
    case 0:
    case 1:
    case 2:
      state.set.unite({range});
      forEachBit([&](unsigned bit) { state.model[bit] = true; });
      break;
    case 3:
    case 4:
      state.set.erase({range});
      forEachBit([&](unsigned bit) { state.model[bit] = false; });
      break;
    case 5: {
      Ranges joined = toRanges(before);
      talos::analysis::unite(joined, toRanges(other.model));
      bool changed = state.set.uniteWith(other.set);
      for (unsigned bit = 0; bit != before.size(); ++bit)
        state.model[bit] = before[bit] || other.model[bit];
      ASSERT_EQ(changed, state.model != before) << "step " << step;
      ASSERT_TRUE(joined == toRanges(state.model)) << "step " << step;
      break;
    }
    case 6: {
      bool changed = state.set.intersectWith(other.set);
      for (unsigned bit = 0; bit != before.size(); ++bit)
        state.model[bit] = before[bit] && other.model[bit];
      ASSERT_EQ(changed, state.model != before) << "step " << step;
      break;
    }
    case 7:
      state = State(other);
      break;
    }
    Ranges expected = toRanges(state.model);
    unsigned present = 0;
    forEachBit([&](unsigned bit) { present += state.model[bit]; });
    RangeSet rebuilt;
    rebuilt.unite(expected);
    SCOPED_TRACE(step);
    ASSERT_TRUE(state.set.toRanges() == expected);
    ASSERT_TRUE(state.set == rebuilt);
    ASSERT_EQ(state.set.empty(), expected.empty());
    size_t count = random() % (expected.size() + 2);
    ASSERT_EQ(state.set.hasMoreRangesThan(count), expected.size() > count);
    ASSERT_EQ(state.set == other.set, state.model == other.model);
    ASSERT_EQ(state.set.covers(range), width && present == width);
    ASSERT_EQ(state.set.overlaps(range), present != 0);
    ASSERT_TRUE(state.set.intersectWith({range}) ==
                talos::analysis::intersect({range}, expected));
    ASSERT_TRUE(state.set.subtractFrom({range}) ==
                talos::analysis::subtract({range}, expected));
  }
}
} // namespace
