//===- VPIValueChangeQueueTest.cpp - Change publication ordering tests
//------===//
#include "../lib/VPIValueChangeQueue.h"
#include "gtest/gtest.h"
#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace {
using talos::runtime::VPIPackedChangePublication;
using talos::runtime::VPIValueChangeQueue;

VPIPackedChangePublication change(uint64_t oldValue, uint64_t newValue,
                                  uint64_t alias = 7, uint64_t time = 11) {
  return {alias, oldValue, 0, newValue, 0, time, 64};
}

TEST(VPIValueChangeQueue,
     ApplicationReturnDefersEveryPutAndPreservesSnapshots) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  std::vector<std::tuple<unsigned, uint64_t, uint64_t>> seen;
  auto deliver = [&](uint64_t, unsigned number,
                     const VPIPackedChangePublication &event) {
    seen.emplace_back(number, event.newValue, event.time);
  };
  {
    VPIValueChangeQueue<unsigned>::ClientScope application(queue);
    ASSERT_TRUE(queue.publish(change(0, 1)));
    queue.drain(deliver);
    EXPECT_TRUE(seen.empty());
    {
      VPIValueChangeQueue<unsigned>::ClientScope nestedApplication(queue);
      ASSERT_TRUE(queue.publish(change(1, 2, 7, 12)));
    }
    queue.drain(deliver);
    EXPECT_TRUE(seen.empty());
  }
  // Returning from a VPI function or destroying a scope never invokes a
  // callback. Only the simulator's explicit application-return fence does.
  EXPECT_TRUE(seen.empty());
  ASSERT_EQ(queue.pendingCount(), 2u);
  queue.drain(deliver);
  EXPECT_EQ(seen, (decltype(seen){{1, 1, 11}, {1, 2, 12}}));
  EXPECT_EQ(queue.pendingCount(), 0u);
}

TEST(VPIValueChangeQueue, CallbackPutsRunAfterItsReturnWithoutRecursing) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  std::vector<unsigned> order;
  unsigned depth = 0;
  auto deliver = [&](uint64_t, unsigned,
                     const VPIPackedChangePublication &event) {
    EXPECT_EQ(depth++, 0u);
    order.push_back(static_cast<unsigned>(event.newValue * 10));
    if (event.newValue == 1) {
      ASSERT_TRUE(queue.publish(change(1, 2)));
      // A nested attempt to enter the main loop cannot deliver a callback
      // inside the application that issued the put.
      queue.drain([&](auto...) { ADD_FAILURE() << "reentrant delivery"; });
    }
    order.push_back(static_cast<unsigned>(event.newValue * 10 + 1));
    --depth;
  };
  ASSERT_TRUE(queue.publish(change(0, 1)));
  queue.drain(deliver);
  order.push_back(99); // The next design statement.
  EXPECT_EQ(order, (std::vector<unsigned>{10, 11, 20, 21, 99}));
}

TEST(VPIValueChangeQueue, RegistrationFrontierIsCapturedAtEachPublication) {
  VPIValueChangeQueue<unsigned> queue;
  auto first = queue.add(7, 1);
  ASSERT_TRUE(queue.publish(change(0, 1)));
  queue.add(7, 2);
  ASSERT_TRUE(queue.publish(change(1, 2)));
  std::vector<std::pair<unsigned, uint64_t>> seen;
  queue.drain(
      [&](uint64_t, unsigned number, const VPIPackedChangePublication &event) {
        seen.emplace_back(number, event.newValue);
        // This callback is added during delivery, after both events were
        // captured. It starts with the next publication.
        if (number == 1 && event.newValue == 1)
          queue.add(7, 4);
      });
  EXPECT_EQ(seen, (decltype(seen){{1, 1}, {1, 2}, {2, 2}}));
  ASSERT_TRUE(queue.publish(change(2, 3)));
  ASSERT_TRUE(queue.remove(first));
  auto replacement = queue.add(7, 3);
  EXPECT_NE(first, replacement);
  seen.clear();
  queue.drain(
      [&](uint64_t, unsigned number, const VPIPackedChangePublication &event) {
        seen.emplace_back(number, event.newValue);
      });
  EXPECT_EQ(seen, (decltype(seen){{2, 3}, {4, 3}}));
}

