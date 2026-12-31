//===- SimulationDriverLowering.cpp - Native driver patterns ------------===//

#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Analysis/ContributionMirrorAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/SAIF/SAIFDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StrengthResolution.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"

#include <algorithm>
#include <limits>
#include <map>
#include <tuple>
#include <type_traits>

using namespace mlir;

namespace talos::detail {
namespace {

uint64_t encodeNativeStaticHandle(uint32_t id, int32_t offset = 0) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC, id,
                                       offset);
}

// Keep ordinary narrow driver resolution straight-line.  Wide port aliases
// are the case where expanding the identical one-driver proof once per bit
// dominates compile time and memory.
constexpr unsigned bulkConnectedDriverMinWidth = 65;

// A run of identically configured bits resolves through a truth table over
// every driver state combination: 4^n entries for n contributions per bit.
constexpr unsigned maximumRunContributions = 4;

using NetByID = DenseMap<uint64_t, const NativeStateLayout::Net *>;
using DriverByID = DenseMap<uint64_t, const NativeStateLayout::Driver *>;
using DriversByNet =
    DenseMap<uint64_t, SmallVector<const NativeStateLayout::Driver *, 1>>;
using ConnectedNets = DenseSet<uint64_t>;

} // namespace

struct DriverLookupIndex {
  explicit DriverLookupIndex(const NativeStateLayout &layout) {
    for (const NativeStateLayout::Net &net : layout.netLayouts)
      netByID.try_emplace(net.id, &net);
    for (const NativeStateLayout::Driver &driver : layout.driverLayouts)
      driverByID.try_emplace(driver.id, &driver);
    for (const NativeStateLayout::Driver &driver : layout.driverLayouts)
      driversByNet[driver.netId].push_back(&driver);
    for (const auto &entry : layout.connectivityCanonical)
      connectedNets.insert(entry.first.first);
    for (const auto &[net, drivers] : driversByNet)
      indexSegments(net, drivers);
  }

  /// The drivers whose driven range covers bit `offset` of `net`, in layout
  /// order.
  ArrayRef<const NativeStateLayout::Driver *>
  coveringDrivers(uint64_t net, uint64_t offset) const {
    auto found = segmentsByNet.find(net);
    if (found == segmentsByNet.end())
      return {};
    const auto &segments = found->second;
    auto next = llvm::upper_bound(
        segments, offset, [](uint64_t bit, const DriverSegment &segment) {
          return bit < segment.low;
        });
    if (next == segments.begin() || offset >= std::prev(next)->high)
      return {};
    return std::prev(next)->drivers;
  }

  NetByID netByID;
  DriverByID driverByID;
  DriversByNet driversByNet;
  ConnectedNets connectedNets;

private:
  /// A maximal range of a net's bits covered by the same drivers.
  struct DriverSegment {
    uint64_t low;
    uint64_t high;
    SmallVector<const NativeStateLayout::Driver *, 2> drivers;
  };
  static uint64_t drivenEnd(const NativeStateLayout::Driver &driver) {
    return std::min<uint64_t>(uint64_t{driver.drivenLow} + driver.drivenWidth,
                              driver.width);
  }
  // Sweep the driven ranges once, so finding a bit's drivers is a binary
  // search instead of a scan over every driver of the net.
  void indexSegments(uint64_t net,
                     ArrayRef<const NativeStateLayout::Driver *> drivers) {
    SmallVector<const NativeStateLayout::Driver *> starts;
    SmallVector<uint64_t> bounds;
    for (const NativeStateLayout::Driver *driver : drivers)
      if (driver->drivenLow < drivenEnd(*driver)) {
        starts.push_back(driver);
        bounds.push_back(driver->drivenLow);
        bounds.push_back(drivenEnd(*driver));
      }
    llvm::sort(bounds);
    bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
    llvm::stable_sort(starts, [](const auto *lhs, const auto *rhs) {
      return lhs->drivenLow < rhs->drivenLow;
    });
    SmallVector<const NativeStateLayout::Driver *> active;
    size_t next = 0;
    auto &segments = segmentsByNet[net];
    for (size_t bound = 0; bound + 1 < bounds.size(); ++bound) {
      uint64_t low = bounds[bound];
      llvm::erase_if(active, [&](const NativeStateLayout::Driver *driver) {
        return drivenEnd(*driver) <= low;
      });
      for (; next < starts.size() && starts[next]->drivenLow <= low; ++next)
        active.push_back(starts[next]);
      if (active.empty())
        continue;
      DriverSegment segment{low, bounds[bound + 1], {}};
      segment.drivers.assign(active.begin(), active.end());
      llvm::sort(segment.drivers);
      segments.push_back(std::move(segment));
    }
  }

  DenseMap<uint64_t, SmallVector<DriverSegment, 1>> segmentsByNet;
};

enum class RunResolutionForm : uint8_t {
  StrongWire,
  WiredAnd,
  WiredOr,
  MultiStrength,
};

struct RunContribution {
  const NativeStateLayout::Driver *driver;
  unsigned member;
  bool operator==(const RunContribution &other) const {
    return driver->id == other.driver->id && member == other.member;
  }
};

struct BitShape {
  unsigned bit = 0;
  SmallVector<analysis::NetBit, 2> members;
  SmallVector<RunContribution, 2> contributions;
  sim::NetResolutionKind resolution = sim::NetResolutionKind::Wire;
  RunResolutionForm form = RunResolutionForm::MultiStrength;
};

struct BitRun {
  BitShape first;
  unsigned length = 0;
  SmallVector<int, 2> directions;
};

bool hasSupplyContribution(ArrayRef<RunContribution> contributions) {
  return llvm::any_of(contributions, [](const RunContribution &c) {
    return c.driver->strength0 == sim::Strength::Supply ||
           c.driver->strength1 == sim::Strength::Supply;
  });
}

/// Select the word-wise resolution strategy from the net kind and driver
/// strengths before any driver-count bound. Trireg charge storage keeps the
/// scalar strength resolver (IEEE 1800-2023 6.6.4).
std::optional<RunResolutionForm>
classifyRunResolutionForm(const BitShape &shape) {
  using Kind = sim::NetResolutionKind;
  if (shape.resolution == Kind::TriReg)
    return std::nullopt;
  auto allUniformEqualStrength = [&]() -> bool {
    if (shape.contributions.empty())
      return true;
    sim::Strength level = shape.contributions.front().driver->strength0;
    if (level == sim::Strength::HighZ)
      return false;
    return llvm::all_of(shape.contributions, [&](const RunContribution &c) {
      return c.driver->strength0 == level && c.driver->strength1 == level;
    });
  };
  if (shape.resolution == Kind::WAnd && allUniformEqualStrength())
    return RunResolutionForm::WiredAnd;
  if (shape.resolution == Kind::WOr && allUniformEqualStrength())
    return RunResolutionForm::WiredOr;
  bool plainWire = shape.resolution == Kind::Wire ||
                   shape.resolution == Kind::Tri ||
                   shape.resolution == Kind::UWire;
  if (plainWire && allUniformEqualStrength())
    return RunResolutionForm::StrongWire;
  bool wireOrPullOrSupply =
      plainWire || shape.resolution == Kind::Tri0 ||
      shape.resolution == Kind::Tri1 || shape.resolution == Kind::Supply0 ||
      shape.resolution == Kind::Supply1;
  if (wireOrPullOrSupply &&
      llvm::all_of(shape.contributions, [](const RunContribution &c) {
        sim::Strength s0 = c.driver->strength0;
        sim::Strength s1 = c.driver->strength1;
        return (s0 == sim::Strength::Strong && s1 == sim::Strength::Strong) ||
               (s0 == sim::Strength::Pull && s1 == sim::Strength::Pull);
      }))
    return RunResolutionForm::StrongWire;
  return RunResolutionForm::MultiStrength;
}

std::pair<uint64_t, uint64_t> canonicalBitOf(const NativeStateLayout &layout,
                                             const NativeStateLayout::Net &net,
                                             unsigned bit) {
  std::pair<uint64_t, uint64_t> logical{net.id, bit};
  auto found = layout.connectivityCanonical.find(logical);
  return found == layout.connectivityCanonical.end() ? logical : found->second;
}

std::optional<BitShape> shapeBitForLayout(
    const NativeStateLayout &layout, const DriverLookupIndex &lookup,
    const NativeStateLayout::Net &net, unsigned bit,
    std::pair<uint64_t, uint64_t> canonical) {
  BitShape shape;
  shape.bit = bit;
  auto foundComponent = layout.connectivityComponents.find(canonical);
  if (foundComponent == layout.connectivityComponents.end() ||
      foundComponent->second.empty())
    shape.members.push_back({net.id, bit});
  else
    shape.members.assign(foundComponent->second.begin(),
                         foundComponent->second.end());
  shape.resolution = net.resolution;
  auto foundResolution = layout.connectivityResolutions.find(canonical);
  if (foundResolution != layout.connectivityResolutions.end())
    shape.resolution = foundResolution->second;
  if (shape.resolution == sim::NetResolutionKind::TriReg)
    return std::nullopt;
  for (auto [memberIndex, member] : llvm::enumerate(shape.members)) {
    const NativeStateLayout::Net *memberNet = lookup.netByID.lookup(member.net);
    if (!memberNet || member.offset >= memberNet->width ||
        member.offset > static_cast<uint64_t>(INT32_MAX))
      return std::nullopt;
    for (const NativeStateLayout::Driver *driver :
         lookup.coveringDrivers(member.net, member.offset))
      shape.contributions.push_back(
          {driver, static_cast<unsigned>(memberIndex)});
  }
  std::optional<RunResolutionForm> form = classifyRunResolutionForm(shape);
  if (!form)
    return std::nullopt;
  shape.form = *form;
  // Strength combination is commutative and associative; a fixed order keeps
  // generated IR deterministic across layouts and compile threads.
  llvm::sort(shape.contributions,
             [](const RunContribution &lhs, const RunContribution &rhs) {
               return std::pair(lhs.driver->id, lhs.member) <
                      std::pair(rhs.driver->id, rhs.member);
             });
  return shape;
}

// The next bit continues a run when its whole component is the previous bit's
// component moved by one bit, each member in a fixed direction, with the same
// contributions. A reversed port alias walks its member down.
bool bitShapeContinues(const BitShape &previous, const BitShape &next,
                       SmallVectorImpl<int> &directions) {
  if (next.bit != previous.bit + 1 || next.resolution != previous.resolution ||
      next.form != previous.form ||
      next.members.size() != previous.members.size() ||
      next.contributions != previous.contributions)
    return false;
  SmallVector<int, 2> steps;
  for (auto [lhs, rhs] : llvm::zip_equal(previous.members, next.members)) {
    if (rhs.net != lhs.net)
      return false;
    if (rhs.offset == lhs.offset + 1)
      steps.push_back(1);
    else if (lhs.offset != 0 && rhs.offset == lhs.offset - 1)
      steps.push_back(-1);
    else
      return false;
  }
  if (directions.empty()) {
    directions.assign(steps.begin(), steps.end());
    return true;
  }
  return llvm::equal(steps, directions);
}

void collectBitRuns(
    const NativeStateLayout &layout, const DriverLookupIndex &lookup,
    const NativeStateLayout::Net &net, unsigned firstBit, unsigned endBit,
    const std::optional<DenseSet<std::pair<uint64_t, uint64_t>>>
        &affectedComponents,
    DenseSet<std::pair<uint64_t, uint64_t>> &resolvedComponents,
    SmallVectorImpl<BitRun> &runs) {
  std::optional<BitShape> first, last;
  unsigned length = 0;
  SmallVector<int, 2> directions;
  auto flush = [&]() {
    if (first)
      runs.push_back({std::move(*first), length, std::move(directions)});
    first.reset();
    last.reset();
    length = 0;
    directions.clear();
  };
  for (unsigned bit = firstBit; bit < endBit; ++bit) {
    // Filter on the component before building its shape: a partial drive into
    // a wide net touches only a few of its bits.
    std::pair<uint64_t, uint64_t> canonical = canonicalBitOf(layout, net, bit);
    if ((affectedComponents && !affectedComponents->contains(canonical)) ||
        resolvedComponents.contains(canonical)) {
      flush();
      continue;
    }
    std::optional<BitShape> shape =
        shapeBitForLayout(layout, lookup, net, bit, canonical);
    if (!shape) {
      flush();
      continue;
    }
    if (last && !bitShapeContinues(*last, *shape, directions))
      flush();
    resolvedComponents.insert(canonical);
    if (!first)
      first = *shape;
    last = std::move(shape);
    ++length;
  }
  flush();
}

struct ContributionPlanes {
  Value value;
  Value unknown;
  sim::Strength strength0;
  sim::Strength strength1;
};

struct SharedDriverSlice {
  uint32_t handleID;
  uint64_t offset;
  uint8_t strength0;
  uint8_t strength1;
  bool reversed;
  bool directUnguarded;

  bool operator<(const SharedDriverSlice &other) const {
    return std::tie(handleID, offset, strength0, strength1, reversed,
                    directUnguarded) <
           std::tie(other.handleID, other.offset, other.strength0,
                    other.strength1, other.reversed, other.directUnguarded);
  }
};

struct SharedChunkKey {
  uint32_t resolution;
  uint8_t form;
  unsigned width;
  bool twoState;
  SmallVector<SharedDriverSlice, 8> slices;

  bool operator<(const SharedChunkKey &other) const {
    return std::tie(resolution, form, width, twoState, slices) <
           std::tie(other.resolution, other.form, other.width, other.twoState,
                    other.slices);
  }
};

std::optional<DirectStaticStateRange>
resolveStaticSliceDirectRange(const NativeStateLayout &layout,
                              uint32_t handleID, uint64_t offset,
                              unsigned width) {
  if (width == 0 || !layout.canAddress(handleID, /*allowGuarded=*/true))
    return std::nullopt;
  const NativeStateLayout::Bound *bound = layout.findBound(handleID);
  if (!bound || offset > bound->width || width > bound->width - offset)
    return std::nullopt;
  bool guarded = layout.guardedHandles.contains(handleID);
  return DirectStaticStateRange{
      bound->offset + offset,
      offset,
      handleID,
      guarded,
      offset == 0 && width == bound->width ? bound->containerWidth : 0,
      layout.packedStorage
          ? layout.packedStorage->get(bound->type, bound->offset, offset, width)
          : std::nullopt};
}

