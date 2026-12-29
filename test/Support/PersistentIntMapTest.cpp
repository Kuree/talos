//===- PersistentIntMapTest.cpp - The persistent map on 64-bit keys -------===//
//
// Compares the map with std::map, under random updates of maps that share
// structure.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/PersistentIntMap.h"

#include "gtest/gtest.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <random>
#include <vector>

namespace {
/// The least and the greatest value of a subtree.
struct Bounds {
  unsigned least = 0, greatest = 0;
  static Bounds of(unsigned value) { return {value, value}; }
  static Bounds merge(const Bounds &a, const Bounds &b) {
    return {std::min(a.least, b.least), std::max(a.greatest, b.greatest)};
  }
};
using Map = talos::analysis::PersistentIntMap<unsigned, Bounds>;
using Model = std::map<uint64_t, unsigned>;

template <typename Drop> void eraseIf(Model &model, Drop drop) {
  for (auto entry = model.begin(); entry != model.end();)
    entry = drop(*entry) ? model.erase(entry) : std::next(entry);
}

Model contents(const Map &map) {
  Model result;
  map.forEach([&](uint64_t key, unsigned value) { result[key] = value; });
  return result;
}

TEST(PersistentIntMap, AgreesWithStdMap) {
  std::mt19937_64 random(1);
  std::vector<std::pair<Map, Model>> pool(6);
  // Keys near zero, near the greatest key and around a high bit.
  auto anyKey = [&]() -> uint64_t {
    uint64_t low = random() % 200;
    switch (random() % 3) {
    case 0:
      return low;
    case 1:
      return UINT64_MAX - low;
    default:
      return (uint64_t(1) << 63) - 100 + low;
    }
  };
  for (unsigned step = 0; step != 40000; ++step) {
    auto &[map, model] = pool[random() % pool.size()];
    uint64_t key = anyKey();
    unsigned value = random() % 16;
    switch (random() % 8) {
    case 0:
    case 1:
    case 2:
      map.insert(key, value);
      model[key] = value;
      break;
    case 3:
      map.erase(key);
      model.erase(key);
      break;
    case 4: {
      uint64_t last = std::max(key, anyKey());
      map.eraseRange(key, last);
      eraseIf(model, [&](const auto &entry) {
        return entry.first >= key && entry.first <= last;
      });
      break;
    }
    case 5:
      map.eraseIf([&](const Bounds &bounds, const uint64_t *) {
        return bounds.least <= value && value <= bounds.greatest;
      });
      eraseIf(model, [&](const auto &entry) { return entry.second == value; });
      break;
    case 6: {
      const auto &[other, otherModel] = pool[random() % pool.size()];
      map.intersectWith(other, [](unsigned mine, unsigned theirs) {
        return mine == theirs ? std::optional(mine) : std::nullopt;
      });
      Model common;
      std::set_intersection(model.begin(), model.end(), otherModel.begin(),
                            otherModel.end(),
                            std::inserter(common, common.end()));
      model = std::move(common);
      break;
    }
    default:
      pool[random() % pool.size()] = std::pair(map, model);
      break;
    }
    const auto &[seen, expected] = pool[random() % pool.size()];
    ASSERT_EQ(contents(seen), expected);
    ASSERT_EQ(seen.size(), expected.size());
    key = anyKey();
    auto after = expected.lower_bound(key);
    auto found = seen.findAtOrAfter(key);
    ASSERT_EQ(found.has_value(), after != expected.end());
    if (found) {
      ASSERT_EQ(found->first, after->first);
      ASSERT_EQ(*found->second, after->second);
    }
    auto before = expected.upper_bound(key);
    found = seen.findAtOrBefore(key);
    ASSERT_EQ(found.has_value(), before != expected.begin());
    if (found)
      ASSERT_EQ(found->first, std::prev(before)->first);
    uint64_t last = std::max(key, anyKey());
    Model part;
    seen.forEachIn(key, last,
                   [&](uint64_t each, unsigned value) { part[each] = value; });
    ASSERT_EQ(part, Model(after, expected.upper_bound(last)));
  }
}
} // namespace