TEST(VPIValueChangeQueue, FourStateChangesAndSelectionsUseBothCoherentPlanes) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  auto event = change(0, 0);
  event.width = 4;
  ASSERT_TRUE(queue.publish(event));
  EXPECT_EQ(queue.pendingCount(), 0u);
  event.newUnknown = 8; // 0 -> X at bit 3.
  ASSERT_TRUE(queue.publish(event));
  event.oldUnknown = 8;
  event.newValue = 8; // X -> Z at bit 3.
  ASSERT_TRUE(queue.publish(event));
  event.oldValue = 8;
  event.newUnknown = 0; // Z -> 1 at bit 3.
  ASSERT_TRUE(queue.publish(event));
  event.oldUnknown = 0;
  event.newValue = 8 | (uint64_t{1} << 63); // Outside the declared root.
  ASSERT_TRUE(queue.publish(event));
  EXPECT_EQ(queue.pendingCount(), 3u);
  unsigned calls = 0;
  queue.drain(
      [&](uint64_t, unsigned, const VPIPackedChangePublication &published) {
        EXPECT_TRUE(published.changes(3, 1));
        EXPECT_FALSE(published.changes(0, 3));
        EXPECT_FALSE(published.changes(4, 1));
        EXPECT_FALSE(published.changes(0, 0));
        EXPECT_FALSE(published.changes(0, 5));
        EXPECT_EQ(published.newValue & ~uint64_t{15}, 0u);
        ++calls;
      });
  EXPECT_EQ(calls, 3u);
  auto wide = change(0, uint64_t{1} << 63);
  EXPECT_TRUE(wide.changes(0, 64));
  EXPECT_TRUE(wide.changes(63, 1));
  EXPECT_FALSE(wide.changes(64, 1));
  EXPECT_FALSE(wide.changes(UINT32_MAX, UINT32_MAX));
  wide.width = 65;
  EXPECT_FALSE(wide.changes(64, 1));
  EXPECT_FALSE(queue.publish(wide));
  wide.width = 0;
  EXPECT_FALSE(queue.publish(wide));
}

TEST(VPIValueChangeQueue, DeliverySurvivesRemovalAndPendingVectorGrowth) {
  VPIValueChangeQueue<unsigned> queue;
  const auto first = queue.add(7, 1);
  const auto removed = queue.add(7, 2);
  queue.add(9, 3);
  ASSERT_TRUE(queue.publish(change(0, 1)));
  std::vector<unsigned> seen;
  queue.drain([&](uint64_t id, unsigned &number,
                  const VPIPackedChangePublication &event) {
    seen.push_back(number);
    if (id != first)
      return;
    ASSERT_TRUE(queue.remove(first));
    ASSERT_TRUE(queue.remove(removed));
    for (unsigned n = 0; n != 1024; ++n) {
      ASSERT_NE(queue.add(10 + n, n), 0u);
      ASSERT_TRUE(queue.publish(change(n, n + 1, 9)));
    }
    // Both the current record and current publication stay valid across pool
    // chunk growth and pending-vector reallocation.
    EXPECT_EQ(number, 1u);
    EXPECT_EQ(event.newValue, 1u);
  });
  ASSERT_EQ(seen.size(), 1025u);
  EXPECT_EQ(seen.front(), 1u);
  for (size_t i = 1; i != seen.size(); ++i)
    EXPECT_EQ(seen[i], 3u);
  EXPECT_EQ(queue.pendingCount(), 0u);
  EXPECT_FALSE(queue.remove(first));
}

TEST(VPIValueChangeQueue, NativeStoreFenceRunsBeforeLaterDesignWork) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  unsigned laterStatement = 0;
  std::vector<uint64_t> seen;
  auto deliver = [&](uint64_t, unsigned,
                     const VPIPackedChangePublication &event) {
    EXPECT_EQ(laterStatement, 0u);
    seen.push_back(event.newValue);
  };
  ASSERT_TRUE(queue.publish(change(0, 1)));
  queue.drain(deliver);
  ASSERT_TRUE(queue.publish(change(1, 2)));
  queue.drain(deliver);
  laterStatement = 1;
  EXPECT_EQ(seen, (std::vector<uint64_t>{1, 2}));
}

