#include "talos/Runtime/PromotionRangeIndex.h"
#include "gtest/gtest.h"

#include <array>
#include <random>
#include <set>

using talos::runtime::buildPromotionRangeIndex;
using talos::runtime::visitPromotionRangeDependencies;

namespace {

TEST(PromotionRangeIndex, MergesOnlyTheSameProofAndRejectsInvalidRanges) {
  std::vector<talos_rt_native_promotion_dependency> entries{{9, 20, 0, 0},
                                                            {1, 10, 0, 0},
                                                            {20, 25, 0, 0},
                                                            {2, 12, 0, 1},
                                                            {30, 31, 0, 0}};
  ASSERT_TRUE(buildPromotionRangeIndex(entries, 32, 2));
  ASSERT_EQ(entries.size(), 3u);
  EXPECT_EQ(entries[0].begin, 1u);
  EXPECT_EQ(entries[0].end, 25u);
  EXPECT_EQ(entries[1].certificate, 1u);
  EXPECT_EQ(entries[0].subtree_end, 25u);
  EXPECT_EQ(entries[1].subtree_end, 31u);
  EXPECT_EQ(entries[2].subtree_end, 31u);
  for (auto invalid : std::vector<talos_rt_native_promotion_dependency>{
           {1, 1, 0, 0}, {2, 1, 0, 0}, {0, 33, 0, 0}, {0, 1, 0, 2}}) {
    std::vector<talos_rt_native_promotion_dependency> bad{invalid};
    EXPECT_FALSE(buildPromotionRangeIndex(bad, 32, 2));
  }
}

TEST(PromotionRangeIndex, RandomQueriesMatchIndependentScalarOverlap) {
  std::mt19937_64 random(0x48b3c9);
  for (unsigned trial = 0; trial != 24; ++trial) {
    // Include queries and intervals near the limit without wrapping endpoints.
    uint64_t base = trial % 2 ? UINT64_MAX - 4096 : 0;
    std::vector<talos_rt_native_promotion_dependency> original;
    for (unsigned index = 0; index != 400; ++index) {
      uint64_t begin = base + random() % 2048;
      original.push_back(
          {begin, begin + 1 + random() % 512, 0, random() % 129});
    }
    auto entries = original;
    ASSERT_TRUE(buildPromotionRangeIndex(entries, UINT64_MAX, 129));
    for (unsigned query = 0; query != 256; ++query) {
      uint64_t begin = base + random() % 4096;
      uint64_t width = random() % 600;
      uint64_t end = width > UINT64_MAX - begin ? UINT64_MAX : begin + width;
      std::set<uint64_t> expected, actual;
      if (width)
        for (auto entry : original)
          if (entry.begin < end && begin < entry.end)
            expected.insert(entry.certificate);
      visitPromotionRangeDependencies(entries.data(), entries.size(), begin,
                                      width,
                                      [&](uint64_t id) { actual.insert(id); });
      EXPECT_EQ(actual, expected);
    }
  }
}

unsigned aggregateInvalidations;
void invalidateAggregate() { ++aggregateInvalidations; }
void promotedRoute() {}
void fourStateRoute() {}

TEST(PromotionRangeIndex, RuntimeUpdatesOnlyDependentProofState) {
  uint8_t first = 1, second = 1;
  uint64_t pending = 0;
  auto route = promotedRoute;
  talos_rt_native_promotion_certificate certificates[] = {
      {&first, &pending, 1, nullptr, nullptr},
      {&second, &pending, uint64_t{1} << 63, nullptr, nullptr},
      {nullptr, nullptr, 0, &route, fourStateRoute}};
  std::vector<talos_rt_native_promotion_dependency> entries{
      {0, 4, 0, 0}, {8, 12, 0, 1}, {8, 10, 0, 2}, {16, 20, 0, 2}};
  ASSERT_TRUE(buildPromotionRangeIndex(entries, 32, 3));
  aggregateInvalidations = 0;
  auto invalidate = [&](uint64_t offset, uint64_t width) {
    talos_rt_v1_native_promotion_invalidate_ranges(
        entries.data(), entries.size(), certificates, invalidateAggregate,
        offset, width);
  };
  invalidate(4, 4);
  EXPECT_EQ(aggregateInvalidations, 0u);
  invalidate(1, 1);
  EXPECT_EQ(first, 0u);
  EXPECT_EQ(second, 1u);
  EXPECT_EQ(route, promotedRoute);
  EXPECT_EQ(pending, 1u);
  EXPECT_EQ(aggregateInvalidations, 1u);
  invalidate(8, 12);
  EXPECT_EQ(second, 0u);
  EXPECT_EQ(route, fourStateRoute);
  EXPECT_EQ(pending, uint64_t{1} | (uint64_t{1} << 63));
  // One aggregate invalidation even if several proofs (or several disjoint
  // ranges of the same proof) were affected by this single mutation.
  EXPECT_EQ(aggregateInvalidations, 2u);
  invalidate(0, 0);
  EXPECT_EQ(aggregateInvalidations, 2u);
}

TEST(PromotionRangeIndex, NBACertificatesAndRecoveryAreIndependent) {
  uint8_t failedKernel = 0, validKernel = 1;
  uint64_t pending = 0, routePending = 0;
  uint64_t knownRoots[] = {6, uint64_t{1} << 63};
  auto route = promotedRoute;
  talos_rt_native_promotion_certificate certificates[] = {
      {&failedKernel, &pending, 1, nullptr, nullptr},
      {&validKernel, &pending, 2, nullptr, nullptr},
      {nullptr, &routePending, 4, &route, fourStateRoute},
      {nullptr, &knownRoots[0], 2, nullptr, nullptr},
      {nullptr, &knownRoots[1], uint64_t{1} << 63, nullptr, nullptr}};
  std::vector<talos_rt_native_promotion_dependency> entries{
      {0, 4, 0, 0}, {4, 8, 0, 1}, {4, 8, 0, 2}, {0, 4, 0, 3}, {128, 132, 0, 4}};
  ASSERT_TRUE(buildPromotionRangeIndex(entries, 160, 5));
  aggregateInvalidations = 0;
  // The kernel was already unpromoted, but this NBA root was independently
  // known. It must lose its certificate before a value-only commit is used.
  talos_rt_v1_native_promotion_invalidate_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 1, 1);
  EXPECT_EQ(failedKernel, 0);
  EXPECT_EQ(validKernel, 1);
  EXPECT_EQ(pending, 1u);
  EXPECT_EQ(knownRoots[0], 4u);
  EXPECT_EQ(knownRoots[1], uint64_t{1} << 63);
  EXPECT_EQ(route, promotedRoute);
  EXPECT_EQ(aggregateInvalidations, 1u);

