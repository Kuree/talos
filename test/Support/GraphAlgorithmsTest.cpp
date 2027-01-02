//===- GraphAlgorithmsTest.cpp - Unit tests for graph utilities -----------===//

#include "talos/Analysis/GraphAlgorithms.h"

#include <gtest/gtest.h>

using namespace talos::analysis;

namespace {

TEST(GraphAlgorithmsTest, DenseDisjointSetUsesMinRepresentative) {
  DenseDisjointSet dsu(6);
  EXPECT_TRUE(dsu.unite(4, 2));
  EXPECT_TRUE(dsu.unite(5, 4));
  EXPECT_FALSE(dsu.unite(2, 5));
  EXPECT_EQ(dsu.find(5), 2u);
  EXPECT_EQ(dsu.find(4), 2u);
  EXPECT_EQ(dsu.find(2), 2u);
  EXPECT_EQ(dsu.find(0), 0u);
  EXPECT_TRUE(dsu.unite(2, 0));
  EXPECT_EQ(dsu.find(5), 0u);
  const DenseDisjointSet &constRef = dsu;
  EXPECT_EQ(constRef.find(4), 0u);
}

TEST(GraphAlgorithmsTest, SparseDisjointSetLookupAndUnite) {
  SparseDisjointSet<uint64_t> dsu;
  EXPECT_EQ(dsu.lookupRoot(100), std::nullopt);
  EXPECT_TRUE(dsu.unite(300, 100));
  EXPECT_TRUE(dsu.unite(200, 300));
  EXPECT_FALSE(dsu.unite(100, 200));
  EXPECT_EQ(dsu.lookupRoot(200), 100u);
  EXPECT_EQ(dsu.lookupRoot(300), 100u);
  EXPECT_EQ(dsu.lookupRoot(100), 100u);
  EXPECT_EQ(dsu.lookupRoot(999), std::nullopt);
  EXPECT_EQ(dsu.find(999), 999u);
  EXPECT_EQ(dsu.lookupRoot(999), 999u);
}

} // namespace