SharedChunkKey makeSharedChunkKey(const NativeStateLayout &layout,
                                  const BitRun &run, unsigned delta,
                                  unsigned width, bool twoState) {
  SharedChunkKey key;
  key.resolution = static_cast<uint32_t>(run.first.resolution);
  key.form = static_cast<uint8_t>(run.first.form);
  key.width = width;
  key.twoState = twoState;
  key.slices.reserve(run.first.contributions.size());
  for (const RunContribution &contribution : run.first.contributions) {
    bool rev =
        !run.directions.empty() && run.directions[contribution.member] < 0;
    uint64_t start = run.first.members[contribution.member].offset;
    uint64_t offset = rev ? start - delta - (width - 1) : start + delta;
    std::optional<DirectStaticStateRange> direct =
        resolveStaticSliceDirectRange(layout, contribution.driver->handleID,
                                      offset, width);
    bool directUnguarded = direct && !direct->guarded;
    key.slices.push_back({contribution.driver->handleID, offset,
                          static_cast<uint8_t>(contribution.driver->strength0),
                          static_cast<uint8_t>(contribution.driver->strength1),
                          rev && width > 1, directUnguarded});
  }
  return key;
}

struct WordBitwiseBuilder {
  OpBuilder &builder;
  Location loc;
  IntegerType type;
  Value zero;
  Value ones;
  DenseMap<Value, Value> inverted;

  WordBitwiseBuilder(OpBuilder &builder, Location loc, IntegerType type)
      : builder(builder), loc(loc), type(type) {}

  Value getZero() {
    if (!zero)
      zero = arith::ConstantOp::create(builder, loc, type,
                                       builder.getIntegerAttr(type, 0));
    return zero;
  }

  Value getOnes() {
    if (!ones)
      ones = arith::ConstantOp::create(
          builder, loc, type,
          builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth())));
    return ones;
  }

  static std::optional<bool> constantOf(Value value) {
    APInt bits;
    if (!matchPattern(value, m_ConstantInt(&bits)))
      return std::nullopt;
    if (bits.isZero())
      return false;
    if (bits.isAllOnes())
      return true;
    return std::nullopt;
  }

  Value mkNot(Value value) {
    if (auto known = constantOf(value))
      return *known ? getZero() : getOnes();
    Value &cached = inverted[value];
    if (!cached)
      cached = arith::XOrIOp::create(builder, loc, value, getOnes());
    return cached;
  }

  Value mkAnd(Value lhs, Value rhs) {
    if (auto c = constantOf(lhs))
      return *c ? rhs : getZero();
    if (auto c = constantOf(rhs))
      return *c ? lhs : getZero();
    if (lhs == rhs)
      return lhs;
    return arith::AndIOp::create(builder, loc, lhs, rhs);
  }

  Value mkOr(Value lhs, Value rhs) {
    if (auto c = constantOf(lhs))
      return *c ? getOnes() : rhs;
    if (auto c = constantOf(rhs))
      return *c ? getOnes() : lhs;
    if (lhs == rhs)
      return lhs;
    return arith::OrIOp::create(builder, loc, lhs, rhs);
  }

  Value mkXor(Value lhs, Value rhs) {
    if (auto c = constantOf(lhs))
      return *c ? mkNot(rhs) : rhs;
    if (auto c = constantOf(rhs))
      return *c ? mkNot(lhs) : lhs;
    if (lhs == rhs)
      return getZero();
    return arith::XOrIOp::create(builder, loc, lhs, rhs);
  }
};

/// IEEE 1800-2023 6.6.1, 6.6.3, 6.6.5, 6.6.6, 28.10, 28.11, 28.12: word-wise
/// resolution for all non-trireg net kinds and driver strength combinations.
/// Under --two-state, non-wand/non-supply0 equal-strength conflicts resolve to
/// 1 (bitwise OR) so plain shared nets need no per-driver z masks.
std::pair<Value, Value> emitWordResolution(
    OpBuilder &builder, Location loc, IntegerType type,
    sim::NetResolutionKind resolution, RunResolutionForm form,
    ArrayRef<ContributionPlanes> inputs, bool twoState = false) {
  WordBitwiseBuilder bw(builder, loc, type);
  using Kind = sim::NetResolutionKind;

  if (form == RunResolutionForm::StrongWire) {
    if (resolution == Kind::Supply0)
      return {bw.getZero(), bw.getZero()};
    if (resolution == Kind::Supply1)
      return {bw.getOnes(), bw.getZero()};
    if (inputs.empty()) {
      if (resolution == Kind::Tri0)
        return {bw.getZero(), bw.getZero()};
      if (resolution == Kind::Tri1)
        return {bw.getOnes(), bw.getZero()};
      return twoState ? std::pair{bw.getZero(), bw.getZero()}
                      : std::pair{bw.getOnes(), bw.getOnes()};
    }
    bool plainWire = resolution == Kind::Wire || resolution == Kind::Tri ||
                     resolution == Kind::UWire;
    bool allUniform = llvm::all_of(inputs, [&](const ContributionPlanes &in) {
      return in.strength0 == inputs.front().strength0 &&
             in.strength1 == inputs.front().strength1;
    });
    bool singleTier =
        allUniform &&
        (plainWire || inputs.front().strength0 == sim::Strength::Strong);
    if (twoState) {
      Value strongOr = bw.getZero();
      Value pullOr = resolution == Kind::Tri1 ? bw.getOnes() : bw.getZero();
      bool hasStrong = false;
      for (const ContributionPlanes &in : inputs) {
        if (singleTier || in.strength0 == sim::Strength::Strong) {
          hasStrong = true;
          strongOr = bw.mkOr(in.value, strongOr);
        } else {
          pullOr = bw.mkOr(in.value, pullOr);
        }
      }
      return {hasStrong ? strongOr : pullOr, bw.getZero()};
    }
    if (inputs.size() == 1 && singleTier) {
      Value v = inputs.front().value;
      Value u = inputs.front().unknown;
      if (resolution == Kind::Tri0) {
        Value notU = bw.mkNot(u);
        Value resV = bw.mkAnd(notU, v);
        Value notV = bw.mkNot(v);
        Value resU = bw.mkAnd(u, notV);
        return {resV, resU};
      }
      if (resolution == Kind::Tri1) {
        Value notV = bw.mkNot(v);
        Value resU = bw.mkAnd(u, notV);
        return {v, resU};
      }
      return {v, u};
    }

    Value strongNotL = bw.getOnes();
    Value strongH = bw.getZero();
    bool hasExplicitPull = false;
    Value pullNotL = resolution == Kind::Tri0 ? bw.getZero() : bw.getOnes();
    Value pullH = resolution == Kind::Tri1 ? bw.getOnes() : bw.getZero();
    for (const ContributionPlanes &in : inputs) {
      Value high = bw.mkXor(in.value, in.unknown);
      if (singleTier || in.strength0 == sim::Strength::Strong) {
        strongNotL = bw.mkAnd(in.value, strongNotL);
        strongH = bw.mkOr(high, strongH);
      } else {
        hasExplicitPull = true;
        pullNotL = bw.mkAnd(in.value, pullNotL);
        pullH = bw.mkOr(high, pullH);
      }
    }
    if (!hasExplicitPull) {
      if (resolution == Kind::Tri0) {
        Value resV = bw.mkAnd(strongNotL, strongH);
        Value strongL = bw.mkNot(strongNotL);
        Value resU = bw.mkAnd(strongL, strongH);
        return {resV, resU};
      }
      if (resolution == Kind::Tri1) {
        Value strongL = bw.mkNot(strongNotL);
        Value resU = bw.mkAnd(strongL, strongH);
        return {strongNotL, resU};
      }
      Value resU = bw.mkXor(strongNotL, strongH);
      return {strongNotL, resU};
    }
    Value strongL = bw.mkNot(strongNotL);
    Value strongActive = bw.mkOr(strongL, strongH);
    Value strongRelease = bw.mkNot(strongActive);
    Value pullL = bw.mkNot(pullNotL);
    Value remPullL = bw.mkAnd(strongRelease, pullL);
    Value remPullH = bw.mkAnd(strongRelease, pullH);
    Value totalL = bw.mkOr(strongL, remPullL);
    Value totalH = bw.mkOr(strongH, remPullH);
    Value notTotalL = bw.mkNot(totalL);
    Value resU = bw.mkXor(notTotalL, totalH);
    return {notTotalL, resU};
  }

  // IEEE 1800-2023 6.6.3 Table 6-3: uniform equal-strength wand/triand.
  // V = AND(v_i) is 1 iff all drivers are 1 or z; U = AND(u_i) is 1 iff all
  // are x or z; N0 = AND(v_i | u_i) is 0 iff any driver is a known 0.
  if (form == RunResolutionForm::WiredAnd) {
    if (inputs.empty())
      return twoState ? std::pair{bw.getZero(), bw.getZero()}
                      : std::pair{bw.getOnes(), bw.getOnes()};
    if (inputs.size() == 1)
      return {inputs.front().value,
              twoState ? bw.getZero() : inputs.front().unknown};
    if (twoState) {
      Value allV = bw.getOnes();
      for (const ContributionPlanes &in : inputs)
        allV = bw.mkAnd(in.value, allV);
      return {allV, bw.getZero()};
    }
    Value allV = bw.getOnes();
    Value allU = bw.getOnes();
    Value noZero = bw.getOnes();
    for (const ContributionPlanes &in : inputs) {
      allV = bw.mkAnd(in.value, allV);
      allU = bw.mkAnd(in.unknown, allU);
      Value notZero = bw.mkOr(in.value, in.unknown);
      noZero = bw.mkAnd(notZero, noZero);
    }
    Value allZ = bw.mkAnd(allV, allU);
    Value notV = bw.mkNot(allV);
    Value onlyX = bw.mkAnd(notV, noZero);
    Value resU = bw.mkOr(allZ, onlyX);
    return {allV, resU};
  }

  // IEEE 1800-2023 6.6.3 Table 6-4: uniform equal-strength wor/trior.
  // K1 = OR(v_i & ~u_i) is 1 iff any driver is a known 1; notL = AND(v_i) is 1
  // iff all drivers are 1 or z; H = OR(v_i ^ u_i) is 1 iff any is 1 or x.
  if (form == RunResolutionForm::WiredOr) {
    if (inputs.empty())
      return twoState ? std::pair{bw.getZero(), bw.getZero()}
                      : std::pair{bw.getOnes(), bw.getOnes()};
    if (inputs.size() == 1)
      return {inputs.front().value,
              twoState ? bw.getZero() : inputs.front().unknown};
    if (twoState) {
      Value anyV = bw.getZero();
      for (const ContributionPlanes &in : inputs)
        anyV = bw.mkOr(in.value, anyV);
      return {anyV, bw.getZero()};
    }
    Value knownOne = bw.getZero();
    Value notL = bw.getOnes();
    Value high = bw.getZero();
    for (const ContributionPlanes &in : inputs) {
      Value notU = bw.mkNot(in.unknown);
      Value dK1 = bw.mkAnd(in.value, notU);
      knownOne = bw.mkOr(dK1, knownOne);
      notL = bw.mkAnd(in.value, notL);
      Value dH = bw.mkXor(in.value, in.unknown);
      high = bw.mkOr(dH, high);
    }
    Value resV = bw.mkOr(knownOne, notL);
    Value notK1 = bw.mkNot(knownOne);
    Value unkNoOne = bw.mkXor(notL, high);
    Value resU = bw.mkAnd(notK1, unkNoOne);
    return {resV, resU};
  }

  // IEEE 1800-2023 28.11, 28.12: general multi-strength word resolution.
  // Track per-level possible and known 0/1 masks across active strength levels
  // 1..7, then scan from supply (7) down to small (1).
  if (inputs.size() == 1 &&
      (resolution == Kind::Wire || resolution == Kind::Tri ||
       resolution == Kind::UWire || resolution == Kind::WAnd ||
       resolution == Kind::WOr) &&
      inputs.front().strength0 != sim::Strength::HighZ &&
      inputs.front().strength1 != sim::Strength::HighZ)
    return {inputs.front().value, inputs.front().unknown};

  std::array<Value, 8> notP0, notK0, p1, k1;
  for (unsigned s = 1; s <= 7; ++s) {
    notP0[s] = bw.getOnes();
    notK0[s] = bw.getOnes();
    p1[s] = bw.getZero();
    k1[s] = bw.getZero();
  }
  uint8_t activeLevels = 0;
  uint8_t hasUnknown0 = 0;
  uint8_t hasUnknown1 = 0;
  for (const ContributionPlanes &in : inputs) {
    std::optional<bool> unkConst = WordBitwiseBuilder::constantOf(in.unknown);
    if (!unkConst || *unkConst) {
      if (unsigned s0 = static_cast<unsigned>(in.strength0))
        hasUnknown0 |= static_cast<uint8_t>(1u << s0);
      if (unsigned s1 = static_cast<unsigned>(in.strength1))
        hasUnknown1 |= static_cast<uint8_t>(1u << s1);
    }
  }
  switch (resolution) {
  case Kind::Tri0:
    notP0[5] = bw.getZero();
    notK0[5] = bw.getZero();
    activeLevels |= (1u << 5);
    break;
  case Kind::Tri1:
    p1[5] = bw.getOnes();
    k1[5] = bw.getOnes();
    activeLevels |= (1u << 5);
    break;
  case Kind::Supply0:
    notP0[7] = bw.getZero();
    notK0[7] = bw.getZero();
    activeLevels |= (1u << 7);
    break;
  case Kind::Supply1:
    p1[7] = bw.getOnes();
    k1[7] = bw.getOnes();
    activeLevels |= (1u << 7);
    break;
  default:
    break;
  }
  for (const ContributionPlanes &in : inputs) {
    unsigned s0 = static_cast<unsigned>(in.strength0);
    unsigned s1 = static_cast<unsigned>(in.strength1);
    if (s0 > 0) {
      activeLevels |= static_cast<uint8_t>(1u << s0);
      notP0[s0] = bw.mkAnd(in.value, notP0[s0]);
      if ((hasUnknown0 & (1u << s0)) != 0) {
        Value notZero = bw.mkOr(in.value, in.unknown);
        notK0[s0] = bw.mkAnd(notZero, notK0[s0]);
      }
    }
    if (s1 > 0) {
      activeLevels |= static_cast<uint8_t>(1u << s1);
      Value dP1 = bw.mkXor(in.value, in.unknown);
      p1[s1] = bw.mkOr(dP1, p1[s1]);
      if ((hasUnknown1 & (1u << s1)) != 0) {
        Value notU = bw.mkNot(in.unknown);
        Value dK1 = bw.mkAnd(in.value, notU);
        k1[s1] = bw.mkOr(dK1, k1[s1]);
      }
    }
  }
  bool isWAnd = resolution == Kind::WAnd;
  bool isWOr = resolution == Kind::WOr ||
               (twoState && resolution != Kind::WAnd &&
                resolution != Kind::Supply0);
  Value seenK0 = bw.getZero();
  Value seenK1 = bw.getZero();
  Value hasNeg = bw.getZero();
  Value hasPos = bw.getZero();
  for (int s = 7; s >= 1; --s) {
    if ((activeLevels & (1u << s)) == 0)
      continue;
    Value lvP0 = bw.mkNot(notP0[s]);
    Value lvK0 =
        (hasUnknown0 & (1u << s)) != 0 ? bw.mkNot(notK0[s]) : lvP0;
    Value lvK1 = (hasUnknown1 & (1u << s)) != 0 ? k1[s] : p1[s];
    Value blockNeg = isWOr ? bw.mkOr(seenK1, lvK1) : seenK1;
    Value blockPos = isWAnd ? bw.mkOr(seenK0, lvK0) : seenK0;
    Value allowNeg = bw.mkNot(blockNeg);
    Value allowPos = bw.mkNot(blockPos);
    Value survNeg = bw.mkAnd(lvP0, allowNeg);
    Value survPos = bw.mkAnd(p1[s], allowPos);
    hasNeg = bw.mkOr(hasNeg, survNeg);
    hasPos = bw.mkOr(hasPos, survPos);
    seenK0 = bw.mkOr(seenK0, lvK0);
    seenK1 = bw.mkOr(seenK1, lvK1);
  }
  if (twoState) {
    Value notHasNeg = bw.mkNot(hasNeg);
    return {bw.mkAnd(hasPos, notHasNeg), bw.getZero()};
  }
  Value anyKnown = bw.mkOr(seenK0, seenK1);
  Value notHasNeg = bw.mkNot(hasNeg);
  Value notHasPos = bw.mkNot(hasPos);
  Value knownOrNoPos = bw.mkOr(anyKnown, notHasPos);
  Value resV = bw.mkAnd(notHasNeg, knownOrNoPos);
  Value oneSide = bw.mkXor(hasNeg, hasPos);
  Value knownSide = bw.mkAnd(anyKnown, oneSide);
  Value resU = bw.mkNot(knownSide);
  return {resV, resU};
}