  // A gain requests rechecking; it cannot prove an entire root known, nor
  // invalidate an already valid route/kernel/root touched by a wider range.
  talos_rt_v1_native_promotion_recheck_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 0, 8);
  EXPECT_EQ(failedKernel, 0);
  EXPECT_EQ(validKernel, 1);
  EXPECT_EQ(pending, 1u);
  EXPECT_EQ(knownRoots[0], 4u);
  EXPECT_EQ(route, promotedRoute);
  EXPECT_EQ(aggregateInvalidations, 2u);
  talos_rt_v1_native_promotion_recheck_ranges(entries.data(), entries.size(),
                                              certificates, invalidateAggregate,
                                              8, 120);
  EXPECT_EQ(aggregateInvalidations, 2u);
  talos_rt_v1_native_promotion_invalidate_ranges(entries.data(), entries.size(),
                                                 certificates,
                                                 invalidateAggregate, 129, 1);
  EXPECT_EQ(knownRoots[0], 4u);
  EXPECT_EQ(knownRoots[1], 0u);
  EXPECT_EQ(routePending, 0u);
  talos_rt_v1_native_promotion_invalidate_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 5, 1);
  EXPECT_EQ(route, fourStateRoute);
  EXPECT_EQ(routePending, 4u);
  routePending = 0; // A failed scan consumes its pending bit.
  talos_rt_v1_native_promotion_recheck_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 5, 1);
  EXPECT_EQ(routePending, 4u);
  route = promotedRoute;
  routePending = 0;
  talos_rt_v1_native_promotion_recheck_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 5, 1);
  EXPECT_EQ(routePending, 0u);
}