TEST(VPIValueChangeQueue, LongCallbackPutChainUsesIterativeDelivery) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  ASSERT_TRUE(queue.publish(change(0, 1)));
  uint64_t calls = 0;
  queue.drain([&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
    EXPECT_EQ(event.newValue, ++calls);
    if (calls != 100000)
      ASSERT_TRUE(queue.publish(change(calls, calls + 1)));
  });
  EXPECT_EQ(calls, 100000u);
  EXPECT_EQ(queue.pendingCount(), 0u);
}

// A 100-bit publication: planes laid out [old value][old unknown][new value]
// [new unknown], two words each.
struct WideChange {
  std::vector<uint64_t> planes = std::vector<uint64_t>(8, 0);
  uint32_t width = 100;
  uint64_t alias = 7, time = 11;
  uint32_t base = 44;
  VPIPackedChangePublication publication() const {
    VPIPackedChangePublication result;
    result.alias = alias;
    result.time = time;
    result.width = width;
    result.base = base;
    result.words = planes.data();
    return result;
  }
};

TEST(VPIValueChangeQueue, WidePublicationIsASnapshotOfItsPlanes) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  WideChange first;
  first.planes[4] = 1;                 // new value word 0
  first.planes[5] = uint64_t{1} << 35; // new value word 1: bit 99
  first.planes[7] = uint64_t{1} << 36; // new unknown bit 100: above width
  ASSERT_TRUE(queue.publish(first.publication()));
  // The producer reuses its buffer for the next change before the drain.
  WideChange second = first;
  second.planes[0] = 1;
  second.planes[4] = 2;
  ASSERT_TRUE(queue.publish(second.publication()));
  std::fill(first.planes.begin(), first.planes.end(), ~uint64_t{0});
  EXPECT_EQ(queue.pendingCount(), 2u);
  EXPECT_EQ(queue.wideArenaWords(), 16u);
  std::vector<std::vector<uint64_t>> seen;
  queue.drain([&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
    EXPECT_EQ(event.width, 100u);
    EXPECT_EQ(event.base, 44u); // Where the span starts in its root.
    EXPECT_EQ(event.time, 11u);
    seen.emplace_back(event.words, event.words + 8);
  });
  ASSERT_EQ(seen.size(), 2u);
  // Bits above the root's width are cleared.
  EXPECT_EQ(seen[0],
            (std::vector<uint64_t>{0, 0, 0, 0, 1, uint64_t{1} << 35, 0, 0}));
  EXPECT_EQ(seen[1],
            (std::vector<uint64_t>{1, 0, 0, 0, 2, uint64_t{1} << 35, 0, 0}));
  EXPECT_EQ(queue.pendingCount(), 0u);
  EXPECT_EQ(queue.wideArenaWords(), 0u);
}

TEST(VPIValueChangeQueue, WideChangesSelectsAnyWindowOfTheRoot) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  WideChange change;
  change.planes[4 + 1] = uint64_t{1} << 2;  // value bit 66
  change.planes[6 + 0] = uint64_t{1} << 40; // unknown bit 40
  ASSERT_TRUE(queue.publish(change.publication()));
  queue.drain([&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
    EXPECT_TRUE(event.changes(0, 100));
    EXPECT_TRUE(event.changes(66, 1));
    EXPECT_TRUE(event.changes(40, 1));
    EXPECT_TRUE(event.changes(60, 10)); // Spans the word boundary.
    EXPECT_TRUE(event.changes(30, 40));
    EXPECT_FALSE(event.changes(41, 25)); // Between the two changed bits.
    EXPECT_FALSE(event.changes(67, 33));
    EXPECT_FALSE(event.changes(0, 40));
    EXPECT_FALSE(event.changes(64, 2));
    EXPECT_FALSE(event.changes(100, 1));
    EXPECT_FALSE(event.changes(99, 2));
    EXPECT_FALSE(event.changes(0, 0));
  });
  // The same payload is not a change.
  WideChange same;
  same.planes[4] = same.planes[0] = 5;
  same.planes[7] = same.planes[3] = 9;
  ASSERT_TRUE(queue.publish(same.publication()));
  EXPECT_EQ(queue.pendingCount(), 0u);
  // A change only above the width is not a change either.
  same.planes[5] = uint64_t{1} << 40;
  ASSERT_TRUE(queue.publish(same.publication()));
  EXPECT_EQ(queue.pendingCount(), 0u);
  WideChange unwatched;
  unwatched.alias = 8;
  unwatched.planes[4] = 1;
  ASSERT_TRUE(queue.publish(unwatched.publication()));
  EXPECT_EQ(queue.pendingCount(), 0u);
  unwatched.alias = 7;
  unwatched.width = 129; // Three words per plane.
  unwatched.planes.assign(12, 0);
  unwatched.planes[6 + 2] = 1; // new value bit 128
  ASSERT_TRUE(queue.publish(unwatched.publication()));
  EXPECT_EQ(queue.pendingCount(), 1u);
}