struct SharedDriverResolverTable {
  const NativeStateLayout *stateLayout = nullptr;
  const NativeStateLayout *cleanLayout = nullptr;
  std::shared_ptr<const DriverLookupIndex> stateIndex;
  std::shared_ptr<const DriverLookupIndex> cleanIndex;
  std::map<SharedChunkKey, StringAttr> chunks;

  StringAttr lookup(const SharedChunkKey &key) const {
    auto found = chunks.find(key);
    return found == chunks.end() ? StringAttr{} : found->second;
  }
};

namespace {

std::optional<SmallVector<const NativeStateLayout::Net *, 2>>
getBulkConnectedDriverNets(
    const NativeStateLayout &layout, const NativeStateLayout::Driver &driver,
    unsigned width, const NetByID &netByID, const DriversByNet &driversByNet,
    unsigned minimumWidth = bulkConnectedDriverMinWidth) {
  if (width < minimumWidth || layout.hasPassSwitch || driver.drivenLow != 0 ||
      driver.drivenWidth != width || driver.width != width ||
      driver.strength0 != sim::Strength::Strong ||
      driver.strength1 != sim::Strength::Strong ||
      !layout.directHandles.contains(driver.handleID) ||
      layout.guardedHandles.contains(driver.handleID))
    return std::nullopt;

  SmallVector<const NativeStateLayout::Net *, 2> nets;
  for (unsigned bit = 0; bit != width; ++bit) {
    std::pair<uint64_t, uint64_t> logical{driver.netId, bit};
    auto canonical = layout.connectivityCanonical.find(logical);
    if (canonical == layout.connectivityCanonical.end())
      return std::nullopt;
    auto foundComponent = layout.connectivityComponents.find(canonical->second);
    if (foundComponent == layout.connectivityComponents.end() ||
        foundComponent->second.size() < 2)
      return std::nullopt;
    ArrayRef<analysis::NetBit> component = foundComponent->second;

    auto resolution = layout.connectivityResolutions.find(canonical->second);
    if (resolution == layout.connectivityResolutions.end() ||
        resolution->second != sim::NetResolutionKind::Wire)
      return std::nullopt;

    if (bit == 0) {
      for (const analysis::NetBit &member : component) {
        if (member.offset != 0 || llvm::any_of(nets, [&](const auto *net) {
              return net->id == member.net;
            }))
          return std::nullopt;
        auto foundNet = netByID.find(member.net);
        if (foundNet == netByID.end() || foundNet->second->width != width ||
            foundNet->second->resolution != sim::NetResolutionKind::Wire ||
            !layout.directHandles.contains(foundNet->second->handleID) ||
            layout.guardedHandles.contains(foundNet->second->handleID) ||
            llvm::any_of(foundNet->second->propagationDelays,
                         [](const auto &delay) { return delay.has_value(); }))
          return std::nullopt;
        const NativeStateLayout::Net *net = foundNet->second;
        nets.push_back(net);
      }
    } else {
      if (component.size() != nets.size())
        return std::nullopt;
      for (const NativeStateLayout::Net *net : nets)
        if (!llvm::is_contained(component, analysis::NetBit{net->id, bit}))
          return std::nullopt;
    }

    // The component must have exactly one effective source, namely this
    // driver.  This excludes multi-driver nets, strength-pair banks, and any
    // alias whose apparently simple shape hides a competing contribution.
    unsigned contributions = 0;
    for (const analysis::NetBit &member : component) {
      auto foundDrivers = driversByNet.find(member.net);
      if (foundDrivers == driversByNet.end())
        continue;
      for (const NativeStateLayout::Driver *candidate : foundDrivers->second)
        if (member.offset >= candidate->drivenLow &&
            member.offset - candidate->drivenLow < candidate->drivenWidth) {
          if (candidate->id != driver.id)
            return std::nullopt;
          ++contributions;
        }
    }
    if (contributions != 1)
      return std::nullopt;
  }
  return nets;
}

const NativeStateLayout::Net *getBulkCapturedIsolatedDriverNet(
    const NativeStateLayout &layout, const NativeStateLayout::Driver &driver,
    unsigned width, const NetByID &netByID, const DriversByNet &driversByNet,
    const ConnectedNets &connectedNets,
    unsigned minimumWidth = bulkConnectedDriverMinWidth) {
  if (!layout.isolatedSingleDriverNets.contains(driver.netId) ||
      width < minimumWidth || layout.hasPassSwitch || driver.drivenLow != 0 ||
      driver.drivenWidth != width || driver.width != width ||
      driver.strength0 != sim::Strength::Strong ||
      driver.strength1 != sim::Strength::Strong ||
      !layout.directHandles.contains(driver.handleID) ||
      layout.guardedHandles.contains(driver.handleID) ||
      connectedNets.contains(driver.netId))
    return nullptr;
  auto foundNet = netByID.find(driver.netId);
  auto foundDrivers = driversByNet.find(driver.netId);
  if (foundNet == netByID.end() || foundNet->second->width != width ||
      foundDrivers == driversByNet.end() || foundDrivers->second.size() != 1 ||
      foundNet->second->resolution != sim::NetResolutionKind::Wire ||
      !layout.directHandles.contains(foundNet->second->handleID) ||
      layout.guardedHandles.contains(foundNet->second->handleID) ||
      llvm::any_of(foundNet->second->propagationDelays,
                   [](const auto &delay) { return delay.has_value(); }))
    return nullptr;
  return foundNet->second;
}

template <typename DriveOp>
class DriverDriveConversion final : public OpConversionPattern<DriveOp> {
public:
  using Base = OpConversionPattern<DriveOp>;
  using OneToNOpAdaptor = typename Base::OneToNOpAdaptor;

  DriverDriveConversion(
      const TypeConverter &converter, MLIRContext *context,
      const NativeStateLayout &layout, const NativeStateLayout &originalLayout,
      std::shared_ptr<const DriverLookupIndex> index,
      std::shared_ptr<const NativeStateLayout> cleanLayout,
      std::shared_ptr<const DriverLookupIndex> cleanIndex,
      std::shared_ptr<const DriverLookupIndex> resolutionIndex,
      std::shared_ptr<const SharedDriverResolverTable> sharedResolvers,
      std::shared_ptr<DenseMap<Operation *, Value>> deferredBankChanged,
      bool directState)
      : Base(converter, context), layout(layout),
        originalLayout(originalLayout), index(std::move(index)),
        cleanLayout(std::move(cleanLayout)), cleanIndex(std::move(cleanIndex)),
        resolutionIndex(std::move(resolutionIndex)),
        sharedResolvers(std::move(sharedResolvers)),
        deferredBankChanged(std::move(deferredBankChanged)),
        directState(directState) {
    // Guard materialization creates two marked drives, each lowered once.
    this->setHasBoundedRewriteRecursion();
  }