// A failed readiness scan caches FAILED in its latch. A publication touching
// the certificate resets it to UNKNOWN, so the next query scans again: a
// recheck (a bit became known), or an invalidation, which may report a write
// that cleared X/Z. A recheck never proves the certificate.
TEST(PromotionRangeIndex, RecheckResetsCachedFailedScans) {
  uint8_t failed = TALOS_RT_PROMOTION_LATCH_FAILED,
          other = TALOS_RT_PROMOTION_LATCH_FAILED,
          valid = TALOS_RT_PROMOTION_LATCH_KNOWN;
  uint64_t pending = 1 | 2;
  talos_rt_native_promotion_certificate certificates[] = {
      {&failed, &pending, 1, nullptr, nullptr},
      {&other, &pending, 2, nullptr, nullptr},
      {&valid, &pending, 4, nullptr, nullptr}};
  std::vector<talos_rt_native_promotion_dependency> entries{
      {0, 4, 0, 0}, {8, 12, 0, 1}, {0, 12, 0, 2}};
  ASSERT_TRUE(buildPromotionRangeIndex(entries, 64, 3));
  aggregateInvalidations = 0;
  talos_rt_v1_native_promotion_recheck_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 1, 1);
  EXPECT_EQ(failed, TALOS_RT_PROMOTION_LATCH_UNKNOWN);
  EXPECT_EQ(other, TALOS_RT_PROMOTION_LATCH_FAILED);
  EXPECT_EQ(valid, TALOS_RT_PROMOTION_LATCH_KNOWN);
  EXPECT_EQ(pending, uint64_t{1 | 2});
  EXPECT_EQ(aggregateInvalidations, 1u);
  talos_rt_v1_native_promotion_invalidate_ranges(
      entries.data(), entries.size(), certificates, invalidateAggregate, 9, 1);
  EXPECT_EQ(other, TALOS_RT_PROMOTION_LATCH_UNKNOWN);
  EXPECT_EQ(valid, TALOS_RT_PROMOTION_LATCH_UNKNOWN);
  EXPECT_EQ(pending, uint64_t{1 | 2 | 4});

  // A window publication touches a certificate in either direction.
  failed = other = TALOS_RT_PROMOTION_LATCH_FAILED;
  valid = TALOS_RT_PROMOTION_LATCH_KNOWN;
  uint64_t records[] = {0xf, 0, 0xf00, 1, 0xfff, 2};
  talos_rt_v1_native_promotion_publish_window(
      records, 3, certificates, invalidateAggregate, invalidateAggregate,
      /*changed=*/0x102, /*unknown=*/0x100, nullptr);
  EXPECT_EQ(failed, TALOS_RT_PROMOTION_LATCH_UNKNOWN); // bit 1 became known
  EXPECT_EQ(other, TALOS_RT_PROMOTION_LATCH_UNKNOWN);  // bit 8 became X/Z
  EXPECT_EQ(valid, TALOS_RT_PROMOTION_LATCH_UNKNOWN);
}

