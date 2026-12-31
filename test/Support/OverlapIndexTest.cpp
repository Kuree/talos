//===- OverlapIndexTest.cpp - Bit ranges found by overlap -----------------===//

#include "talos/Analysis/OverlapIndex.h"
#include "talos/Analysis/RangeSet.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <random>
#include <vector>

using talos::analysis::OverlapIndex;
using talos::analysis::Range;
using talos::analysis::Ranges;

namespace {
struct Interval {
  uint64_t low, width;
  bool overlaps(uint64_t otherLow, uint64_t otherWidth) const {
    return width && otherWidth &&
           (low <= otherLow ? otherLow - low < width
                            : low - otherLow < otherWidth);
  }
};

// Compares lookups and removals with a plain list. Some ranges are empty, equal
// or reach the end of the numbers, as the range of an unknown object can.
TEST(OverlapIndex, MatchesList) {
  std::mt19937 random(1);
  auto pick = [&](uint64_t bound) { return random() % bound; };
  auto interval = [&]() -> Interval {
    if (!pick(20))
      return {UINT64_MAX - 1 - pick(4), UINT64_MAX - pick(3)};
    return {pick(100), pick(4) ? pick(6) : pick(100)};
  };
  for (unsigned round = 0; round != 400; ++round) {
    std::vector<Interval> model(pick(40));
    std::vector<bool> present(model.size(), true);
    OverlapIndex<size_t> index;
    for (size_t at = 0; at != model.size(); ++at) {
      model[at] = interval();
      index.add(model[at].low, model[at].width, at);
    }
    index.finish();
    for (unsigned step = 0; step != 30; ++step) {
      Interval wanted = interval();
      std::vector<bool> expected(model.size()), found(model.size());
      for (size_t at = 0; at != model.size(); ++at)
        expected[at] =
            present[at] && model[at].overlaps(wanted.low, wanted.width);
      auto note = [&](size_t at) {
        EXPECT_FALSE(found[at]) << "found twice";
        found[at] = true;
      };
      if (pick(3)) {
        EXPECT_FALSE(index.any(wanted.low, wanted.width,
                               [&](uint64_t low, uint64_t width, size_t at) {
                                 note(at);
                                 EXPECT_EQ(low, model[at].low);
                                 EXPECT_EQ(width, std::min(model[at].width,
                                                           UINT64_MAX - low));
                                 return false;
                               }));
        EXPECT_EQ(index.any(wanted.low, wanted.width,
                            [](uint64_t, uint64_t, size_t at) {
                              return at % 2 == 0;
                            }),
                  [&] {
                    for (size_t at = 0; at < expected.size(); at += 2)
                      if (expected[at])
                        return true;
                    return false;
                  }());
      } else {
        index.take(wanted.low, wanted.width,
                   [&](uint64_t low, uint64_t, size_t at) {
                     EXPECT_EQ(low, model[at].low);
                     note(at);
                     present[at] = false;
                   });
      }
      ASSERT_EQ(found, expected) << "round " << round << " step " << step;
    }
  }
}

// Each of many lookups covers all ranges. Only the first one meets them.
TEST(OverlapIndex, TakesEachRangeOnce) {
  constexpr unsigned count = 100000;
  OverlapIndex<unsigned> index;
  for (unsigned at = 0; at != count; ++at)
    index.add(16 * uint64_t(at), 8, at);
  index.finish();
  unsigned calls = 0;
  for (unsigned at = 0; at != count; ++at)
    index.take(0, 16 * uint64_t(count),
               [&](uint64_t, uint64_t, unsigned) { ++calls; });
  EXPECT_EQ(calls, count);
}

// The parts of one object are found without a walk over the objects before it.
TEST(RangeSet, FindsOneObjectAmongMany) {
  constexpr uint64_t count = uint64_t(1) << 19;
  Ranges ranges;
  for (uint64_t root = 0; root != count; ++root)
    ranges.push_back({root, 4, 4});
  uint64_t common = 0, rest = 0;
  for (uint64_t root = 0; root != count; ++root) {
    Range object{root, 0, 8};
    common += talos::analysis::intersect(object, ranges).size();
    common += talos::analysis::intersect(ranges, object).size();
    rest += talos::analysis::subtract(object, ranges).size();
  }
  EXPECT_EQ(common, 2 * count);
  EXPECT_EQ(rest, count);
}
} // namespace