  LogicalResult
  matchAndRewrite(DriveOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    bool clean = native::has<native::CleanBulkDrive>(op);
    if (clean && !cleanLayout)
      return failure();
    const NativeStateLayout &layout = clean ? *cleanLayout : this->layout;
    const auto &index = clean ? cleanIndex : this->index;
    // Driver and net lookups; `index` alone also gates the bulk proofs.
    const DriverLookupIndex &lookup = index ? *index : *resolutionIndex;
    if (adaptor.getDriver().size() != 1 || adaptor.getValue().empty())
      return failure();
    Type sourceType = op.getValue().getType();
    Value driveValue = adaptor.getValue().front();
    std::optional<unsigned> sourceWidth = nativeStateWidth(sourceType);
    if (!sourceWidth)
      return failure();
    if constexpr (!std::is_same_v<DriveOp, sim::SimDriverDriveDelayedNetOp>) {
      // A single clean-boundary guard covers the driver contribution AND all
      // resolved aliases. A per-driver root guard is insufficient: forcing a
      // net leaves its driver unforced, but release needs the retained driver
      // contribution in canonical storage.
      if (cleanLayout && !native::has<native::GuardedBulkDrive>(op) &&
          !::talos::schedule::has<::talos::schedule::Field::DeferNetResolution>(
              op) &&
          !sim::has<sim::metadata::UserNetRawDrive>(op)) {
        auto id = native::get<native::DriverId>(op);
        auto found = id ? cleanIndex->driverByID.find(id.getUInt())
                        : cleanIndex->driverByID.end();
        std::optional<uint64_t> handle =
            resolveCFGConstantInteger(adaptor.getDriver().front());
        talos_rt_stable_handle_v1 decoded{};
        bool candidate = found != cleanIndex->driverByID.end() && handle &&
                         talos_rt_stable_handle_decode(*handle, &decoded) &&
                         decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
                         decoded.id == found->second->handleID &&
                         decoded.offset == 0;
        if (candidate) {
          const auto &driver = *found->second;
          candidate = getBulkCapturedIsolatedDriverNet(
                          *cleanLayout, driver, *sourceWidth,
                          cleanIndex->netByID, cleanIndex->driversByNet,
                          cleanIndex->connectedNets, 1) != nullptr ||
                      getBulkConnectedDriverNets(
                          *cleanLayout, driver, *sourceWidth,
                          cleanIndex->netByID, cleanIndex->driversByNet, 1)
                          .has_value();
        }
        if (candidate) {
          Block *head = rewriter.getInsertionBlock();
          Block *tail = rewriter.splitBlock(head, op->getIterator());
          Region *region = head->getParent();
          Block *fast = rewriter.createBlock(region, tail->getIterator());
          Block *slow = rewriter.createBlock(region, tail->getIterator());
          SmallVector<Value> results;
          for (Type type : op->getResultTypes())
            results.push_back(tail->addArgument(type, op.getLoc()));
          for (auto [block, useClean] :
               {std::pair{fast, true}, std::pair{slow, false}}) {
            rewriter.setInsertionPointToEnd(block);
            Operation *clone = rewriter.clone(*op);
            native::mark<native::GuardedBulkDrive>(clone);
            if (useClean)
              native::mark<native::CleanBulkDrive>(clone);
            cf::BranchOp::create(rewriter, op.getLoc(), tail,
                                 clone->getResults());
          }
          rewriter.setInsertionPointToEnd(head);
          Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
          Value address =
              LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                        "__talos_state_specialization_fast_v1");
          Value flag = LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI32Type(), address, 4);
          Value allowed = arith::CmpIOp::create(
              rewriter, op.getLoc(), arith::CmpIPredicate::ne, flag,
              llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), 0));
          markLikelyTrue(cf::CondBranchOp::create(rewriter, op.getLoc(),
                                                  allowed, fast, slow));
          rewriter.replaceOp(op, results);
          return success();
        }
      }
    }
    auto getDriver = [&](IntegerAttr id) -> const NativeStateLayout::Driver * {
      if (!id)
        return nullptr;
      return lookup.driverByID.lookup(static_cast<uint64_t>(id.getInt()));
    };
    const NativeStateLayout::Driver *affectedDriver =
        getDriver(native::get<native::DriverId>(op));
    // The target names no bit of the net (IEEE 1800-2023 11.5.1).
    if (affectedDriver && affectedDriver->drivenWidth == 0) {
      SmallVector<Value> unchanged;
      for (Type type : op->getResultTypes())
        unchanged.push_back(llvmConstant(rewriter, op.getLoc(), type, 0));
      rewriter.replaceOp(op, unchanged);
      return success();
    }
    std::optional<uint64_t> updateLow;
    if (auto low = native::get<native::DriverLow>(op);
        low && !low.getValue().isNegative() &&
        low.getValue().getActiveBits() <= 64) {
      updateLow = low.getValue().getZExtValue();
    } else {
      std::optional<uint64_t> encodedHandle =
          resolveCFGConstantInteger(adaptor.getDriver().front());
      talos_rt_stable_handle_v1 decodedHandle{};
      if (affectedDriver && encodedHandle &&
          talos_rt_stable_handle_decode(*encodedHandle, &decodedHandle) &&
          decodedHandle.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
          decodedHandle.id == affectedDriver->handleID &&
          decodedHandle.offset >= 0)
        updateLow = static_cast<uint64_t>(decodedHandle.offset);
    }
    // IEEE 1800-2023 6.6.1, 28.12.1: a mirror driver is the lone strong
    // contribution to every bit it drives, on a wire nothing can force or
    // release (ContributionMirrorAnalysis), so its slot always equals those
    // net bits. No generated code reads it and the runtime reads the net in
    // its place: skip both stores. The resolvers below take this drive's own
    // bits from the drive value, never from the slot. Checked before any IR
    // is created.
    bool mirror = native::has<native::MirrorContribution>(op);
    if (mirror) {
      uint64_t drivenLow = affectedDriver ? affectedDriver->drivenLow : 0;
      uint64_t drivenEnd =
          affectedDriver ? drivenLow + affectedDriver->drivenWidth : 0;
      if (sim::has<sim::metadata::UserNetRawDrive>(op) || !affectedDriver ||
          !updateLow || layout.hasPassSwitch || *updateLow < drivenLow ||
          *updateLow > drivenEnd || *sourceWidth > drivenEnd - *updateLow ||
          schedule::has<schedule::Field::DeferNetResolution>(op))
        return op.emitOpError(
            "mirror contribution drive has no static exclusive target");
    }
    IntegerType driveType = rewriter.getIntegerType(*sourceWidth);
    if (isa<FloatType>(sourceType))
      driveValue = arith::BitcastOp::create(rewriter, op.getLoc(), driveType,
                                            driveValue);
    auto integerConstant = [&](const APInt &value) {
      return arith::ConstantOp::create(
          rewriter, op.getLoc(), driveType,
          rewriter.getIntegerAttr(driveType, value));
    };
    Value driveUnknown =
        adaptor.getValue().size() == 2
            ? adaptor.getValue()[1]
            : integerConstant(APInt::getZero(driveType.getWidth()));
    // Delayed-net resolution runs in the runtime against the canonical state
    // planes. Route these driver stores through the generic state ABI so the
    // native globals and canonical image are updated together before the
    // resolver reads the contribution.
    // Without direct state the canonical image may be authoritative for
    // reads (see the caller of lowerPackedSimulationOperations).
    const NativeStateLayout *storeLayout = directState ? &layout : nullptr;
    if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveDelayedNetOp>)
      storeLayout = nullptr;
    // A string's value is its characters (IEEE 1800-2023 6.16,
    // lrm-2023.txt:6680-6683), and an implicit event needs a change of value
    // (9.4.2, 14782-14784). A drive of the characters the driver already
    // holds keeps its word, so a new handle with equal contents leaves the net
    // unchanged, as a store of one leaves a string variable. The slot is never
    // a mirror's (ContributionMirrorAnalysis); while it is undriven (Z) it
    // holds no string and the new word is driven.
    if (isa<sim::StringType>(sourceType)) {
      if (mirror)
        return op.emitOpError("string drive has no driver slot to compare");
      Value held = loadStatePlane(rewriter, *this->getTypeConverter(),
                                  op.getLoc(), adaptor.getDriver().front(),
                                  driveType, schedule::StatePlane::Value, false,
                                  layout.bitCount, storeLayout);
      Value heldUnknown = loadStatePlane(
          rewriter, *this->getTypeConverter(), op.getLoc(),
          adaptor.getDriver().front(), driveType, schedule::StatePlane::Unknown,
          true, layout.bitCount, storeLayout);
      Value driven = arith::CmpIOp::create(
          rewriter, op.getLoc(), arith::CmpIPredicate::eq, heldUnknown,
          integerConstant(APInt::getZero(driveType.getWidth())));
      Value previous = arith::SelectOp::create(rewriter, op.getLoc(), driven,
                                               held, driveValue);
      Value compared =
          LLVM::CallOp::create(
              rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
              getNativeRuntimeCallee(rewriter.getContext(),
                                     NativeRuntimeEntry::StringCompare),
              ValueRange{previous, driveValue})
              .getResult();
      Value equal = arith::CmpIOp::create(
          rewriter, op.getLoc(), arith::CmpIPredicate::eq, compared,
          llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), 0));
      driveValue = arith::SelectOp::create(rewriter, op.getLoc(), equal,
                                           previous, driveValue);
    }
    bool userRaw = sim::has<sim::metadata::UserNetRawDrive>(op);
    bool guardedKnownStore =
        schedule::has<schedule::Field::NativeKnownStore>(op);
    bool knownContribution = false;
    if constexpr (!std::is_same_v<DriveOp, sim::SimDriverDriveDelayedNetOp>) {
      if (!userRaw && affectedDriver && updateLow &&
          !schedule::has<schedule::Field::DeferNetResolution>(op) &&
          schedule::has<schedule::Field::EvalInductiveTwoStateAccess>(op) &&
          layout.isolatedPartitionedDriverNets.contains(
              affectedDriver->netId)) {
        const auto *net = lookup.netByID.lookup(affectedDriver->netId);
        uint64_t begin = affectedDriver->drivenLow;
        uint64_t end = begin + affectedDriver->drivenWidth;
        // IEEE 1800-2023 6.3.1, 6.6.1: without overrides, a strong exclusive
        // contribution equals its net bits at activation entry. The net
        // certificate proves these driver X/Z bits zero; the known-preserving
        // closure and this known RHS preserve them through the activation.
        // Limit this to contributing bits, not undriven driver padding.
        // Writable VPI deposits can break that equality (38.34), even when
        // the net is known and a clean-environment guard later succeeds.
        // Require direct handles in the ORIGINAL layout, not its clean copy.
        knownContribution =
            net && *updateLow >= begin && *updateLow <= end &&
            *sourceWidth <= end - *updateLow &&
            originalLayout.directHandles.contains(affectedDriver->handleID) &&
            originalLayout.directHandles.contains(net->handleID) &&
            !originalLayout.guardedHandles.contains(affectedDriver->handleID) &&
            !originalLayout.guardedHandles.contains(net->handleID);
      }
    }
    // A range certificate proves the old RESOLVED bits and new payload
    // known. Always retain raw contribution stores: a deferred drive in a
    // prior entry can leave raw X/Z behind a known resolved net (6.6.1).
    // Writable VPI/force can hide canonical net state too (38.34, 10.6.2), so
    // require direct, unguarded net handles in the ORIGINAL environment.
    bool knownPublication = false;
    if (guardedKnownStore && !userRaw && affectedDriver && updateLow &&
        !schedule::has<schedule::Field::DeferNetResolution>(op)) {
      uint64_t netID = affectedDriver->netId;
      bool exclusive = layout.isolatedPartitionedDriverNets.contains(netID);
      if (auto sparse = layout.isolatedSparseDriverRanges.find(netID);
          sparse != layout.isolatedSparseDriverRanges.end())
        exclusive |= llvm::any_of(sparse->second, [&](auto range) {
          return range.first <= *updateLow && *updateLow <= range.second &&
                 *sourceWidth <= range.second - *updateLow;
        });
      const auto *net = lookup.netByID.lookup(netID);
      knownPublication = exclusive && net &&
                         originalLayout.directHandles.contains(net->handleID) &&
                         !originalLayout.guardedHandles.contains(net->handleID);
    }
    IntegerType i1 = rewriter.getI1Type();
    auto boolean = [&](bool value) {
      return arith::ConstantOp::create(rewriter, op.getLoc(), i1,
                                       rewriter.getBoolAttr(value));
    };
    Value oldRawValue;
    Value oldRawUnknown;
    if (userRaw) {
      oldRawValue = loadStatePlane(rewriter, *this->getTypeConverter(),
                                   op.getLoc(), adaptor.getDriver().front(),
                                   driveType, schedule::StatePlane::Value,
                                   false, layout.bitCount, storeLayout);
      oldRawUnknown = loadStatePlane(rewriter, *this->getTypeConverter(),
                                     op.getLoc(), adaptor.getDriver().front(),
                                     driveType, schedule::StatePlane::Unknown,
                                     true, layout.bitCount, storeLayout);
    }
    Value driveValueChanged =
        mirror ? boolean(false)
               : storeStatePlane(rewriter, op.getLoc(),
                                 adaptor.getDriver().front(), driveValue,
                                 schedule::StatePlane::Value, layout.bitCount,
                                 storeLayout);
    Value driveUnknownChanged =
        knownContribution || mirror
            ? boolean(false)
            : storeStatePlane(rewriter, op.getLoc(),
                              adaptor.getDriver().front(), driveUnknown,
                              schedule::StatePlane::Unknown, layout.bitCount,
                              storeLayout);
    // Set when a resolver below would load this mirror drive's own slot.
    bool readsMirrorSlot = false;
    Value rawChanged = arith::OrIOp::create(
        rewriter, op.getLoc(), driveValueChanged, driveUnknownChanged);
    Value changed = boolean(false);
    if (!mirror &&
        saif::has<saif::Output>(op->template getParentOfType<ModuleOp>())) {
      Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
      Value ctx = LLVM::LoadOp::create(
          rewriter, op.getLoc(), pointer,
          LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                    "__talos_current_context"),
          8);
      LLVM::CallOp::create(
          rewriter, op.getLoc(), TypeRange{},
          getNativeRuntimeSymbol(NativeRuntimeEntry::SaifDriver),
          ValueRange{ctx, adaptor.getDriver().front(),
                     llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                                  *sourceWidth)});
    }
    // A conditional gate stores its complementary low-polarity bank before
    // its high-polarity bank. The first store deliberately stops here so the
    // second drive resolves and publishes one atomic logical transition.
    bool deferResolution =
        ::talos::schedule::has<::talos::schedule::Field::DeferNetResolution>(
            op);
    if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveDelayedNetOp>)
      deferResolution = op.getDeferResolution();
    if (deferResolution) {
      // If the matching high bank of this strength pair follows in the same
      // block without intervening side effects, pass this bank's change flag
      // forward so the pair can skip resolution when neither bank changed.
      if (!userRaw && !mirror && affectedDriver &&
          affectedDriver->strengthBank == 0 && affectedDriver->strengthGroup &&
          deferredBankChanged) {
        auto isPairedHighDrive = [&](Operation *candidate) -> bool {
          if (!isa<sim::SimDriverDriveOp, sim::SimDriverDriveChangedOp>(
                  candidate))
            return false;
          if (schedule::has<schedule::Field::DeferNetResolution>(candidate) ||
              sim::has<sim::metadata::UserNetRawDrive>(candidate))
            return false;
          const NativeStateLayout::Driver *pairDriver =
              getDriver(native::get<native::DriverId>(candidate));
          if (!pairDriver || pairDriver->strengthBank != 1 ||
              pairDriver->strengthGroup != affectedDriver->strengthGroup)
            return false;
          std::optional<unsigned> pairWidth =
              nativeStateWidth(candidate->getOperand(1).getType());
          if (!pairWidth || *pairWidth != *sourceWidth)
            return false;
          std::optional<uint64_t> pairLow;
          if (auto low = native::get<native::DriverLow>(candidate);
              low && !low.getValue().isNegative() &&
              low.getValue().getActiveBits() <= 64)
            pairLow = low.getValue().getZExtValue();
          if (updateLow != pairLow)
            return false;
          return true;
        };
        for (Operation *next = op->getNextNode(); next;
             next = next->getNextNode()) {
          if (isPairedHighDrive(next)) {
            (*deferredBankChanged)[next] = rawChanged;
            break;
          }
          if (!isMemoryEffectFree(next) &&
              !isa<sim::SimPackedUnflattenOp, sim::SimPackedFlattenOp,
                   sim::SimDriverExtractOp, sim::SimContextDriverOp,
                   sim::SimLogicFromBitsOp, sim::SimLogicConstantOp>(next))
            break;
        }
      }
      if (userRaw) {
        if (isa<FloatType>(sourceType)) {
          Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
          auto save = [&](Value value) {
            Value storage =
                entryAlloca(rewriter, op.getLoc(), value.getType(), 1, 1);
            LLVM::StoreOp::create(rewriter, op.getLoc(), value, storage, 1);
            return storage;
          };
          Value contextAddress = LLVM::AddressOfOp::create(
              rewriter, op.getLoc(), pointer, "__talos_current_context");
          Value runtimeContext = LLVM::LoadOp::create(
              rewriter, op.getLoc(), pointer, contextAddress, 8);
          LLVM::CallOp::create(
              rewriter, op.getLoc(), TypeRange{},
              getNativeRuntimeCallee(
                  rewriter.getContext(),
                  NativeRuntimeEntry::SchedulerRealTransition),
              ValueRange{runtimeContext, adaptor.getDriver().front(),
                         llvmConstant(rewriter, op.getLoc(),
                                      rewriter.getI32Type(), *sourceWidth),
                         save(oldRawValue), save(driveValue)});
        } else {
          notifySignal(
              rewriter, op.getLoc(), adaptor.getDriver().front(), *sourceWidth,
              oldRawValue, oldRawUnknown, driveValue, driveUnknown,
              std::nullopt,
              ::talos::schedule::get<schedule::metadata::evalSourceOwner>(op));
        }
      }
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
        rewriter.replaceOp(op, changed);
      else
        rewriter.eraseOp(op);
      return success();
    }

    if (std::is_same_v<DriveOp, sim::SimDriverDriveDelayedNetOp> ||
        layout.hasPassSwitch) {
      const auto *driver = affectedDriver;
      if (!driver)
        return failure();
      uint64_t begin = driver->offset + driver->drivenLow;
      uint64_t end = begin + driver->drivenWidth;
      Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
      Type i32 = rewriter.getI32Type();
      Type i64 = rewriter.getI64Type();
      Value contextAddress = LLVM::AddressOfOp::create(
          rewriter, op.getLoc(), pointer, "__talos_current_context");
      Value runtimeContext = LLVM::LoadOp::create(rewriter, op.getLoc(),
                                                  pointer, contextAddress, 8);
      Value status =
          LLVM::CallOp::create(
              rewriter, op.getLoc(), TypeRange{i32},
              getNativeRuntimeCallee(
                  rewriter.getContext(),
                  NativeRuntimeEntry::SchedulerResolveDrivers),
              ValueRange{runtimeContext,
                         llvmConstant(rewriter, op.getLoc(), i64, begin),
                         llvmConstant(rewriter, op.getLoc(), i64, end)})
              .getResult();
      LLVM::CallOp::create(
          rewriter, op.getLoc(), TypeRange{},
          getNativeRuntimeCallee(rewriter.getContext(),
                                 NativeRuntimeEntry::SchedulerFail),
          ValueRange{runtimeContext, status});
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
        rewriter.replaceOp(op, rawChanged);
      else
        rewriter.eraseOp(op);
      return success();
    }
    // A store below can end a held put and publish the rest of that put, and
    // each transition call can run the callbacks of its net. With writable
    // VPI, a callback in between would see a part of the new values, or write
    // a connected net whose own change is not captured yet, and that change
    // would be lost. Hold the callbacks until every net of the component is
    // published (IEEE 1800-2023 38.34, 38.36.1). An eval body needs no hold:
    // watching any net of the component moves the body's owner to bytecode.
    bool holdCallbacks =
        affectedDriver &&
        lookup.connectedNets.contains(affectedDriver->netId) &&
        !schedule::hasEvalRoles(
            op->template getParentOfType<FunctionOpInterface>(),
            schedule::EvalRole::EvalBody) &&
        runtime::bitEnumContainsAny(
            runtime::getExecutionFlags(
                op->template getParentOfType<ModuleOp>()),
            runtime::ExecutionFlags::VPIWrite);
    auto publishTogether = [&](size_t count, auto publish) {
      if (!holdCallbacks || count < 2) {
        publish();
        return;
      }
      Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
      Value runtimeContext = LLVM::LoadOp::create(
          rewriter, op.getLoc(), pointer,
          LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                    "__talos_current_context"),
          8);
      Value held =
          LLVM::CallOp::create(
              rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
              getNativeRuntimeCallee(rewriter.getContext(),
                                     NativeRuntimeEntry::VpiChangesHold),
              ValueRange{runtimeContext})
              .getResult();
      publish();
      LLVM::CallOp::create(
          rewriter, op.getLoc(), TypeRange{},
          getNativeRuntimeCallee(rewriter.getContext(),
                                 NativeRuntimeEntry::VpiChangesRelease),
          ValueRange{runtimeContext, held});
    };
    std::optional<uint64_t> affectedNet;
    if (auto netID = native::get<native::NetId>(op))
      affectedNet = netID.getInt();
    const NativeStateLayout::Driver *exactDriver = nullptr;
    if (native::has<native::ExactDriverRange>(op)) {
      auto driverID = native::get<native::DriverId>(op);
      if (!driverID)
        return failure();
      const NativeStateLayout::Driver *driver = getDriver(driverID);
      if (!driver || driver->drivenWidth != *sourceWidth)
        return failure();
      exactDriver = driver;
    }

    // A statically addressed partial driver update can only change the
    // connectivity components reached by the bits written by this operation.
    // Keep that exact component set in the compiler: expanding every scalar
    // gate drive across every bit of its packed destination makes native IR
    // quadratic in a generated primitive array.  If either the descriptor or
    // the address remains dynamic, leave the set absent and retain the
    // conservative whole-net lowering below.
    std::optional<DenseSet<std::pair<uint64_t, uint64_t>>> affectedComponents;
    if (affectedDriver && updateLow) {
      if (*updateLow <= affectedDriver->width &&
          *sourceWidth <= affectedDriver->width - *updateLow) {
        uint64_t drivenLow = affectedDriver->drivenLow;
        uint64_t drivenEnd = drivenLow + affectedDriver->drivenWidth;
        uint64_t updateEnd = *updateLow + *sourceWidth;
        uint64_t begin = std::max(*updateLow, drivenLow);
        uint64_t end = std::min(updateEnd, drivenEnd);
        affectedComponents.emplace();
        for (uint64_t bit = begin; bit < end; ++bit) {
          std::pair<uint64_t, uint64_t> component{affectedDriver->netId, bit};
          auto canonical = layout.connectivityCanonical.find(component);
          if (canonical != layout.connectivityCanonical.end())
            component = canonical->second;
          affectedComponents->insert(component);
        }
      }
    }

    // A full-width drive into an isolated net with one driver needs no
    // bitwise resolution: the resolved value is the driver value. Keep this
    // vector-shaped through LLVM lowering so very wide constants do not turn
    // into millions of scalar loads, selects, and stores.
    SmallVector<const NativeStateLayout::Net *, 2> bulkNets;
    if (index && exactDriver)
      if (auto connected = getBulkConnectedDriverNets(
              layout, *exactDriver, *sourceWidth, index->netByID,
              index->driversByNet, clean ? 1 : bulkConnectedDriverMinWidth))
        bulkNets = std::move(*connected);
    if (bulkNets.empty() && index && exactDriver)
      if (const NativeStateLayout::Net *isolated =
              getBulkCapturedIsolatedDriverNet(
                  layout, *exactDriver, *sourceWidth, index->netByID,
                  index->driversByNet, index->connectedNets,
                  clean ? 1 : bulkConnectedDriverMinWidth))
        bulkNets.push_back(isolated);
    if (bulkNets.empty() && native::has<native::WholeDriver>(op)) {
      auto driverID = native::get<native::DriverId>(op);
      const NativeStateLayout::Driver *driver = getDriver(driverID);
      if (driver) {
        const NativeStateLayout::Net *net =
            lookup.netByID.lookup(driver->netId);
        auto foundDrivers = lookup.driversByNet.find(driver->netId);
        bool onlyDriver = foundDrivers != lookup.driversByNet.end() &&
                          foundDrivers->second.size() == 1;
        bool connected = lookup.connectedNets.contains(driver->netId);
        if (net && onlyDriver && !connected && driver->drivenLow == 0 &&
            driver->drivenWidth == driver->width &&
            driver->width == net->width && driveType.getWidth() == net->width &&
            static_cast<uint32_t>(net->resolution) <
                static_cast<uint32_t>(sim::NetResolutionKind::Tri0) &&
            driver->strength0 != sim::Strength::HighZ &&
            driver->strength1 != sim::Strength::HighZ)
          bulkNets.push_back(net);
      }
    }
    if (!bulkNets.empty()) {
      struct BulkPublication {
        const NativeStateLayout::Net *net;
        Value handle;
        Value oldValue;
        Value oldUnknown;
        Value value;
        Value unknown;
        bool known;
      };
      SmallVector<BulkPublication, 2> bulkPublications;
      for (const NativeStateLayout::Net *net : bulkNets) {
        // IEEE 1800-2023 6.3.1, 6.6.1: the activation input certificate proves
        // this isolated net and its new value known. Its zero unknown plane
        // remains valid without another check at each drive. Connected or
        // competing contributions have no such implication. Keep the driver
        // contribution stores above for canonical state and force/release
        // (10.6.2); writable VPI retains the activation's clean-state guard.
        bool known =
            !net->fourState ||
            ((schedule::has<schedule::Field::EvalInductiveTwoStateAccess>(op) ||
              knownPublication) &&
             affectedDriver && affectedDriver->netId == net->id &&
             layout.isolatedSingleDriverNets.contains(net->id));
        Value netHandle = arith::ConstantOp::create(
            rewriter, op.getLoc(), rewriter.getI64Type(),
            rewriter.getI64IntegerAttr(
                encodeNativeStaticHandle(net->handleID)));
        Value oldValue =
            loadStatePlane(rewriter, *this->getTypeConverter(), op.getLoc(),
                           netHandle, driveType, schedule::StatePlane::Value,
                           false, layout.bitCount, &layout);
        Value oldUnknown =
            !known ? loadStatePlane(rewriter, *this->getTypeConverter(),
                                    op.getLoc(), netHandle, driveType,
                                    schedule::StatePlane::Unknown, true,
                                    layout.bitCount, &layout)
                   : integerConstant(APInt::getZero(driveType.getWidth()));
        Value publishValue = driveValue;
        Value publishUnknown = driveUnknown;
        if (!net->fourState) {
          Value allOnes =
              integerConstant(APInt::getAllOnes(driveType.getWidth()));
          publishValue = arith::AndIOp::create(
              rewriter, op.getLoc(), driveValue,
              arith::XOrIOp::create(rewriter, op.getLoc(), driveUnknown,
                                    allOnes));
          publishUnknown =
              integerConstant(APInt::getZero(driveType.getWidth()));
        }
        bulkPublications.push_back({net, netHandle, oldValue, oldUnknown,
                                    publishValue, publishUnknown, known});
      }
      publishTogether(bulkPublications.size(), [&] {
        // Publish every collapsed-net member before notifying any observer,
        // just like the scalar resolver below, so an alias transition is
        // atomic.
        for (const BulkPublication &publication : bulkPublications) {
          Value valueChanged = storeStatePlane(
              rewriter, op.getLoc(), publication.handle, publication.value,
              schedule::StatePlane::Value, layout.bitCount, &layout);
          // A two-state net's unknown plane is permanently zero. A certified
          // four-state net stays known for this activation; its fallback still
          // publishes X/Z transitions and invalidates the certificate.
          Value unknownChanged =
              !publication.known
                  ? storeStatePlane(rewriter, op.getLoc(), publication.handle,
                                    publication.unknown,
                                    schedule::StatePlane::Unknown,
                                    layout.bitCount, &layout)
                  : boolean(false);
          changed = arith::OrIOp::create(
              rewriter, op.getLoc(), changed,
              arith::OrIOp::create(rewriter, op.getLoc(), valueChanged,
                                   unknownChanged));
        }
        for (const BulkPublication &publication : bulkPublications)
          notifySignal(
              rewriter, op.getLoc(), publication.handle, publication.net->width,
              publication.oldValue, publication.oldUnknown, publication.value,
              publication.net->fourState ? publication.unknown : Value{},
              resolveDirectStaticStateRange(publication.handle,
                                            publication.net->width, &layout),
              ::talos::schedule::get<schedule::metadata::evalSourceOwner>(op));
      });
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
        rewriter.replaceOp(op, changed);
      else
        rewriter.eraseOp(op);
      return success();
    }

    struct Publication {
      Value handle;
      Value oldValue;
      Value oldUnknown;
      Value value;
      Value unknown;
      bool fourState;
      std::optional<DirectStaticStateRange> directRange;
      unsigned width = 1;
      bool storeUnknown = true;
    };
    SmallVector<Publication> publications;
    DenseSet<std::pair<uint64_t, uint64_t>> resolvedComponents;
    bool twoStateModule =
        native::has<native::TwoState>(op->template getParentOfType<ModuleOp>());

    // Reject before emitting anything for an earlier net.
    if (exactDriver)
      for (const NativeStateLayout::Net &net : layout.netLayouts)
        if ((!affectedNet || net.id == *affectedNet) &&
            exactDriver->drivenLow + exactDriver->drivenWidth > net.width)
          return failure();

    // Pre-collect word-resolvable runs and inspect whether any bit falls back
    // to scalar strength resolution so we can guard unchanged multi-driver
    // updates before emitting resolution IR.
    SmallVector<BitRun, 4> collectedRuns;
    bool hasScalarBits = false;
    bool hasSupplyInTwoState = false;
    unsigned maxContributions = 0;
    {
      DenseSet<std::pair<uint64_t, uint64_t>> seenComponents;
      for (const NativeStateLayout::Net &net : layout.netLayouts) {
        if (affectedNet && net.id != *affectedNet)
          continue;
        unsigned firstBit = exactDriver ? exactDriver->drivenLow : 0;
        unsigned endBit =
            exactDriver ? exactDriver->drivenLow + exactDriver->drivenWidth
                        : net.width;
        size_t before = collectedRuns.size();
        collectBitRuns(layout, lookup, net, firstBit, endBit,
                       affectedComponents, seenComponents, collectedRuns);
        for (size_t i = before; i < collectedRuns.size(); ++i) {
          const BitShape &first = collectedRuns[i].first;
          maxContributions = std::max<unsigned>(maxContributions,
                                                first.contributions.size());
          if (twoStateModule &&
              (first.resolution == sim::NetResolutionKind::Supply0 ||
               first.resolution == sim::NetResolutionKind::Supply1))
            hasSupplyInTwoState = true;
        }
        for (unsigned bit = firstBit; bit < endBit; ++bit) {
          std::pair<uint64_t, uint64_t> canonical =
              canonicalBitOf(layout, net, bit);
          if (affectedComponents && !affectedComponents->contains(canonical))
            continue;
          if (!seenComponents.contains(canonical)) {
            hasScalarBits = true;
            break;
          }
        }
      }
      resolvedComponents = std::move(seenComponents);
    }

    Value skipCondition = rawChanged;
    bool hasPairedBank0 = false;
    if (affectedDriver && affectedDriver->strengthBank == 1 &&
        deferredBankChanged) {
      if (Value bank0Changed = deferredBankChanged->lookup(op.getOperation())) {
        skipCondition =
            arith::OrIOp::create(rewriter, op.getLoc(), bank0Changed,
                                 rawChanged);
        hasPairedBank0 = true;
      }
    }
    bool rawAlwaysChanged = false;
    {
      APInt rawConst;
      if (matchPattern(skipCondition, m_ConstantInt(&rawConst)) &&
          rawConst.isAllOnes())
        rawAlwaysChanged = true;
    }
    bool bankSafe =
        affectedDriver && (!affectedDriver->strengthBank || hasPairedBank0);
    bool skipIfUnchanged =
        !mirror && !userRaw && bankSafe && !hasScalarBits &&
        maxContributions > 2 && !hasSupplyInTwoState && !rawAlwaysChanged;
    Block *skipContinuation = nullptr;
    BlockArgument skipChangedArg = nullptr;
    if (skipIfUnchanged) {
      Block *head = rewriter.getInsertionBlock();
      skipContinuation = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Region *region = head->getParent();
      Block *resolveBlock =
          rewriter.createBlock(region, skipContinuation->getIterator());
      rewriter.setInsertionPointToEnd(head);
      SmallVector<Value, 1> skipArgs;
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>) {
        skipChangedArg = skipContinuation->addArgument(i1, op.getLoc());
        skipArgs.push_back(boolean(false));
      }
      cf::CondBranchOp::create(rewriter, op.getLoc(), skipCondition,
                               resolveBlock, ValueRange{}, skipContinuation,
                               skipArgs);
      rewriter.setInsertionPointToEnd(resolveBlock);
    }

    auto resolveRun = [&](const BitRun &run) {
      const BitShape &first = run.first;
      unsigned length = run.length;
      ArrayRef<int> directions = run.directions;
      bool supplyDominated =
          (first.resolution == sim::NetResolutionKind::Supply0 ||
           first.resolution == sim::NetResolutionKind::Supply1) &&
          !hasSupplyContribution(first.contributions);
      auto reversed = [&](unsigned member) {
        return !directions.empty() && directions[member] < 0;
      };
      for (unsigned delta = 0; delta < length; delta += 64) {
        unsigned width = std::min(64u, length - delta);
        IntegerType type = rewriter.getIntegerType(width);
        Value zero;
        Value ones;
        auto getZero = [&]() {
          if (!zero)
            zero = arith::ConstantOp::create(
                rewriter, op.getLoc(), type, rewriter.getIntegerAttr(type, 0));
          return zero;
        };
        auto getOnes = [&]() {
          if (!ones)
            ones = arith::ConstantOp::create(
                rewriter, op.getLoc(), type,
                rewriter.getIntegerAttr(type, APInt::getAllOnes(width)));
          return ones;
        };
        auto constantOf = [&](Value plane) -> std::optional<bool> {
          APInt bits;
          if (!matchPattern(plane, m_ConstantInt(&bits)))
            return std::nullopt;
          if (bits.isZero())
            return false;
          if (bits.isAllOnes())
            return true;
          return std::nullopt;
        };
        // The storage slice holding this chunk of a member's bits. A reversed
        // member holds them in descending order, so its slice is reflected
        // into run order on load and back on publication.
        auto sliceLow = [&](unsigned member) -> uint64_t {
          uint64_t start = first.members[member].offset;
          return reversed(member) ? start - delta - (width - 1) : start + delta;
        };
        auto inRunOrder = [&](unsigned member, Value slice) -> Value {
          if (!reversed(member) || width == 1 || constantOf(slice))
            return slice;
          return LLVM::BitReverseOp::create(rewriter, op.getLoc(), type, slice);
        };
        auto handleAt = [&](uint32_t handleID, uint64_t offset) {
          return arith::ConstantOp::create(
              rewriter, op.getLoc(), rewriter.getI64Type(),
              rewriter.getI64IntegerAttr(encodeNativeStaticHandle(
                  handleID, static_cast<int32_t>(offset))));
        };
        // This drive's own contribution is the value just stored. Using it
        // directly lets a two-state drive, proven at compile time or running
        // in a known-state copy, cofactor its unknown plane away.
        auto ownSlice = [&](Value plane, uint64_t offset) -> Value {
          Value shifted = plane;
          if (offset != *updateLow)
            shifted = rewriter.createOrFold<arith::ShRUIOp>(
                op.getLoc(), plane,
                arith::ConstantOp::create(
                    rewriter, op.getLoc(), driveType,
                    rewriter.getIntegerAttr(driveType, offset - *updateLow)));
          if (driveType.getWidth() == width)
            return shifted;
          return rewriter.createOrFold<arith::TruncIOp>(op.getLoc(), type,
                                                        shifted);
        };
        DenseMap<Value, Value> inverted;
        auto invert = [&](Value value) {
          Value &result = inverted[value];
          if (!result)
            result =
                arith::XOrIOp::create(rewriter, op.getLoc(), value, getOnes());
          return result;
        };

        Value resolvedValue;
        Value resolvedUnknown;
        // Check constant-dominated outcomes before loading other drivers:
        // supply0/supply1 without supply-strength drivers, or a known 0 on
        // uniform wand / known 1 on uniform wor (IEEE 1800-2023 6.6.3, 6.6.6).
        bool dominated = false;
        if (supplyDominated) {
          resolvedValue = first.resolution == sim::NetResolutionKind::Supply1
                              ? getOnes()
                              : getZero();
          resolvedUnknown = getZero();
          dominated = true;
        } else if ((first.form == RunResolutionForm::WiredAnd ||
                    first.form == RunResolutionForm::WiredOr) &&
                   affectedDriver && updateLow) {
          for (const RunContribution &contribution : first.contributions) {
            if (contribution.driver != affectedDriver)
              continue;
            uint64_t offset = sliceLow(contribution.member);
            if (offset < *updateLow ||
                offset + width > *updateLow + *sourceWidth)
              continue;
            Value ownV = ownSlice(driveValue, offset);
            Value ownU =
                twoStateModule ? getZero() : ownSlice(driveUnknown, offset);
            std::optional<bool> cv = constantOf(ownV);
            std::optional<bool> cu = constantOf(ownU);
            if (first.form == RunResolutionForm::WiredAnd && cv && !*cv && cu &&
                !*cu) {
              resolvedValue = getZero();
              resolvedUnknown = getZero();
              dominated = true;
              break;
            }
            if (first.form == RunResolutionForm::WiredOr && cv && *cv && cu &&
                !*cu) {
              resolvedValue = getOnes();
              resolvedUnknown = getZero();
              dominated = true;
              break;
            }
          }
        }
        if (!dominated) {
          StringAttr helperName;
          if (!mirror && first.contributions.size() > maximumRunContributions &&
              sharedResolvers) {
            SharedChunkKey key =
                makeSharedChunkKey(layout, run, delta, width, twoStateModule);
            helperName = sharedResolvers->lookup(key);
          }
          if (helperName) {
            auto resultType = LLVM::LLVMStructType::getLiteral(
                rewriter.getContext(), {type, type});
            Value packed = LLVM::CallOp::create(rewriter, op.getLoc(),
                                                TypeRange{resultType},
                                                helperName, ValueRange{})
                               .getResult();
            resolvedValue =
                LLVM::ExtractValueOp::create(rewriter, op.getLoc(), packed, 0);
            resolvedUnknown =
                LLVM::ExtractValueOp::create(rewriter, op.getLoc(), packed, 1);
          } else {
            SmallVector<ContributionPlanes, 4> inputs;
            inputs.reserve(first.contributions.size());
            for (const RunContribution &contribution : first.contributions) {
              const NativeStateLayout::Driver &driver = *contribution.driver;
              uint64_t offset = sliceLow(contribution.member);
              Value v;
              Value u;
              if (&driver == affectedDriver && updateLow &&
                  offset >= *updateLow &&
                  offset + width <= *updateLow + *sourceWidth) {
                v = inRunOrder(contribution.member,
                               ownSlice(driveValue, offset));
                u = twoStateModule
                        ? getZero()
                        : inRunOrder(contribution.member,
                                     ownSlice(driveUnknown, offset));
              } else {
                readsMirrorSlot |= mirror && &driver == affectedDriver;
                Value handle = handleAt(driver.handleID, offset);
                Value loadedV = loadStatePlane(
                    rewriter, *this->getTypeConverter(), op.getLoc(), handle,
                    type, schedule::StatePlane::Value, false, layout.bitCount,
                    &layout);
                v = inRunOrder(contribution.member, loadedV);
                if (twoStateModule) {
                  u = getZero();
                } else {
                  Value loadedU = loadStatePlane(
                      rewriter, *this->getTypeConverter(), op.getLoc(), handle,
                      type, schedule::StatePlane::Unknown, true,
                      layout.bitCount, &layout);
                  u = inRunOrder(contribution.member, loadedU);
                }
              }
              inputs.push_back({v, u, driver.strength0, driver.strength1});
            }
            std::tie(resolvedValue, resolvedUnknown) =
                emitWordResolution(rewriter, op.getLoc(), type,
                                   first.resolution, first.form, inputs,
                                   twoStateModule);
          }
        }
        for (auto [memberIndex, member] : llvm::enumerate(first.members)) {
          const NativeStateLayout::Net &memberNet =
              *lookup.netByID.lookup(member.net);
          Value netHandle = handleAt(memberNet.handleID, sliceLow(memberIndex));
          Value oldValue = loadStatePlane(
              rewriter, *this->getTypeConverter(), op.getLoc(), netHandle, type,
              schedule::StatePlane::Value, false, layout.bitCount, &layout);
          // IEEE 1800-2023 6.3.1, 6.6.1: a certified known drive preserves
          // knownness on its exclusive bits. Other disjoint drivers do not
          // participate in this slice's resolution. The entry certificate
          // covers the old net value; the four-state path still publishes
          // X/Z changes and invalidates that certificate.
          bool certified =
              (schedule::has<schedule::Field::EvalInductiveTwoStateAccess>(
                   op) &&
               layout.isolatedPartitionedDriverNets.contains(memberNet.id)) ||
              knownPublication;
          bool known = !memberNet.fourState ||
                       (certified && affectedDriver &&
                        affectedDriver->netId == memberNet.id &&
                        first.contributions.size() == 1 &&
                        first.contributions.front().driver == affectedDriver);
          Value oldUnknown =
              !known ? loadStatePlane(rewriter, *this->getTypeConverter(),
                                      op.getLoc(), netHandle, type,
                                      schedule::StatePlane::Unknown, true,
                                      layout.bitCount, &layout)
                     : getZero();
          Value publishValue = resolvedValue;
          if (!memberNet.fourState) {
            Value invUnknown = invert(resolvedUnknown);
            publishValue = arith::AndIOp::create(rewriter, op.getLoc(),
                                                 resolvedValue, invUnknown);
          }
          Value publishUnknown =
              memberNet.fourState ? resolvedUnknown : getZero();
          unsigned index = static_cast<unsigned>(memberIndex);
          Value orderedValue = inRunOrder(index, publishValue);
          Value orderedUnknown = inRunOrder(index, publishUnknown);
          publications.push_back(
              {netHandle, oldValue, oldUnknown, orderedValue, orderedUnknown,
               memberNet.fourState,
               resolveDirectStaticStateRange(netHandle, width, &layout), width,
               !known});
        }
      }
    };
    for (const BitRun &run : collectedRuns)
      resolveRun(run);
    if (hasScalarBits)
      for (const NativeStateLayout::Net &net : layout.netLayouts) {
        if (affectedNet && net.id != *affectedNet)
          continue;
        unsigned firstBit = exactDriver ? exactDriver->drivenLow : 0;
        unsigned endBit =
            exactDriver ? exactDriver->drivenLow + exactDriver->drivenWidth
                        : net.width;
        for (unsigned bit = firstBit; bit < endBit; ++bit) {
        std::pair<uint64_t, uint64_t> logical{net.id, bit};
        auto foundCanonical = layout.connectivityCanonical.find(logical);
        std::pair<uint64_t, uint64_t> canonical =
            foundCanonical == layout.connectivityCanonical.end()
                ? logical
                : foundCanonical->second;
        if (affectedComponents && !affectedComponents->contains(canonical))
          continue;
        auto foundComponent = layout.connectivityComponents.find(canonical);
        SmallVector<analysis::NetBit> fallback;
        ArrayRef<analysis::NetBit> component;
        if (foundComponent == layout.connectivityComponents.end() ||
            foundComponent->second.empty()) {
          fallback.push_back({net.id, bit});
          component = fallback;
        } else {
          component = foundComponent->second;
        }
        if (!resolvedComponents.insert(canonical).second)
          continue;

        IntegerType strengthType = rewriter.getIntegerType(16);
        auto strengthConstant = [&](uint16_t value) {
          return arith::ConstantOp::create(
              rewriter, op.getLoc(), strengthType,
              rewriter.getIntegerAttr(strengthType, value));
        };
        // Bit `index` of a strength set, 7 being high impedance.
        auto strengthIndexBit = [](unsigned index) -> uint16_t {
          return static_cast<uint16_t>(uint16_t{1} << index);
        };
        sim::NetResolutionKind resolution = net.resolution;
        auto foundResolution = layout.connectivityResolutions.find(canonical);
        if (foundResolution != layout.connectivityResolutions.end())
          resolution = foundResolution->second;
        Value resolvedStrengths = strengthConstant(
            runtime::implicitNetStrength(static_cast<uint8_t>(resolution)));
        sim::NetResolutionKind combineResolution =
            (twoStateModule && resolution != sim::NetResolutionKind::WAnd &&
             resolution != sim::NetResolutionKind::Supply0 &&
             resolution != sim::NetResolutionKind::TriReg)
                ? sim::NetResolutionKind::WOr
                : resolution;
        Value resolutionValue = arith::ConstantOp::create(
            rewriter, op.getLoc(), rewriter.getI32Type(),
            rewriter.getI32IntegerAttr(
                static_cast<uint32_t>(combineResolution)));
        // Every bit is an independent driver contribution. A topology
        // component may contain several bits from the same vector driver.
        SmallVector<std::pair<const NativeStateLayout::Driver *, unsigned>, 4>
            contributions;
        for (auto [index, member] : llvm::enumerate(component))
          for (const NativeStateLayout::Driver *driver :
               lookup.coveringDrivers(member.net, member.offset))
            contributions.push_back({driver, static_cast<unsigned>(index)});
        llvm::sort(contributions);
        for (auto [contributor, memberIndex] : contributions) {
          {
            const NativeStateLayout::Driver &driver = *contributor;
            readsMirrorSlot |= mirror && contributor == affectedDriver;
            const analysis::NetBit &member = component[memberIndex];
            Value handle = arith::ConstantOp::create(
                rewriter, op.getLoc(), rewriter.getI64Type(),
                rewriter.getI64IntegerAttr(encodeNativeStaticHandle(
                    driver.handleID, static_cast<int32_t>(member.offset))));
            Value driverValue = loadStatePlane(
                rewriter, *this->getTypeConverter(), op.getLoc(), handle, i1,
                schedule::StatePlane::Value, false, layout.bitCount, &layout);
            Value driverUnknown = loadStatePlane(
                rewriter, *this->getTypeConverter(), op.getLoc(), handle, i1,
                schedule::StatePlane::Unknown, true, layout.bitCount, &layout);
            unsigned strength0 = static_cast<unsigned>(driver.strength0);
            unsigned strength1 = static_cast<unsigned>(driver.strength1);
            uint16_t zeroMask = strengthIndexBit(7 - strength0);
            uint16_t oneMask = strengthIndexBit(7 + strength1);
            uint16_t xMask = 0;
            for (unsigned index = 7 - strength0; index <= 7 + strength1;
                 ++index)
              xMask |= strengthIndexBit(index);
            Value knownStrengths = arith::SelectOp::create(
                rewriter, op.getLoc(), driverValue, strengthConstant(oneMask),
                strengthConstant(zeroMask));
            Value unknownStrengths = arith::SelectOp::create(
                rewriter, op.getLoc(), driverValue,
                strengthConstant(strengthIndexBit(7)), strengthConstant(xMask));
            Value driverStrengths =
                arith::SelectOp::create(rewriter, op.getLoc(), driverUnknown,
                                        unknownStrengths, knownStrengths);
            resolvedStrengths =
                LLVM::CallOp::create(
                    rewriter, op.getLoc(), TypeRange{strengthType},
                    getNativeRuntimeCallee(
                        rewriter.getContext(),
                        NativeRuntimeEntry::StrengthResolveKind),
                    ValueRange{resolvedStrengths, driverStrengths,
                               resolutionValue})
                    .getResult();
          }
        }
        auto hasStrength = [&](Value strengths, uint16_t mask) {
          Value masked = arith::AndIOp::create(rewriter, op.getLoc(), strengths,
                                               strengthConstant(mask));
          return arith::CmpIOp::create(rewriter, op.getLoc(),
                                       arith::CmpIPredicate::ne, masked,
                                       strengthConstant(0));
        };
        Value hasNegative =
            hasStrength(resolvedStrengths, (uint16_t{1} << 7) - 1);
        Value hasZero = hasStrength(resolvedStrengths, strengthIndexBit(7));
        Value hasPositive =
            hasStrength(resolvedStrengths,
                        static_cast<uint16_t>(((uint16_t{1} << 15) - 1) &
                                              ~((uint16_t{1} << 8) - 1)));
        auto logicalNot = [&](Value value) {
          return arith::XOrIOp::create(rewriter, op.getLoc(), value,
                                       boolean(true));
        };
        Value resolvedZ = arith::AndIOp::create(
            rewriter, op.getLoc(), hasZero,
            arith::AndIOp::create(rewriter, op.getLoc(),
                                  logicalNot(hasNegative),
                                  logicalNot(hasPositive)));
        Value knownZero = arith::AndIOp::create(
            rewriter, op.getLoc(), hasNegative,
            arith::AndIOp::create(rewriter, op.getLoc(), logicalNot(hasZero),
                                  logicalNot(hasPositive)));
        Value knownOne =
            arith::AndIOp::create(rewriter, op.getLoc(), hasPositive,
                                  arith::AndIOp::create(rewriter, op.getLoc(),
                                                        logicalNot(hasNegative),
                                                        logicalNot(hasZero)));
        Value resolvedUnknown = arith::OrIOp::create(
            rewriter, op.getLoc(), resolvedZ,
            logicalNot(arith::OrIOp::create(rewriter, op.getLoc(), knownZero,
                                            knownOne)));
        Value resolvedValue =
            arith::OrIOp::create(rewriter, op.getLoc(), resolvedZ, knownOne);

        // IEEE 1800-2017 28.16.2: when every active driver is high
        // impedance, a connected trireg component resolves its retained
        // charges at their declared small, medium, or large charge strengths.
        // Compute that component value once so publication remains atomic.
        Value chargeValue;
        Value chargeUnknown;
        if (resolution == sim::NetResolutionKind::TriReg) {
          Value chargeStrengths = strengthConstant(strengthIndexBit(7));
          // IEEE 1800-2023 E.3: within one charge strength, the larger relative
          // strength of the capacitance decides. A net with no integer has the
          // strength level itself.
          auto capacityOf = [](const NativeStateLayout::Net &net) {
            return net.chargeCapacity
                       ? *net.chargeCapacity
                       : static_cast<uint32_t>(*net.chargeStrength);
          };
          llvm::SmallDenseMap<unsigned, uint32_t> largestCapacity;
          for (const analysis::NetBit &member : component) {
            const NativeStateLayout::Net *memberNet =
                lookup.netByID.lookup(member.net);
            if (!memberNet || member.offset >= memberNet->width ||
                !memberNet->chargeStrength)
              continue;
            uint32_t &largest =
                largestCapacity[static_cast<unsigned>(*memberNet->chargeStrength)];
            largest = std::max(largest, capacityOf(*memberNet));
          }
          for (const analysis::NetBit &member : component) {
            const NativeStateLayout::Net *memberNet =
                lookup.netByID.lookup(member.net);
            if (!memberNet || member.offset >= memberNet->width ||
                !memberNet->chargeStrength)
              continue;
            if (capacityOf(*memberNet) <
                largestCapacity[static_cast<unsigned>(*memberNet->chargeStrength)])
              continue;
            Value memberHandle = arith::ConstantOp::create(
                rewriter, op.getLoc(), rewriter.getI64Type(),
                rewriter.getI64IntegerAttr(encodeNativeStaticHandle(
                    memberNet->handleID, static_cast<int32_t>(member.offset))));
            Value memberValue =
                loadStatePlane(rewriter, *this->getTypeConverter(), op.getLoc(),
                               memberHandle, i1, schedule::StatePlane::Value,
                               false, layout.bitCount, &layout);
            Value memberUnknown =
                loadStatePlane(rewriter, *this->getTypeConverter(), op.getLoc(),
                               memberHandle, i1, schedule::StatePlane::Unknown,
                               true, layout.bitCount, &layout);
            unsigned strength =
                static_cast<unsigned>(*memberNet->chargeStrength);
            uint16_t zeroMask = strengthIndexBit(7 - strength);
            uint16_t oneMask = strengthIndexBit(7 + strength);
            uint16_t xMask = 0;
            for (unsigned index = 7 - strength; index <= 7 + strength; ++index)
              xMask |= strengthIndexBit(index);
            Value knownStrengths = arith::SelectOp::create(
                rewriter, op.getLoc(), memberValue, strengthConstant(oneMask),
                strengthConstant(zeroMask));
            Value storedStrengths = arith::SelectOp::create(
                rewriter, op.getLoc(), memberUnknown, strengthConstant(xMask),
                knownStrengths);
            chargeStrengths =
                LLVM::CallOp::create(
                    rewriter, op.getLoc(), TypeRange{strengthType},
                    getNativeRuntimeCallee(
                        rewriter.getContext(),
                        NativeRuntimeEntry::StrengthResolveKind),
                    ValueRange{chargeStrengths, storedStrengths,
                               resolutionValue})
                    .getResult();
          }
          Value chargeNegative =
              hasStrength(chargeStrengths, (uint16_t{1} << 7) - 1);
          Value chargeZero = hasStrength(chargeStrengths, strengthIndexBit(7));
          Value chargePositive =
              hasStrength(chargeStrengths,
                          static_cast<uint16_t>(((uint16_t{1} << 15) - 1) &
                                                ~((uint16_t{1} << 8) - 1)));
          Value chargeKnownZero = arith::AndIOp::create(
              rewriter, op.getLoc(), chargeNegative,
              arith::AndIOp::create(rewriter, op.getLoc(),
                                    logicalNot(chargeZero),
                                    logicalNot(chargePositive)));
          Value chargeKnownOne = arith::AndIOp::create(
              rewriter, op.getLoc(), chargePositive,
              arith::AndIOp::create(rewriter, op.getLoc(),
                                    logicalNot(chargeNegative),
                                    logicalNot(chargeZero)));
          Value chargeZ = arith::AndIOp::create(
              rewriter, op.getLoc(), chargeZero,
              arith::AndIOp::create(rewriter, op.getLoc(),
                                    logicalNot(chargeNegative),
                                    logicalNot(chargePositive)));
          chargeUnknown = arith::OrIOp::create(
              rewriter, op.getLoc(), chargeZ,
              logicalNot(arith::OrIOp::create(
                  rewriter, op.getLoc(), chargeKnownZero, chargeKnownOne)));
          chargeValue = arith::OrIOp::create(rewriter, op.getLoc(), chargeZ,
                                             chargeKnownOne);
        }
        for (const analysis::NetBit &member : component) {
          const NativeStateLayout::Net *memberNet =
              lookup.netByID.lookup(member.net);
          if (!memberNet || member.offset >= memberNet->width)
            return failure();
          Value netHandle = arith::ConstantOp::create(
              rewriter, op.getLoc(), rewriter.getI64Type(),
              rewriter.getI64IntegerAttr(encodeNativeStaticHandle(
                  memberNet->handleID, static_cast<int32_t>(member.offset))));
          Value oldResolvedValue = loadStatePlane(
              rewriter, *this->getTypeConverter(), op.getLoc(), netHandle, i1,
              schedule::StatePlane::Value, false, layout.bitCount, &layout);
          // The unknown plane of an integer net is permanently zero.
          Value oldResolvedUnknown =
              memberNet->fourState
                  ? loadStatePlane(rewriter, *this->getTypeConverter(),
                                   op.getLoc(), netHandle, i1,
                                   schedule::StatePlane::Unknown, true,
                                   layout.bitCount, &layout)
                  : boolean(false);
          Value publishValue = resolvedValue;
          Value publishUnknown = resolvedUnknown;
          if (resolution == sim::NetResolutionKind::TriReg) {
            publishValue = arith::SelectOp::create(
                rewriter, op.getLoc(), resolvedZ, chargeValue, resolvedValue);
            publishUnknown =
                arith::SelectOp::create(rewriter, op.getLoc(), resolvedZ,
                                        chargeUnknown, resolvedUnknown);
          }
          if (!memberNet->fourState) {
            publishValue =
                arith::SelectOp::create(rewriter, op.getLoc(), publishUnknown,
                                        boolean(false), publishValue);
            publishUnknown = boolean(false);
          }
          publications.push_back(
              {netHandle, oldResolvedValue, oldResolvedUnknown, publishValue,
               publishUnknown, memberNet->fourState,
               resolveDirectStaticStateRange(netHandle, 1, &layout), 1,
               memberNet->fourState});
        }
      }
    }
    if (readsMirrorSlot)
      return op.emitOpError(
          "mirror contribution drive would resolve from its unstored slot");
    auto packBits = [&](ArrayRef<Publication> run, Value Publication::*member) {
      Value packed = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                                  uint64_t{0});
      for (auto [bit, publication] : llvm::enumerate(run)) {
        Value extended = LLVM::ZExtOp::create(
            rewriter, op.getLoc(), rewriter.getI64Type(), publication.*member);
        if (bit != 0)
          extended = arith::ShLIOp::create(
              rewriter, op.getLoc(), extended,
              llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), bit));
        packed = arith::OrIOp::create(rewriter, op.getLoc(), packed, extended);
      }
      return packed;
    };
    publishTogether(publications.size(), [&] {
      // Publish every component affected by this vector drive before emitting
      // any transition notification. This matches bytecode atomic publication
      // and prevents observers from seeing a partially updated topology.
      for (const Publication &publication : publications) {
        changed = arith::OrIOp::create(
            rewriter, op.getLoc(), changed,
            storeStatePlane(rewriter, op.getLoc(), publication.handle,
                            publication.value, schedule::StatePlane::Value,
                            layout.bitCount, &layout));
        if (publication.storeUnknown)
          changed = arith::OrIOp::create(
              rewriter, op.getLoc(), changed,
              storeStatePlane(rewriter, op.getLoc(), publication.handle,
                              publication.unknown,
                              schedule::StatePlane::Unknown, layout.bitCount,
                              &layout));
      }
      for (size_t begin = 0; begin < publications.size();) {
        size_t end = begin + 1;
        const std::optional<DirectStaticStateRange> &firstRange =
            publications[begin].directRange;
        if (firstRange && publications[begin].width == 1) {
          while (end < publications.size() && end - begin < 64) {
            const std::optional<DirectStaticStateRange> &nextRange =
                publications[end].directRange;
            uint64_t relativeOffset = end - begin;
            if (publications[end].width != 1 || !nextRange ||
                nextRange->staticID != firstRange->staticID ||
                nextRange->guarded != firstRange->guarded ||
                nextRange->offset != firstRange->offset + relativeOffset ||
                nextRange->localOffset !=
                    firstRange->localOffset + relativeOffset)
              break;
            ++end;
          }
        }
        ArrayRef<Publication> run(publications.data() + begin, end - begin);
        if (run.size() == 1) {
          const Publication &publication = run.front();
          notifySignal(
              rewriter, op.getLoc(), publication.handle, publication.width,
              publication.oldValue, publication.oldUnknown, publication.value,
              publication.fourState ? publication.unknown : Value{},
              publication.directRange,
              ::talos::schedule::get<schedule::metadata::evalSourceOwner>(op));
        } else {
          Value oldValue = packBits(run, &Publication::oldValue);
          Value oldUnknown = packBits(run, &Publication::oldUnknown);
          Value value = packBits(run, &Publication::value);
          Value unknown = packBits(run, &Publication::unknown);
          notifySignal(
              rewriter, op.getLoc(), run.front().handle, run.size(), oldValue,
              oldUnknown, value, unknown, firstRange,
              ::talos::schedule::get<schedule::metadata::evalSourceOwner>(op));
        }
        begin = end;
      }
    });
    if (skipContinuation) {
      SmallVector<Value, 1> resolvedArgs;
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
        resolvedArgs.push_back(changed);
      cf::BranchOp::create(rewriter, op.getLoc(), skipContinuation,
                           resolvedArgs);
      rewriter.setInsertionPointToStart(skipContinuation);
      if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
        changed = skipChangedArg;
    }
    if constexpr (std::is_same_v<DriveOp, sim::SimDriverDriveChangedOp>)
      rewriter.replaceOp(op, changed);
    else
      rewriter.eraseOp(op);
    return success();
  }