// A wide certificate depends on slice counts, which may overcount. A cached
// failure must still rescan after any recovery in its slice, even when the
// count stays above zero; other dependents wait for the count to reach zero.
TEST(PromotionSlices, RecoveryRescansFailedDependentsWhateverTheCount) {
  std::vector<uint8_t> plane(16, 0);
  plane[0] = 0x3; // two X/Z bits in the slice [0, 64)
  const uint64_t ranges[] = {0, 64};
  uint64_t counts[1] = {};
  const uint64_t starts[] = {0, 2};
  const uint64_t dependents[] = {0, 1};
  talos_rt_native_promotion_slices slices{ranges,     counts, starts,
                                          dependents, 1,      plane.data()};
  talos_rt_v1_native_promotion_slices_recount(&slices);
  uint8_t failed = TALOS_RT_PROMOTION_LATCH_FAILED,
          unknown = TALOS_RT_PROMOTION_LATCH_UNKNOWN;
  uint64_t pending = 0;
  talos_rt_native_promotion_certificate certificates[] = {
      {&failed, &pending, 1, nullptr, nullptr},
      {&unknown, &pending, 2, nullptr, nullptr}};
  // A conservative report overcounts; then one bit recovers.
  talos_rt_v1_native_promotion_slices_adjust(&slices, certificates,
                                             invalidateAggregate, 8, 4, 1);
  failed = TALOS_RT_PROMOTION_LATCH_FAILED;
  pending = 0;
  plane[0] = 0x2;
  aggregateInvalidations = 0;
  talos_rt_v1_native_promotion_slices_adjust(&slices, certificates,
                                             invalidateAggregate, 0, 1, 0);
  EXPECT_NE(counts[0], 0u);
  EXPECT_EQ(failed, TALOS_RT_PROMOTION_LATCH_UNKNOWN);
  EXPECT_EQ(pending, 1u);
  EXPECT_EQ(aggregateInvalidations, 1u);
}

TEST(PromotionBucketIndex, ByteBudgetUses64BitArithmetic) {
  using talos::runtime::promotionBucketByteBudget;
  // Exercise the wasm32 multiplication boundary without allocating the index.
  constexpr uint32_t dependencies = UINT32_MAX / 64 + 1;
  EXPECT_EQ(promotionBucketByteBudget(dependencies - 1),
            (uint64_t{1} << 32) - 64);
  EXPECT_EQ(promotionBucketByteBudget(dependencies), uint64_t{1} << 32);
  EXPECT_EQ(promotionBucketByteBudget(dependencies + 1),
            (uint64_t{1} << 32) + 64);
  EXPECT_EQ(promotionBucketByteBudget(UINT64_MAX / 64), UINT64_MAX - 63);
  EXPECT_EQ(promotionBucketByteBudget(UINT64_MAX / 64 + 1), uint64_t{0});
}

TEST(PromotionBucketIndex, BudgetAndEncodingRejectUnboundedExpansion) {
  talos::runtime::PromotionBucketIndex buckets;
  auto build = [&](std::vector<talos_rt_native_promotion_dependency> entries,
                   uint64_t budget) {
    return talos::runtime::buildPromotionBucketIndex(entries, budget, buckets);
  };
  EXPECT_FALSE(build({}, 1024));
  EXPECT_FALSE(build({{1, 1, 0, 0}}, 1024));
  EXPECT_FALSE(build({{0, 1, 0, uint64_t{1} << 48}}, 1024));
  EXPECT_FALSE(build({{UINT64_MAX - 1, UINT64_MAX, 0, 0}}, UINT64_MAX));
  EXPECT_FALSE(build({{0, 1024 * 1024, 0, 0}}, 1024));
  EXPECT_FALSE(build({{1024 * 1024, 1024 * 1024 + 1, 0, 0}}, 1024));
  EXPECT_TRUE(buckets.starts.empty());
  EXPECT_TRUE(buckets.records.empty());
  EXPECT_TRUE(build({{63, 65, 0, (uint64_t{1} << 48) - 1}}, 28));
  EXPECT_EQ(buckets.starts, (std::vector<uint32_t>{0, 1, 2}));
  EXPECT_EQ(buckets.records[0] & 65535, (63u << 8) | 64);
  EXPECT_EQ(buckets.records[1] & 65535, 1u);
  EXPECT_EQ(buckets.records[0] >> 16, (uint64_t{1} << 48) - 1);
  EXPECT_FALSE(build({{63, 65, 0, 0}}, 27));
  EXPECT_TRUE(buckets.starts.empty());
}

