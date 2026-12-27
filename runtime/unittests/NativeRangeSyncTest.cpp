//===- NativeRangeSyncTest.cpp - Ranged canonical imports -----------------===//

#include "../lib/NativeRangeSync.h"
#include "talos/Runtime/StateMarks.h"
#include "gtest/gtest.h"

#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

namespace {
// Set by a test that checks a call allocates nothing; counts the allocations
// of this thread meanwhile.
thread_local bool countAllocations = false;
thread_local unsigned allocations = 0;
} // namespace

// The binary's allocation functions, unchanged but for the count.
void *operator new(std::size_t size) {
  allocations += countAllocations;
  if (void *memory = std::malloc(size ? size : 1))
    return memory;
  throw std::bad_alloc();
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

namespace {

using WordRange = NativeRangeSync::WordRange;

// Generated planes of `bits` bits and separated canonical copies equal to
// them, so a test sees exactly the words an import refreshes.
struct Planes {
  explicit Planes(uint64_t bits, bool twoState = false)
      : bits(bits), words((bits + 63) / 64), nativeValue(words * 8),
        nativeUnknown(twoState ? 0 : words * 8) {
    for (size_t byte = 0; byte != nativeValue.size(); ++byte)
      nativeValue[byte] = static_cast<uint8_t>(byte * 7 + 1);
    for (size_t byte = 0; byte != nativeUnknown.size(); ++byte)
      nativeUnknown[byte] = static_cast<uint8_t>(byte * 3 + 2);
    mask(nativeValue);
    mask(nativeUnknown);
    value.assign(words, 0);
    unknown.assign(words, 0);
    std::memcpy(value.data(), nativeValue.data(), words * 8);
    if (twoState)
      std::memset(unknown.data(), 0, words * 8);
    else
      std::memcpy(unknown.data(), nativeUnknown.data(), words * 8);
  }
  void mask(std::vector<uint8_t> &plane) const {
    for (uint64_t bit = bits; bit < plane.size() * 8; ++bit)
      plane[bit / 8] &= static_cast<uint8_t>(~(1u << (bit % 8)));
  }
  uint64_t nativeWord(const std::vector<uint8_t> &plane, uint64_t word) const {
    uint64_t result = 0;
    std::memcpy(&result, plane.data() + word * 8, 8);
    return result;
  }
  // The generated code writes every byte of word `word` in both planes.
  void write(uint64_t word, uint8_t seed) {
    for (uint64_t byte = word * 8; byte != word * 8 + 8; ++byte) {
      nativeValue[byte] = static_cast<uint8_t>(nativeValue[byte] ^ seed);
      if (!nativeUnknown.empty())
        nativeUnknown[byte] = static_cast<uint8_t>(nativeUnknown[byte] + seed);
    }
    mask(nativeValue);
    mask(nativeUnknown);
  }
  uint64_t import(NativeRangeSync &sync) {
    return sync.import(value, unknown, nativeValue.data(),
                       nativeUnknown.empty() ? nullptr : nativeUnknown.data());
  }
  // Words whose canonical copy differs from the generated planes.
  std::vector<uint64_t> stale() const {
    std::vector<uint64_t> result;
    for (uint64_t word = 0; word != words; ++word) {
      uint64_t expectedUnknown =
          nativeUnknown.empty() ? 0 : nativeWord(nativeUnknown, word);
      if (value[word] != nativeWord(nativeValue, word) ||
          unknown[word] != expectedUnknown)
        result.push_back(word);
    }
    return result;
  }

  uint64_t bits;
  uint64_t words;
  std::vector<uint8_t> nativeValue;
  std::vector<uint8_t> nativeUnknown;
  CanonicalPlane value;
  CanonicalPlane unknown;
};

// The tracker starts stale everywhere; a first import makes it exact.
NativeRangeSync synchronizedTracker(Planes &planes) {
  NativeRangeSync sync(planes.bits);
  planes.import(sync);
  return sync;
}

TEST(NativeRangeSync, FirstImportCopiesWholePlanes) {
  Planes planes(640);
  planes.write(3, 0x55);
  NativeRangeSync sync(planes.bits);
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_TRUE(planes.stale().empty());
  EXPECT_EQ(sync.statistics().wholeImports, 1u);
  EXPECT_EQ(sync.statistics().rangedWords, 0u);
}

TEST(NativeRangeSync, CopiesOnlyTheFootprintsThatRan) {
  Planes planes(1024);
  NativeRangeSync sync(planes.bits);
  NativeRangeSync::Footprint low = sync.addFootprint({{1, 3}});
  NativeRangeSync::Footprint high = sync.addFootprint({{10, 12}});
  planes.import(sync);
  sync.enter(low);
  planes.write(1, 0x11);
  planes.write(2, 0x22);
  sync.leave(true);
  // A writer outside every running or pending footprint: the import must
  // not refresh it, which shows the copy is ranged.
  planes.write(10, 0x33);
  EXPECT_EQ(planes.import(sync), 2u);
  EXPECT_EQ(planes.stale(), std::vector<uint64_t>{10});
  sync.mark(high);
  EXPECT_EQ(planes.import(sync), 2u);
  EXPECT_TRUE(planes.stale().empty());
  EXPECT_EQ(sync.statistics().rangedImports, 2u);
  EXPECT_EQ(sync.statistics().rangedWords, 4u);
  EXPECT_EQ(sync.statistics().copiedWords, planes.words + 4);
}

TEST(NativeRangeSync, AdjacentAndOverlappingRangesMerge) {
  Planes planes(1024);
  NativeRangeSync sync(planes.bits);
  // Words [2, 4) and [4, 6) are adjacent; [7, 10) and [8, 12) overlap.
  NativeRangeSync::Footprint footprint =
      sync.addFootprint({{4, 6}, {8, 12}, {2, 4}, {7, 10}});
  planes.import(sync);
  for (uint64_t word : {2, 5, 7, 11})
    planes.write(word, 0x5a);
  sync.mark(footprint);
  sync.mark(footprint);
  // [2, 6) and [7, 12): nine words, each copied once.
  EXPECT_EQ(planes.import(sync), 9u);
  EXPECT_TRUE(planes.stale().empty());
}

TEST(NativeRangeSync, MarkedRuntimeWritesJoinOverlaps) {
  Planes planes(2048);
  NativeRangeSync sync = synchronizedTracker(planes);
  // Bits [60, 70) span words 0 and 1; bits [64, 200) overlap them.
  sync.markBits(60, 10);
  sync.markBits(64, 136);
  // Bits [256, 320), word 4, adjoin them.
  sync.markBits(256, 64);
  for (uint64_t word : {0, 1, 3, 4})
    planes.write(word, 0x0f);
  EXPECT_EQ(planes.import(sync), 5u);
  EXPECT_TRUE(planes.stale().empty());
}

TEST(NativeRangeSync, BothPlanesAndTwoState) {
  Planes fourState(256);
  NativeRangeSync four(fourState.bits);
  NativeRangeSync::Footprint footprint = four.addFootprint({{1, 2}});
  fourState.import(four);
  fourState.write(1, 0x81);
  four.mark(footprint);
  fourState.import(four);
  EXPECT_TRUE(fourState.stale().empty());

  // Two-state generated planes have no unknown plane: the copy clears the
  // canonical unknown bits it refreshes.
  Planes twoState(256, true);
  NativeRangeSync two(twoState.bits);
  footprint = two.addFootprint({{2, 3}});
  twoState.import(two);
  twoState.unknown[2] = ~uint64_t{0};
  twoState.write(2, 0x42);
  two.mark(footprint);
  EXPECT_EQ(twoState.import(two), 1u);
  EXPECT_TRUE(twoState.stale().empty());
}

TEST(NativeRangeSync, KnownZeroUnknownPlaneStaysUnallocated) {
  Planes planes(256, true);
  planes.unknown.assignZero(planes.words);
  NativeRangeSync sync(planes.bits);
  NativeRangeSync::Footprint footprint = sync.addFootprint({{0, 4}});
  planes.import(sync);
  planes.write(0, 0x10);
  sync.mark(footprint);
  planes.import(sync);
  EXPECT_EQ(planes.unknown.data(), nullptr);
  EXPECT_TRUE(planes.stale().empty());
}

TEST(NativeRangeSync, NBACommitRangeOfAWideRoot) {
  // A runtime NBA commit of a 256-bit root at bit 70, an unaligned wide
  // store: words [1, 6).
  Planes planes(1024);
  NativeRangeSync sync = synchronizedTracker(planes);
  for (uint64_t word = 1; word != 6; ++word)
    planes.write(word, static_cast<uint8_t>(word));
  sync.markBits(70, 256);
  EXPECT_EQ(planes.import(sync), 5u);
  EXPECT_TRUE(planes.stale().empty());
}

TEST(NativeRangeSync, WideFootprintAndTailWord) {
  // A 451-byte root ends in a partial tail word.
  Planes planes(3608 + 64);
  NativeRangeSync sync(planes.bits);
  NativeRangeSync::Footprint footprint =
      sync.addFootprint({NativeRangeSync::wordsOfBits(64, 3608)});
  planes.import(sync);
  for (uint64_t word = 1; word != planes.words; ++word)
    planes.write(word, 0x3c);
  sync.mark(footprint);
  EXPECT_EQ(planes.import(sync), planes.words - 1);
  EXPECT_TRUE(planes.stale().empty());
  // Bits past the state stay clear in the canonical copy.
  EXPECT_EQ(planes.value[planes.words - 1] >> (planes.bits % 64), 0u);
}

TEST(NativeRangeSync, RunningWriterIsCopiedByNestedImports) {
  Planes planes(512);
  NativeRangeSync sync(planes.bits);
  NativeRangeSync::Footprint footprint = sync.addFootprint({{2, 4}});
  planes.import(sync);
  // The writer is running when a callback it makes imports; it may write
  // again after that import.
  sync.enter(footprint);
  planes.write(2, 0x21);
  EXPECT_EQ(planes.import(sync), 2u);
  EXPECT_TRUE(planes.stale().empty());
  planes.write(3, 0x31);
  sync.leave(true);
  EXPECT_EQ(planes.import(sync), 2u);
  EXPECT_TRUE(planes.stale().empty());
  // Ending while shared marks nothing: the planes were one image.
  sync.enter(footprint);
  sync.leave(false);
  EXPECT_EQ(planes.import(sync), 0u);
}

TEST(NativeRangeSync, SuspendedWriterIsCopiedOnce) {
  Planes planes(1024);
  NativeRangeSync sync(planes.bits);
  NativeRangeSync::Footprint actor = sync.addFootprint({{4, 6}});
  planes.import(sync);
  // An open writer stores, then calls a runtime entry that runs the
  // schedule: one whole copy covers what it stored.
  sync.enter(NativeRangeSync::whole);
  planes.write(9, 0x90);
  NativeRangeSync::Suspension previous = sync.suspend(true);
  EXPECT_EQ(planes.import(sync), planes.words);
  // The schedule runs an actor and imports; the suspended writer stores
  // nothing meanwhile, so only the actor's words are copied.
  sync.enter(actor);
  planes.write(4, 0x40);
  sync.leave(true);
  EXPECT_EQ(planes.import(sync), 2u);
  EXPECT_TRUE(planes.stale().empty());
  // Running again, the writer may store before any nested import.
  sync.resume(previous);
  planes.write(12, 0x12);
  EXPECT_EQ(planes.import(sync), planes.words);
  sync.leave(true);
  EXPECT_TRUE(planes.stale().empty());
  EXPECT_EQ(sync.statistics().rangedImports, 1u);
}

// A writer ends in a destructor, and a suspension leaves the record of the
// writers it suspends behind: neither may fail for want of memory. Marking
// fills only storage reserved as footprints are added.
TEST(NativeRangeSync, MarkingAllocatesNothing) {
  Planes planes(1024);
  NativeRangeSync sync(planes.bits);
  std::vector<NativeRangeSync::Footprint> writers;
  for (uint64_t word = 0; word != 6; ++word)
    writers.push_back(sync.addFootprint({{word, word + 1}}));
  planes.import(sync);
  for (NativeRangeSync::Footprint writer : writers)
    sync.enter(writer);
  countAllocations = true;
  NativeRangeSync::Suspension previous = sync.suspend(true);
  sync.resume(previous);
  for (size_t index = writers.size(); index != 0; --index)
    sync.leave(true);
  for (uint64_t word = 8; word != 16; word += 2)
    sync.markBits(word * 64, 1);
  countAllocations = false;
  EXPECT_EQ(allocations, 0u);
  EXPECT_EQ(planes.import(sync), 10u);
}

TEST(NativeRangeSync, WriterStartedSharedIsOpenOnceApart) {
  Planes planes(512);
  NativeRangeSync sync = synchronizedTracker(planes);
  // A writer starts while the planes are one image, which a callback it
  // makes splits: its stores so far are in the split copy, its later ones
  // are not.
  sync.enterShared();
  planes.write(3, 0x30);
  EXPECT_EQ(planes.import(sync), planes.words);
  planes.write(6, 0x60);
  sync.leaveShared(true);
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_TRUE(planes.stale().empty());
  EXPECT_TRUE(sync.idle());
  EXPECT_EQ(planes.import(sync), 0u);
  // Suspended, it stores nothing until it resumes.
  sync.enterShared();
  NativeRangeSync::Suspension previous = sync.suspend(true);
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_EQ(planes.import(sync), 0u);
  sync.resume(previous);
  sync.leaveShared(false);
  EXPECT_EQ(planes.import(sync), 0u);
}

TEST(NativeRangeSync, OpenFootprintCopiesWholePlanes) {
  Planes planes(512);
  NativeRangeSync sync = synchronizedTracker(planes);
  sync.enter(NativeRangeSync::whole);
  planes.write(7, 0x70);
  EXPECT_EQ(planes.import(sync), planes.words);
  sync.leave(true);
  planes.write(5, 0x50);
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_TRUE(planes.stale().empty());
  // Both copies are whole for the open footprint: running, then ended.
  EXPECT_EQ(sync.statistics().openFootprintImports, 2u);
}

TEST(NativeRangeSync, OverflowCopiesWholePlanesForOneImport) {
  uint64_t ranges = NativeRangeSync::maximumMarkedRanges + 1;
  Planes planes(ranges * 2 * 64);
  NativeRangeSync sync = synchronizedTracker(planes);
  // Disjoint, non-adjacent runtime writes, one more than the tracker holds.
  for (uint64_t range = 0; range != ranges; ++range) {
    planes.write(range * 2, 0x99);
    sync.markBits(range * 2 * 64, 1);
  }
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_TRUE(planes.stale().empty());
  EXPECT_EQ(sync.statistics().overflowImports, 1u);
  // The next import is ranged again.
  sync.markBits(0, 1);
  planes.write(0, 0x01);
  EXPECT_EQ(planes.import(sync), 1u);
  EXPECT_TRUE(planes.stale().empty());
}

TEST(NativeRangeSync, StoreMarksCrossLevelsAndClipTheLastWord) {
  using talos::runtime::StateMarks;
  // Cross the 128-byte, 16 KiB and 2 MiB boundaries. The last group of
  // each level is short. An unaligned window reaches into the guard word.
  constexpr uint64_t page = 2 * 1024 * 1024;
  for (bool two : {false, true}) {
    Planes planes(page * 8 + 3, two);
    std::vector<uint8_t> marks(StateMarks::size(page + 1 + 8), 1);
    NativeRangeSync sync(planes.bits);
    sync.bindMarks(marks.data(), marks.size());
    sync.checkImports();
    EXPECT_EQ(planes.import(sync), planes.words);
    EXPECT_EQ(planes.import(sync), 0u);
    for (uint64_t offset : {uint64_t{128}, uint64_t{16384}, page}) {
      planes.write(offset / 8 - 1, 0x42);
      planes.write(offset / 8, 0x61);
      sync.markBits(offset * 8 - 64, offset == page ? 67 : 128);
      EXPECT_EQ(planes.import(sync), offset == page ? 17u : 32u);
      EXPECT_TRUE(planes.stale().empty());
      EXPECT_EQ(planes.import(sync), 0u);
    }
    // One contiguous update spanning many groups visits each block once.
    for (uint64_t word = 16; word < 8192; ++word)
      planes.write(word, 0x34);
    sync.markBits(16 * 64, (8192 - 16) * 64);
    sync.markBits(1024, 8192);
    EXPECT_EQ(planes.import(sync), 8192u - 16);
    EXPECT_EQ(marks, std::vector<uint8_t>(marks.size()));
  }
}

TEST(NativeRangeSync, WholeImportAndExportClearOnlyTheirOwnImage) {
  Planes left(4096), right(4096);
  NativeRangeSync a(left.bits), b(right.bits);
  uint8_t first[6]{}, second[6]{};
  a.bindMarks(first, sizeof(first));
  b.bindMarks(second, sizeof(second));
  ASSERT_TRUE(a.tracksStores());
  ASSERT_TRUE(b.tracksStores());
  left.import(a);
  right.import(b);
  first[1] = second[1] = 1;
  a.synchronized();
  EXPECT_EQ(left.import(a), 0u);
  right.write(3, 0x73);
  EXPECT_EQ(right.import(b), 16u);
  EXPECT_TRUE(right.stale().empty());
  for (unsigned cause = 0; cause < 3; ++cause) {
    left.write(55, 0x14);
    first[3] = 1;
    if (!cause)
      first[0] = 1;
    else if (cause == 1)
      a.invalidate();
    else
      a.markBits(UINT64_MAX - 1, 9);
    EXPECT_EQ(left.import(a), left.words);
    EXPECT_TRUE(left.stale().empty());
    EXPECT_EQ(left.import(a), 0u);
  }
  a.bindMarks(first, sizeof(first) - 1);
  EXPECT_EQ(a.bitCount(), 0u);
}

TEST(NativeRangeSync, RootGrowsAnotherLevelForALargeImage) {
  using talos::runtime::StateMarks;
  // Mark the last byte across a 256 MiB boundary without allocating the
  // planes. Every level, including the two-entry root, has a short tail.
  constexpr uint64_t bytes = (uint64_t{256} << 20) + 1;
  std::vector<uint8_t> marks(StateMarks::size(bytes + 8));
  NativeRangeSync sync(bytes * 8);
  sync.bindMarks(marks.data(), marks.size());
  sync.synchronized();
  sync.markBits(bytes * 8 - 1, 1);
  EXPECT_EQ(marks[0], 0);
  for (auto level = StateMarks::leaves(bytes + 8);; level = level.next()) {
    EXPECT_EQ(marks[level.offset + level.count - 1], 1);
    if (level.root()) {
      EXPECT_EQ(level.count, 2u);
      break;
    }
  }
}

TEST(NativeRangeSync, CheckFindsAnUnmarkedStoreInEitherPlane) {
  Planes planes(2049);
  uint8_t marks[4]{};
  NativeRangeSync sync(planes.bits);
  sync.bindMarks(marks, sizeof(marks));
  sync.checkImports();
  planes.import(sync);
  planes.nativeValue[128] ^= 3;
  EXPECT_DEATH_IF_SUPPORTED(planes.import(sync), "value plane at byte 128");
  marks[2] = 1;
  EXPECT_EQ(planes.import(sync), 16u);
  planes.nativeUnknown[256] ^= 1;
  EXPECT_DEATH_IF_SUPPORTED(planes.import(sync), "unknown plane at byte 256");
  // The final byte's seven padding bits are outside the layout.
  planes.nativeUnknown[256] ^= 0xff;
  EXPECT_EQ(planes.import(sync), 0u);
}

TEST(NativeRangeSync, InvalidationAndSynchronization) {
  Planes planes(512);
  NativeRangeSync sync = synchronizedTracker(planes);
  // The canonical planes copied another image.
  sync.invalidate();
  planes.write(4, 0x44);
  EXPECT_EQ(planes.import(sync), planes.words);
  EXPECT_TRUE(planes.stale().empty());
  // A copy the other way (export) makes the planes equal; nothing pending
  // survives it.
  sync.markBits(0, 64);
  sync.synchronized();
  EXPECT_EQ(planes.import(sync), 0u);
}

} // namespace