private:
  const NativeStateLayout &layout;
  const NativeStateLayout &originalLayout;
  std::shared_ptr<const DriverLookupIndex> index;
  std::shared_ptr<const NativeStateLayout> cleanLayout;
  std::shared_ptr<const DriverLookupIndex> cleanIndex;
  // Indexes the unspecialized layout for run resolution even when no driver
  // qualifies for a bulk drive.
  std::shared_ptr<const DriverLookupIndex> resolutionIndex;
  std::shared_ptr<const SharedDriverResolverTable> sharedResolvers;
  std::shared_ptr<DenseMap<Operation *, Value>> deferredBankChanged;
  bool directState;
};

} // namespace

std::shared_ptr<const SharedDriverResolverTable>
prepareSharedDriverResolvers(ModuleOp module, const NativeStateLayout &layout,
                             const NativeStateLayout *cleanLayout) {
  auto table = std::make_shared<SharedDriverResolverTable>();
  table->stateLayout = &layout;
  table->cleanLayout = cleanLayout;
  table->stateIndex = std::make_shared<DriverLookupIndex>(layout);
  if (cleanLayout)
    table->cleanIndex = std::make_shared<DriverLookupIndex>(*cleanLayout);
  if (layout.hasPassSwitch ||
      (layout.driverLayouts.size() <= maximumRunContributions &&
       layout.connectivityComponents.empty()))
    return table;

  bool twoState = native::has<native::TwoState>(module);
  std::map<SharedChunkKey, unsigned> useCounts;
  SmallVector<SharedChunkKey> orderedKeys;
  auto scanDrive = [&](auto drive) {
    if (schedule::has<schedule::Field::DeferNetResolution>(drive) ||
        sim::has<sim::metadata::UserNetRawDrive>(drive) ||
        native::has<native::MirrorContribution>(drive))
      return;
    std::optional<unsigned> sourceWidth =
        nativeStateWidth(drive.getValue().getType());
    if (!sourceWidth)
      return;
    bool useClean =
        cleanLayout &&
        schedule::has<cleanEvalBodyAttr>(
            drive->template getParentOfType<FunctionOpInterface>());
    const NativeStateLayout &activeLayout = useClean ? *cleanLayout : layout;
    const DriverLookupIndex &lookup =
        useClean ? *table->cleanIndex : *table->stateIndex;
    auto getDriver = [&](IntegerAttr id) -> const NativeStateLayout::Driver * {
      if (!id)
        return nullptr;
      return lookup.driverByID.lookup(static_cast<uint64_t>(id.getInt()));
    };
    const NativeStateLayout::Driver *affectedDriver =
        getDriver(native::get<native::DriverId>(drive));
    if (affectedDriver && affectedDriver->drivenWidth == 0)
      return;
    std::optional<uint64_t> updateLow;
    if (auto low = native::get<native::DriverLow>(drive);
        low && !low.getValue().isNegative() &&
        low.getValue().getActiveBits() <= 64)
      updateLow = low.getValue().getZExtValue();
    std::optional<uint64_t> affectedNet;
    if (auto netID = native::get<native::NetId>(drive))
      affectedNet = netID.getInt();
    const NativeStateLayout::Driver *exactDriver = nullptr;
    if (native::has<native::ExactDriverRange>(drive)) {
      if (!affectedDriver || affectedDriver->drivenWidth != *sourceWidth)
        return;
      exactDriver = affectedDriver;
    }
    std::optional<DenseSet<std::pair<uint64_t, uint64_t>>> affectedComponents;
    if (affectedDriver && updateLow && *updateLow <= affectedDriver->width &&
        *sourceWidth <= affectedDriver->width - *updateLow) {
      uint64_t drivenLow = affectedDriver->drivenLow;
      uint64_t drivenEnd = drivenLow + affectedDriver->drivenWidth;
      uint64_t updateEnd = *updateLow + *sourceWidth;
      uint64_t begin = std::max(*updateLow, drivenLow);
      uint64_t end = std::min(updateEnd, drivenEnd);
      affectedComponents.emplace();
      for (uint64_t bit = begin; bit < end; ++bit) {
        std::pair<uint64_t, uint64_t> component{affectedDriver->netId, bit};
        auto canonical = activeLayout.connectivityCanonical.find(component);
        if (canonical != activeLayout.connectivityCanonical.end())
          component = canonical->second;
        affectedComponents->insert(component);
      }
    }
    DenseSet<std::pair<uint64_t, uint64_t>> resolvedComponents;
    SmallVector<BitRun, 4> runs;
    for (const NativeStateLayout::Net &net : activeLayout.netLayouts) {
      if (affectedNet && net.id != *affectedNet)
        continue;
      unsigned firstBit = exactDriver ? exactDriver->drivenLow : 0;
      unsigned endBit =
          exactDriver ? exactDriver->drivenLow + exactDriver->drivenWidth
                      : net.width;
      if (exactDriver && endBit > net.width)
        return;
      collectBitRuns(activeLayout, lookup, net, firstBit, endBit,
                     affectedComponents, resolvedComponents, runs);
    }
    for (const BitRun &run : runs) {
      if (run.first.contributions.size() <= maximumRunContributions)
        continue;
      if ((run.first.resolution == sim::NetResolutionKind::Supply0 ||
           run.first.resolution == sim::NetResolutionKind::Supply1) &&
          !hasSupplyContribution(run.first.contributions))
        continue;
      for (unsigned delta = 0; delta < run.length; delta += 64) {
        unsigned width = std::min(64u, run.length - delta);
        SharedChunkKey key =
            makeSharedChunkKey(activeLayout, run, delta, width, twoState);
        auto [it, inserted] = useCounts.try_emplace(key, 0u);
        if (inserted)
          orderedKeys.push_back(key);
        ++it->second;
      }
    }
  };
  for (auto drive : analysis::collectInWalkOrder<sim::SimDriverDriveOp>(module))
    scanDrive(drive);
  for (auto drive :
       analysis::collectInWalkOrder<sim::SimDriverDriveChangedOp>(module))
    scanDrive(drive);

  bool anyShared = llvm::any_of(orderedKeys, [&](const SharedChunkKey &key) {
    return useCounts[key] >= 2;
  });
  if (!anyShared)
    return table;

  llvm::StringSet<> reservedSymbols;
  for (Operation &op : *module.getBody())
    if (StringAttr sym = SymbolTable::getSymbolName(&op))
      reservedSymbols.insert(sym.getValue());
  uint64_t nextOrdinal = 0;
  OpBuilder builder(module.getContext());
  Location loc = module.getLoc();
  for (const SharedChunkKey &key : orderedKeys) {
    if (useCounts[key] < 2)
      continue;
    std::string name;
    do {
      name = "__talos_resolve_net_chunk_" + std::to_string(nextOrdinal++);
    } while (!reservedSymbols.insert(name).second);

    IntegerType type = builder.getIntegerType(key.width);
    auto resultType =
        LLVM::LLVMStructType::getLiteral(builder.getContext(), {type, type});
    auto funcType = LLVM::LLVMFunctionType::get(resultType, {});
    builder.setInsertionPointToEnd(module.getBody());
    auto func = LLVM::LLVMFuncOp::create(builder, loc, name, funcType,
                                         LLVM::Linkage::Internal);
    func.setNoInline(true);
    Block *entry = func.addEntryBlock(builder);
    builder.setInsertionPointToStart(entry);

    Value zero = arith::ConstantOp::create(builder, loc, type,
                                           builder.getIntegerAttr(type, 0));
    auto loadDirectSlice = [&](const DirectStaticStateRange &direct,
                               schedule::StatePlane statePlane) -> Value {
      uint64_t firstByte = direct.offset / 8;
      unsigned firstBit = static_cast<unsigned>(direct.offset % 8);
      unsigned byteCount = direct.containerWidth
                               ? direct.containerWidth / 8
                               : (firstBit + key.width + 7) / 8;
      if (direct.accessUnit && !direct.containerWidth) {
        firstByte = (direct.offset - direct.accessUnit->bitOffset) / 8;
        firstBit = direct.accessUnit->bitOffset;
        byteCount = direct.accessUnit->width / 8;
      }
      IntegerType spanType = builder.getIntegerType(byteCount * 8);
      Value span = schedule::NativeStateLoadOp::create(
          builder, loc, spanType, statePlane, Value{}, firstByte, 1);
      Value shifted = span;
      if (firstBit != 0) {
        Value shiftAmount = llvmConstant(builder, loc, spanType, firstBit);
        shifted = arith::ShRUIOp::create(builder, loc, shifted, shiftAmount);
      }
      if (shifted.getType() == type)
        return shifted;
      return LLVM::TruncOp::create(builder, loc, type, shifted);
    };
    SmallVector<ContributionPlanes, 8> inputs;
    inputs.reserve(key.slices.size());
    for (const SharedDriverSlice &slice : key.slices) {
      Value v;
      Value u;
      if (slice.directUnguarded) {
        const NativeStateLayout &activeLayout =
            cleanLayout ? *cleanLayout : layout;
        std::optional<DirectStaticStateRange> direct =
            resolveStaticSliceDirectRange(activeLayout, slice.handleID,
                                          slice.offset, key.width);
        v = loadDirectSlice(*direct, schedule::StatePlane::Value);
        u = key.twoState
                ? zero
                : loadDirectSlice(*direct, schedule::StatePlane::Unknown);
      } else {
        Value handle = arith::ConstantOp::create(
            builder, loc, builder.getI64Type(),
            builder.getI64IntegerAttr(encodeNativeStaticHandle(
                slice.handleID, static_cast<int32_t>(slice.offset))));
        v = schedule::NativeStateLoadHandleOp::create(
            builder, loc, type, schedule::StatePlane::Value, handle,
            layout.bitCount);
        if (key.twoState) {
          u = zero;
        } else {
          u = schedule::NativeStateLoadHandleOp::create(
              builder, loc, type, schedule::StatePlane::Unknown, handle,
              layout.bitCount);
        }
      }
      if (slice.reversed) {
        v = LLVM::BitReverseOp::create(builder, loc, type, v);
        if (!key.twoState)
          u = LLVM::BitReverseOp::create(builder, loc, type, u);
      }
      inputs.push_back({v, u, static_cast<sim::Strength>(slice.strength0),
                        static_cast<sim::Strength>(slice.strength1)});
    }
    auto [resolvedValue, resolvedUnknown] = emitWordResolution(
        builder, loc, type, static_cast<sim::NetResolutionKind>(key.resolution),
        static_cast<RunResolutionForm>(key.form), inputs, key.twoState);
    Value undef = LLVM::UndefOp::create(builder, loc, resultType);
    Value withVal = LLVM::InsertValueOp::create(
        builder, loc, undef, resolvedValue, ArrayRef<int64_t>{0});
    Value packed = LLVM::InsertValueOp::create(
        builder, loc, withVal, resolvedUnknown, ArrayRef<int64_t>{1});
    LLVM::ReturnOp::create(builder, loc, packed);
    table->chunks.emplace(key, func.getSymNameAttr());
  }
  return table;
}