TEST(PromotionBucketIndex, RandomQueriesMatchIndependentScalarOverlap) {
  std::mt19937_64 random(0xbac4e7);
  for (unsigned trial = 0; trial != 24; ++trial) {
    std::vector<talos_rt_native_promotion_dependency> original;
    for (unsigned index = 0; index != 400; ++index) {
      uint64_t begin = random() % 8192;
      original.push_back(
          {begin, begin + 1 + random() % 512, 0, random() % 129});
    }
    auto entries = original;
    ASSERT_TRUE(buildPromotionRangeIndex(entries, 9000, 129));
    talos::runtime::PromotionBucketIndex buckets;
    ASSERT_TRUE(
        talos::runtime::buildPromotionBucketIndex(entries, 65536, buckets));
    for (unsigned query = 0; query != 256; ++query) {
      uint64_t begin = random() % 16384;
      uint64_t width = query % 31 ? random() % 600 : UINT64_MAX;
      uint64_t end = width > UINT64_MAX - begin ? UINT64_MAX : begin + width;
      std::set<uint64_t> expected, actual;
      if (width)
        for (auto entry : original)
          if (entry.begin < end && begin < entry.end)
            expected.insert(entry.certificate);
      talos::runtime::visitPromotionBucketDependencies(
          buckets.starts.data(), buckets.records.data(),
          buckets.starts.size() - 1, begin, width,
          [&](uint64_t id) { actual.insert(id); });
      EXPECT_EQ(actual, expected);
    }
  }
}

TEST(PromotionBucketIndex, RuntimeActionsMatchIntervalIndex) {
  // Include duplicate certificate visits across buckets, holes, the high word
  // bit, a failed and a valid latch, an NBA bit, and a function-pointer route.
  std::vector<talos_rt_native_promotion_dependency> entries{{0, 130, 0, 0},
                                                            {63, 68, 0, 1},
                                                            {60, 66, 0, 2},
                                                            {192, 193, 0, 0},
                                                            {257, 300, 0, 3}};
  ASSERT_TRUE(buildPromotionRangeIndex(entries, 320, 4));
  talos::runtime::PromotionBucketIndex buckets;
  ASSERT_TRUE(
      talos::runtime::buildPromotionBucketIndex(entries, 1024, buckets));
  for (uint64_t offset :
       {0u, 60u, 63u, 64u, 65u, 129u, 130u, 192u, 257u, 319u, 320u})
    for (uint64_t width : {0u, 1u, 4u, 64u, 65u, 256u})
      for (bool recover : {false, true}) {
        uint8_t latch[2][2] = {{0, 1}, {0, 1}};
        uint64_t words[2][2] = {{0, UINT64_MAX}, {0, UINT64_MAX}};
        auto firstRoute = recover ? fourStateRoute : promotedRoute;
        talos_rt_native_promotion_invalidate routes[] = {firstRoute,
                                                         firstRoute};
        unsigned aggregate[2];
        for (unsigned variant = 0; variant != 2; ++variant) {
          talos_rt_native_promotion_certificate certificates[] = {
              {&latch[variant][0], &words[variant][0], 1, nullptr, nullptr},
              {&latch[variant][1], &words[variant][0], uint64_t{1} << 63,
               nullptr, nullptr},
              {nullptr, &words[variant][1], 2, nullptr, nullptr},
              {nullptr, &words[variant][0], 4, &routes[variant],
               fourStateRoute}};
          aggregateInvalidations = 0;
          if (variant) {
            auto action = recover
                              ? talos_rt_v1_native_promotion_recheck_buckets
                              : talos_rt_v1_native_promotion_invalidate_buckets;
            action(buckets.starts.data(), buckets.records.data(),
                   buckets.starts.size() - 1, certificates, invalidateAggregate,
                   offset, width);
          } else {
            auto action = recover
                              ? talos_rt_v1_native_promotion_recheck_ranges
                              : talos_rt_v1_native_promotion_invalidate_ranges;
            action(entries.data(), entries.size(), certificates,
                   invalidateAggregate, offset, width);
          }
          aggregate[variant] = aggregateInvalidations;
        }
        EXPECT_EQ(latch[0][0], latch[1][0]);
        EXPECT_EQ(latch[0][1], latch[1][1]);
        EXPECT_EQ(words[0][0], words[1][0]);
        EXPECT_EQ(words[0][1], words[1][1]);
        EXPECT_EQ(routes[0], routes[1]);
        EXPECT_EQ(aggregate[0], aggregate[1]);
      }
}

