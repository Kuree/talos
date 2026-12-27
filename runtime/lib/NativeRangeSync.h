//===- NativeRangeSync.h - Stale words of separated planes ------*- C++ -*-===//
//
// While the runtime keeps its canonical planes apart from the generated
// planes, generated code and some runtime paths write the generated planes
// only. NativeRangeSync records which
// 64-bit words such writes may have changed since the canonical copy last
// equalled the generated planes, so that an import copies those words
// instead of the whole planes.
//
// A split image with store marks has one tree for both planes. Each write
// marks its physical destination before another activation can observe it
// (IEEE 1800-2023 4.6). An import consumes those marks even within a writer:
// any later write sets them again.
//
// For an image split by VPI a writer is described by a footprint:
// the words of the static roots the compiler declares it writes (static
// actor-root table, checked by
// verify-native-write-footprints), or the whole planes when its footprint is
// open. A writer that runs is pending from its end until the next import;
// one still running is copied by every import it is nested in, since it may
// write again after it. The running writers beneath a run of the schedule
// (runScheduler), which generated code reaches through several entries,
// store nothing until the run returns: from the first step of the run that
// imports while the planes are apart, they are suspended until the run ends,
// so their stores so far are pending once, and the imports nested in the run
// do not copy them again. The writers are counted only
// once a VPI application can run (talos_rt_vpi_applications_may_run_unlocked),
// from a point where none runs.
//
// Invariant: after an import, every word of the canonical planes equals the
// generated planes' word, so every runtime-visible byte equals its
// authoritative value, except the dirty roots the caller holds newer in the
// canonical planes and reconciles into the generated planes before it
// imports. Range tracking is kept apart from those dirty-root sets.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_NATIVERANGESYNC_H
#define TALOS_RUNTIME_LIB_NATIVERANGESYNC_H

#include "CanonicalPlane.h"

#include <cstdint>
#include <vector>

class NativeRangeSync {
public:
  using Footprint = uint32_t;
  /// The whole planes: a writer whose footprint is open.
  static constexpr Footprint whole = 0;
  /// Words [begin, end) of the planes.
  struct WordRange {
    uint64_t begin;
    uint64_t end;
  };
  /// Runtime writes recorded word by word before an import copies the
  /// whole planes instead.
  static constexpr size_t maximumMarkedRanges = 256;

  explicit NativeRangeSync(uint64_t bitCount = 0) { configure(bitCount); }
  /// Tracks generated planes of `bitCount` bits with no footprints yet; the
  /// next import copies all. A writer still running keeps running, with an
  /// open footprint. The tracker lives as long as its context, so a writer
  /// scope never outlives it.
  void configure(uint64_t bitCount);
  /// Takes the footprints of `next`, a tracker of the same planes built
  /// aside, so that running out of memory while building them leaves this
  /// one as it was. As after configure, a writer still running keeps
  /// running with an open footprint, and the next import copies all.
  void adopt(NativeRangeSync &&next) noexcept;
  /// Tracks no planes, so every import copies all, as after configure(0),
  /// but allocating nothing.
  void disable() noexcept;

  /// The generated image owns this storage. Its first import copies all.
  void bindMarks(uint8_t *storage, uint64_t bytes);
  bool tracksStores() const { return marks != nullptr; }
  void checkImports() { check = true; }

  /// Adds the next footprint, the words that cover `bits` ([offset, width)
  /// pairs). Footprints are numbered from 1 in the order they are added.
  Footprint addFootprint(const std::vector<WordRange> &words);
  /// The words that cover [bitOffset, bitOffset + bitWidth); empty (begin ==
  /// end) for no bits.
  static WordRange wordsOfBits(uint64_t bitOffset, uint64_t bitWidth);

  /// The footprints of the generated writers the runtime calls: each
  /// actor's entries by slot and the NBA commit. Any other generated entry,
  /// the coordinator included, and an actor whose footprint is open, writes
  /// `whole`.
  std::vector<Footprint> actors;
  Footprint nbaCommit = whole;
  Footprint actor(uint32_t slot) const {
    return slot < actors.size() ? actors[slot] : whole;
  }