void annotateStaticDriverNets(ModuleOp module,
                              const NativeStateLayout &layout) {
  // Bytecode froze with the design's mirror drivers recorded on their
  // declarations; the runtime serves their slot readers from the net. Native
  // passes since then may have added slot readers, so prove the fact again on
  // this IR and elide only drives of drivers that keep it.
  DenseSet<uint64_t> mirrors;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    if (design.getBody().empty())
      return;
    DenseSet<uint64_t> proven =
        analysis::computeContributionMirrorDrivers(design);
    for (auto declaration :
         design.getBody().front().getOps<sim::SimDriverDeclOp>())
      if (sim::has<sim::metadata::ContributionMirrorsNet>(declaration) &&
          proven.contains(declaration.getId()))
        mirrors.insert(declaration.getId());
  });
  auto annotate = [&](auto drive) {
    if (drive.getDriver().template getDefiningOp<sim::SimContextDriverOp>())
      native::mark<native::WholeDriver>(drive);
    analysis::StaticDriveTarget target =
        analysis::getStaticDriveTarget(drive, drive.getDriver());
    if (!target.id)
      return;
    uint64_t driverID = *target.id;
    native::set<native::DriverId>(
        drive,
        IntegerAttr::get(IntegerType::get(module.getContext(), 64), driverID));
    std::optional<unsigned> valueWidth =
        nativeStateWidth(drive.getValue().getType());
    for (const NativeStateLayout::Driver &driver : layout.driverLayouts) {
      if (driver.id != driverID)
        continue;
      if (target.low)
        native::set<native::DriverLow>(
            drive, IntegerAttr::get(IntegerType::get(module.getContext(), 64),
                                    *target.low));
      native::set<native::NetId>(
          drive, IntegerAttr::get(IntegerType::get(module.getContext(), 64),
                                  driver.netId));
      if (target.exact && valueWidth && *valueWidth == driver.drivenWidth &&
          *target.low == driver.drivenLow)
        native::mark<native::ExactDriverRange>(drive);
      if constexpr (!std::is_same_v<decltype(drive),
                                    sim::SimDriverDriveDelayedNetOp>)
        if (mirrors.contains(driverID))
          native::mark<native::MirrorContribution>(drive);
      return;
    }
  };
  for (auto drive : analysis::collectInWalkOrder<sim::SimDriverDriveOp>(module))
    annotate(drive);
  for (auto drive :
       analysis::collectInWalkOrder<sim::SimDriverDriveDelayedNetOp>(module))
    annotate(drive);
  for (auto drive :
       analysis::collectInWalkOrder<sim::SimDriverDriveChangedOp>(module))
    annotate(drive);
}