unsigned aggregateRechecks;
void requestRecheck() { ++aggregateRechecks; }

// A store window's statically resolved (mask, certificate) records give the
// same proof state as publishing each changed run through the range helpers,
// as the generated mask hooks do (lost bits first, then gained bits), and each
// aggregate action runs exactly when some run touched a certificate.
TEST(PromotionWindow, PublishMatchesRunByRunRangeQueries) {
  std::mt19937_64 random(7);
  for (unsigned trial = 0; trial != 3000; ++trial) {
    std::vector<talos_rt_native_promotion_dependency> entries;
    unsigned dependencyCount = 1 + random() % 8;
    for (unsigned index = 0; index != dependencyCount; ++index) {
      uint64_t begin = random() % 240;
      uint64_t end = begin + 1 + random() % (256 - begin);
      entries.push_back({begin, end, 0, random() % 4});
    }
    std::vector<talos_rt_native_promotion_dependency> indexed = entries;
    ASSERT_TRUE(buildPromotionRangeIndex(indexed, 256, 4));
    uint64_t low = random() % 192;
    uint64_t changed = random(), unknown = random();
    if (trial % 3 == 0)
      changed &= random();
    // The compiler's resolution: certificate -> covered window bits.
    std::vector<uint64_t> masks(4, 0);
    for (const auto &entry : entries) {
      uint64_t first = std::max(entry.begin, low);
      uint64_t last = std::min(entry.end, low + 64);
      if (first >= last)
        continue;
      uint64_t span = last - first;
      masks[entry.certificate] |=
          (span == 64 ? UINT64_MAX : (uint64_t{1} << span) - 1)
          << (first - low);
    }
    std::vector<uint64_t> records;
    for (uint64_t certificate = 0; certificate != 4; ++certificate)
      if (masks[certificate]) {
        records.push_back(masks[certificate]);
        records.push_back(certificate);
      }
    uint8_t latch[2][2];
    uint64_t words[2][2];
    auto routes = std::array<talos_rt_native_promotion_invalidate, 2>{};
    unsigned invalidations[2], rechecks[2];
    for (unsigned variant = 0; variant != 2; ++variant) {
      // Start from a mixed state so both directions have work to do.
      // Covers UNKNOWN, KNOWN and a cached FAILED scan.
      latch[variant][0] = trial & 1   ? TALOS_RT_PROMOTION_LATCH_KNOWN
                          : trial & 4 ? TALOS_RT_PROMOTION_LATCH_FAILED
                                      : TALOS_RT_PROMOTION_LATCH_UNKNOWN;
      latch[variant][1] = 1;
      words[variant][0] = 0;
      words[variant][1] = 0;
      routes[variant] = trial & 2 ? promotedRoute : fourStateRoute;
      talos_rt_native_promotion_certificate certificates[] = {
          {&latch[variant][0], &words[variant][0], 1, nullptr, nullptr},
          {&latch[variant][1], &words[variant][1], 2, nullptr, nullptr},
          {nullptr, &words[variant][1], 4, &routes[variant], fourStateRoute},
          {nullptr, &words[variant][0], 8, nullptr, nullptr}};
      aggregateInvalidations = 0;
      aggregateRechecks = 0;
      if (variant) {
        talos_rt_v1_native_promotion_publish_window(
            records.data(), records.size() / 2, certificates,
            invalidateAggregate, requestRecheck, changed, unknown, nullptr);
      } else {
        // Each maximal run of a mask, as __talos_eval_promotion_*_mask_v1.
        auto runs = [&](uint64_t mask, auto query,
                        talos_rt_native_promotion_invalidate aggregate) {
          for (unsigned bit = 0; bit != 64;) {
            if (!(mask >> bit & 1)) {
              ++bit;
              continue;
            }
            unsigned end = bit;
            while (end != 64 && (mask >> end & 1))
              ++end;
            query(indexed.data(), indexed.size(), certificates, aggregate,
                  low + bit, end - bit);
            bit = end;
          }
        };
        runs(changed & unknown, talos_rt_v1_native_promotion_invalidate_ranges,
             invalidateAggregate);
        runs(changed & ~unknown, talos_rt_v1_native_promotion_recheck_ranges,
             requestRecheck);
      }
      invalidations[variant] = aggregateInvalidations;
      rechecks[variant] = aggregateRechecks;
    }
    ASSERT_EQ(latch[0][0], latch[1][0]) << trial;
    ASSERT_EQ(latch[0][1], latch[1][1]) << trial;
    ASSERT_EQ(words[0][0], words[1][0]) << trial;
    ASSERT_EQ(words[0][1], words[1][1]) << trial;
    ASSERT_EQ(routes[0], routes[1]) << trial;
    ASSERT_EQ(invalidations[0] != 0, invalidations[1] == 1) << trial;
    ASSERT_LE(invalidations[1], 1u);
    ASSERT_EQ(rechecks[0] != 0, rechecks[1] == 1) << trial;
    ASSERT_LE(rechecks[1], 1u);
  }
}