TEST(VPIValueChangeQueue, WideArenaIsReusedAfterDrainAndGrowsDuringDrain) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  uint64_t calls = 0;
  for (unsigned round = 0; round != 3; ++round) {
    WideChange change;
    change.planes[4] = 1;
    ASSERT_TRUE(queue.publish(change.publication()));
    // A callback publishes narrow and wide changes, many more than the arena
    // held; its own event stays intact.
    queue.drain(
        [&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
          const uint64_t value = event.newValueWords()[0];
          ++calls;
          if (value > 1000)
            return;
          WideChange next;
          next.planes[0] = value;
          next.planes[4] = value + 1;
          ASSERT_TRUE(queue.publish(next.publication()));
          if (value == 1) {
            for (unsigned n = 0; n != 300; ++n) {
              WideChange burst;
              burst.planes[4] = 5000 + n;
              ASSERT_TRUE(queue.publish(burst.publication()));
            }
          }
          EXPECT_EQ(event.newValueWords()[0], value);
          EXPECT_EQ(event.oldValueWords()[0], value - 1);
          EXPECT_EQ(event.newUnknownWords()[1], 0u);
        });
    EXPECT_EQ(queue.pendingCount(), 0u);
    EXPECT_EQ(queue.wideArenaWords(), 0u);
  }
  // Each round: the chain of values 1 through 1001 and the 300 bursts.
  EXPECT_EQ(calls, 3 * (1001 + 300));
}

TEST(VPIValueChangeQueue, NarrowAndWidePublicationsKeepTheirOrder) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  queue.add(9, 2);
  WideChange wide;
  wide.planes[4] = 7;
  ASSERT_TRUE(queue.publish(wide.publication()));
  ASSERT_TRUE(queue.publish(change(0, 8, 9)));
  wide.planes[4] = 9;
  ASSERT_TRUE(queue.publish(wide.publication()));
  std::vector<uint64_t> seen;
  queue.drain([&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
    seen.push_back(event.width > 64 ? event.newValueWords()[0]
                                    : event.newValue);
  });
  EXPECT_EQ(seen, (std::vector<uint64_t>{7, 8, 9}));
  // A wide publication with no planes is invalid geometry.
  VPIPackedChangePublication none;
  none.alias = 7;
  none.width = 100;
  EXPECT_FALSE(queue.publish(none));
}

#if defined(__cpp_exceptions)
TEST(VPIValueChangeQueue, ExceptionReleasesDeliveryAndApplicationGuards) {
  VPIValueChangeQueue<unsigned> queue;
  queue.add(7, 1);
  ASSERT_TRUE(queue.publish(change(0, 1)));
  ASSERT_TRUE(queue.publish(change(1, 2)));
  EXPECT_THROW(
      queue.drain([](auto...) { throw std::runtime_error("callback"); }),
      std::runtime_error);
  EXPECT_EQ(queue.pendingCount(), 1u);
  std::vector<uint64_t> seen;
  queue.drain([&](uint64_t, unsigned, const VPIPackedChangePublication &event) {
    seen.push_back(event.newValue);
  });
  EXPECT_EQ(seen, (std::vector<uint64_t>{2}));
  ASSERT_TRUE(queue.publish(change(2, 3)));
  queue.drain([&](auto...) { seen.push_back(3); });
  EXPECT_EQ(seen, (std::vector<uint64_t>{2, 3}));
}
#endif
} // namespace