class MosAttachDelaySourceConversion final
    : public OpConversionPattern<sim::SimMosAttachDelaySourceOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimMosAttachDelaySourceOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 ||
        adaptor.getSource().size() != 1)
      return failure();
    Location loc = op.getLoc();
    Value context = adaptor.getExecutionContext().front();
    Type type = op.getSource().getType();
    auto i32 = rewriter.getI32Type();
    auto i64 = rewriter.getI64Type();
    Value id = llvmConstant(rewriter, loc, i32, op.getPassSwitchId());
    Value width =
        llvmConstant(rewriter, loc, i32, *sim::getProvenanceSpan(type));
    auto mode = getMosDelayFlags(type, op.getIsSigned(), op.getUnitDelay());
    Value flags = llvmConstant(rewriter, loc, i32, mode);
    Value scale = llvmConstant(rewriter, loc, i64, op.getScale());
    Value quantum = llvmConstant(rewriter, loc, i64, op.getQuantum());
    auto attach = getNativeRuntimeCallee(
        rewriter.getContext(), NativeRuntimeEntry::MosAttachDelaySource);
    Value status = LLVM::CallOp::create(
                       rewriter, loc, TypeRange{i32}, attach,
                       ValueRange{context, id, adaptor.getSource().front(),
                                  width, flags, scale, quantum})
                       .getResult();
    auto fail = getNativeRuntimeCallee(rewriter.getContext(),
                                       NativeRuntimeEntry::SchedulerFail);
    LLVM::CallOp::create(rewriter, loc, TypeRange{}, fail,
                         ValueRange{context, status});
    rewriter.eraseOp(op);
    return success();
  }
};