// Promotion slices count X/Z bits per slice; X/Z reports always invalidate
// dependents and a count reaching zero rechecks them. Readiness scans are
// simulated as they run: on the plane, not on the counts. Writers also report
// footprints that only may have become X/Z, and recounts run at arbitrary
// points, so counts can exceed the plane. Still, a latched certificate never
// depends on a slice whose plane holds X/Z, and an exact count reaching zero
// leaves every failed dependent pending (IEEE 1800-2023 6.3.1).
TEST(PromotionSlices, CountsTrackThePlaneAndKeepProofsSound) {
  std::mt19937_64 random(11);
  for (unsigned trial = 0; trial != 200; ++trial) {
    std::vector<uint8_t> plane(40, 0);
    for (auto &byte : plane)
      byte = static_cast<uint8_t>(random());
    const uint64_t ranges[] = {16, 140, 140, 300};
    uint64_t counts[2] = {};
    const uint64_t starts[] = {0, 2, 3};
    const uint64_t dependents[] = {0, 1, 1};
    talos_rt_native_promotion_slices slices{ranges, counts, starts,
                                            dependents, 2, plane.data()};
    talos_rt_v1_native_promotion_slices_recount(&slices);
    uint8_t latch[2] = {0, 0};
    uint64_t pending = 3;
    talos_rt_native_promotion_certificate certificates[] = {
        {&latch[0], &pending, 1, nullptr, nullptr},
        {&latch[1], &pending, 2, nullptr, nullptr}};
    auto bit = [&](uint64_t index) {
      return (plane[index / 8] >> (index % 8)) & 1;
    };
    auto count = [&](uint64_t begin, uint64_t end) {
      uint64_t total = 0;
      for (uint64_t index = begin; index != end; ++index)
        total += bit(index);
      return total;
    };
    // What a readiness scan sees: the plane.
    auto known = [&](unsigned certificate) {
      return certificate == 0 ? count(16, 140) == 0
                              : count(16, 140) == 0 && count(140, 300) == 0;
    };
    auto countedKnown = [&](unsigned certificate) {
      return certificate == 0 ? counts[0] == 0
                              : counts[0] == 0 && counts[1] == 0;
    };
    bool exact = true;
    for (unsigned step = 0; step != 60; ++step) {
      // A conservative writer: its whole footprint may have become X/Z.
      if (random() % 6 == 0) {
        talos_rt_v1_native_promotion_slices_adjust(
            &slices, certificates, invalidateAggregate, random() % 300,
            1 + random() % 40, 1);
        exact = false;
      }
      // A recount, e.g. from a global invalidation, at an arbitrary point.
      if (random() % 9 == 0) {
        talos_rt_v1_native_promotion_slices_recount(&slices);
        exact = true;
      }
      uint64_t begin = random() % 320, width = 1 + random() % 64;
      bool toUnknown = random() & 1;
      uint64_t window = begin / 64 * 64;
      uint64_t changed = 0, unknownWord = 0;
      bool useWindow = random() & 1;
      for (uint64_t index = begin; index != std::min<uint64_t>(begin + width, 320);
           ++index) {
        if (bit(index) == toUnknown)
          continue;
        plane[index / 8] = static_cast<uint8_t>(plane[index / 8] ^
                                                (1u << (index % 8)));
        if (useWindow && index < window + 64) {
          changed |= uint64_t{1} << (index - window);
          continue;
        }
        talos_rt_v1_native_promotion_slices_adjust(
            &slices, certificates, invalidateAggregate, index, 1, toUnknown);
      }
      if (changed) {
        for (uint64_t index = 0; index != 64; ++index)
          if (bit(window + index))
            unknownWord |= uint64_t{1} << index;
        std::vector<uint64_t> records;
        for (uint64_t slice = 0; slice != 2; ++slice) {
          uint64_t first = std::max(ranges[2 * slice], window);
          uint64_t last = std::min(ranges[2 * slice + 1], window + 64);
          if (first >= last)
            continue;
          uint64_t span = last - first;
          records.push_back(
              (span == 64 ? UINT64_MAX : (uint64_t{1} << span) - 1)
              << (first - window));
          records.push_back(slice | (uint64_t{1} << 63));
        }
        talos_rt_v1_native_promotion_publish_window(
            records.data(), records.size() / 2, certificates,
            invalidateAggregate, requestRecheck, changed, unknownWord,
            &slices);
      }
      if (exact) {
        ASSERT_EQ(counts[0], count(16, 140)) << trial << ' ' << step;
        ASSERT_EQ(counts[1], count(140, 300)) << trial << ' ' << step;
      } else {
        ASSERT_GE(counts[0], count(16, 140)) << trial << ' ' << step;
        ASSERT_GE(counts[1], count(140, 300)) << trial << ' ' << step;
      }
      for (unsigned certificate = 0; certificate != 2; ++certificate) {
        // Soundness, whatever the counts: no latched proof over X/Z.
        if (latch[certificate] == TALOS_RT_PROMOTION_LATCH_KNOWN)
          ASSERT_TRUE(known(certificate)) << trial << ' ' << step;
        // Liveness, whatever the counts: every recovery in a slice rescans
        // its failed dependents, so a cached failure is never stale.
        else if (latch[certificate] == TALOS_RT_PROMOTION_LATCH_FAILED)
          ASSERT_FALSE(known(certificate)) << trial << ' ' << step;
        // Liveness of the pending bit where the counts agree with the plane.
        else if (known(certificate) && countedKnown(certificate))
          ASSERT_TRUE(pending & (uint64_t{1} << certificate))
              << trial << ' ' << step;
      }
      // The readiness query: only an UNKNOWN latch scans; it caches the
      // result, and only success clears the pending bit.
      for (unsigned certificate = 0; certificate != 2; ++certificate) {
        if (latch[certificate] != TALOS_RT_PROMOTION_LATCH_UNKNOWN)
          continue;
        if (!known(certificate)) {
          latch[certificate] = TALOS_RT_PROMOTION_LATCH_FAILED;
          continue;
        }
        latch[certificate] = TALOS_RT_PROMOTION_LATCH_KNOWN;
        pending &= ~(uint64_t{1} << certificate);
      }
    }
  }
}

} // namespace