  /// A writer with `footprint` starts or ends while the planes are apart,
  /// in LIFO order with every other writer.
  void enter(Footprint footprint) { running.push_back(footprint); }
  void leave(bool separated) noexcept {
    Footprint footprint = running.back();
    running.pop_back();
    if (separated)
      mark(footprint);
  }
  /// A writer starts while the planes are one image, or ends. It is only
  /// counted: if the planes come apart while it runs, its footprint is open.
  void enterShared() { ++untracked; }
  void leaveShared(bool separated) noexcept {
    --untracked;
    if (separated)
      stale |= open;
  }
  bool idle() const { return running.empty() && untracked == 0; }
  /// The running writers call into the runtime and store nothing until
  /// resume(), which nests with the writers' starts and ends. Returns the
  /// writers suspended before, for resume().
  struct Suspension {
    size_t suspended;
    uint32_t untracked;
  };
  Suspension suspend(bool separated) noexcept {
    if (separated) {
      for (size_t index = suspended; index != running.size(); ++index)
        mark(running[index]);
      if (untracked != untrackedSuspended)
        stale |= open;
    }
    Suspension previous{suspended, untrackedSuspended};
    suspended = running.size();
    untrackedSuspended = untracked;
    return previous;
  }
  void resume(Suspension previous) {
    suspended = previous.suspended;
    untrackedSuspended = previous.untracked;
  }
  /// Some running writer is not suspended.
  bool runningUnsuspended() const {
    return suspended != running.size() || untrackedSuspended != untracked;
  }
  /// A writer with `footprint` ran while the planes were apart.
  /// Marking allocates nothing: it runs as writers end, in destructors and
  /// suspensions. The storage it fills is reserved as footprints are added.
  void mark(Footprint footprint) noexcept;
  /// The runtime wrote [bitOffset, bitOffset + bitWidth) of the generated
  /// planes only while the planes were apart.
  void markBits(uint64_t bitOffset, uint64_t bitWidth) noexcept;
  /// The canonical planes may differ anywhere: the next import copies all.
  void invalidate() { stale |= otherwise; }
  /// The canonical planes equal the generated planes.
  void synchronized();

  /// Brings `value` and `unknown` current from the generated planes of
  /// `bitCount` bits it tracks (`nativeUnknown` null for two-state planes),
  /// copying only stale words. Returns the words copied per plane.
  uint64_t import(CanonicalPlane &value, CanonicalPlane &unknown,
                  const uint8_t *nativeValue, const uint8_t *nativeUnknown);
  /// Imports at a step of a scheduler run, the running writers waiting
  /// beneath it; false, importing nothing, while some are not suspended.
  bool importBeneathRun(CanonicalPlane &value, CanonicalPlane &unknown,
                        const uint8_t *nativeValue,
                        const uint8_t *nativeUnknown);
  uint64_t bitCount() const { return bits; }

  /// Imports, and the whole-plane copies among them with their reasons: an
  /// open footprint that ran or runs, more marked ranges than the tracker
  /// holds, and otherwise the first import or another source.
  struct Statistics {
    uint64_t rangedImports = 0;
    uint64_t wholeImports = 0;
    uint64_t openFootprintImports = 0;
    uint64_t overflowImports = 0;
    uint64_t copiedWords = 0;
    /// The words the ranged imports copied, of copiedWords.
    uint64_t rangedWords = 0;
  };
  const Statistics &statistics() const { return counts; }

private:
  void copyWords(CanonicalPlane &value, CanonicalPlane &unknown,
                 const uint8_t *nativeValue, const uint8_t *nativeUnknown,
                 uint64_t begin, uint64_t end);

  void consumed();
  void compare(const CanonicalPlane &value, const CanonicalPlane &unknown,
               const uint8_t *nativeValue, const uint8_t *nativeUnknown) const;

  uint8_t *marks = nullptr;
  bool check = false;
  uint64_t bits = 0;
  uint64_t words = 0;
  /// Footprint f covers ranges[offsets[f - 1], offsets[f]).
  std::vector<size_t> offsets{0};
  std::vector<WordRange> ranges;
  /// The import generation each footprint is pending in, if the current.
  std::vector<uint32_t> pendingIn{0};
  std::vector<Footprint> pending;
  std::vector<WordRange> marked;
  std::vector<Footprint> running;
  /// running[0, suspended) are suspended.
  size_t suspended = 0;
  /// Writers started while the planes were one image; the first
  /// `untrackedSuspended` of them are suspended.
  uint32_t untracked = 0;
  uint32_t untrackedSuspended = 0;
  uint32_t generation = 1;
  /// Why the next import copies whole planes, if it does.
  enum : uint8_t { open = 1, overflow = 2, otherwise = 4 };
  uint8_t stale = otherwise;
  Statistics counts;
  /// addFootprint's sorted copy, kept to reuse its storage.
  std::vector<WordRange> sorted;
};

#endif