class NetAttachDelayEvaluatorConversion final
    : public OpConversionPattern<sim::SimNetAttachDelayEvaluatorOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimNetAttachDelayEvaluatorOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 ||
        adaptor.getNet().size() != 1)
      return failure();
    Location loc = op.getLoc();
    Value context = adaptor.getExecutionContext().front();
    Value codeUnit = llvmConstant(rewriter, loc, rewriter.getI64Type(),
                                  op.getCodeUnitId());
    auto attach = [&](NativeRuntimeEntry entry, Value target) {
      auto bind = getNativeRuntimeCallee(rewriter.getContext(), entry);
      Value status = LLVM::CallOp::create(
                         rewriter, loc, TypeRange{rewriter.getI32Type()}, bind,
                         ValueRange{context, target, codeUnit})
                         .getResult();
      auto fail = getNativeRuntimeCallee(rewriter.getContext(),
                                         NativeRuntimeEntry::SchedulerFail);
      LLVM::CallOp::create(rewriter, loc, TypeRange{}, fail,
                           ValueRange{context, status});
    };
    if (auto mos = sim::get<sim::metadata::MosTopologyIds>(op)) {
      for (int64_t id : mos.asArrayRef()) {
        Value group = llvmConstant(rewriter, loc, rewriter.getI32Type(), id);
        attach(NativeRuntimeEntry::MosAttachDelayEvaluator, group);
      }
    } else
      attach(NativeRuntimeEntry::NetAttachDelayEvaluator,
             adaptor.getNet().front());
    rewriter.eraseOp(op);
    return success();
  }
};

void populateDriverToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const NativeStateLayout &layout, const NativeStateLayout &originalLayout,
    bool directState,
    std::shared_ptr<const SharedDriverResolverTable> sharedResolvers) {
  patterns
      .add<MosAttachDelaySourceConversion, NetAttachDelayEvaluatorConversion>(
          converter, patterns.getContext());
  std::shared_ptr<const DriverLookupIndex> prebuiltIndex;
  if (sharedResolvers) {
    if (&layout == sharedResolvers->stateLayout)
      prebuiltIndex = sharedResolvers->stateIndex;
    else if (&layout == sharedResolvers->cleanLayout)
      prebuiltIndex = sharedResolvers->cleanIndex;
  }
  std::shared_ptr<const DriverLookupIndex> index;
  // The bulk and clean-boundary forms access net planes directly.
  bool hasBulkCandidate =
      directState && !layout.hasPassSwitch &&
      llvm::any_of(layout.driverLayouts, [&](auto &d) {
        return d.width >= bulkConnectedDriverMinWidth && d.drivenLow == 0 &&
               d.drivenWidth == d.width &&
               d.strength0 == sim::Strength::Strong &&
               d.strength1 == sim::Strength::Strong &&
               layout.directHandles.contains(d.handleID) &&
               !layout.guardedHandles.contains(d.handleID);
      });
  if (hasBulkCandidate)
    index = prebuiltIndex ? prebuiltIndex
                          : std::make_shared<DriverLookupIndex>(layout);
  std::shared_ptr<const NativeStateLayout> cleanLayout;
  std::shared_ptr<const DriverLookupIndex> cleanIndex;
  if (directState && llvm::any_of(layout.netLayouts, [&](const auto &net) {
        return layout.guardedHandles.contains(net.handleID);
      })) {
    cleanLayout =
        std::make_shared<NativeStateLayout>(makeCleanEvalStateLayout(layout));
    cleanIndex = (sharedResolvers && sharedResolvers->cleanIndex)
                     ? sharedResolvers->cleanIndex
                     : std::make_shared<DriverLookupIndex>(*cleanLayout);
  }
  std::shared_ptr<const DriverLookupIndex> resolutionIndex =
      index ? index
            : (prebuiltIndex ? prebuiltIndex
                             : std::make_shared<DriverLookupIndex>(layout));
  auto deferredBankChanged =
      std::make_shared<DenseMap<Operation *, Value>>();
  patterns.add<DriverDriveConversion<sim::SimDriverDriveOp>,
               DriverDriveConversion<sim::SimDriverDriveChangedOp>,
               DriverDriveConversion<sim::SimDriverDriveDelayedNetOp>>(
      converter, patterns.getContext(), layout, originalLayout, index,
      cleanLayout, cleanIndex, resolutionIndex, std::move(sharedResolvers),
      std::move(deferredBankChanged), directState);
}

} // namespace talos::detail
