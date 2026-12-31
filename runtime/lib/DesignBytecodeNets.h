//===- DesignBytecodeNets.h - Bytecode net resolution ----------*- C++ -*-===//

#ifndef TALOS_RUNTIME_LIB_DESIGNBYTECODENETS_H
#define TALOS_RUNTIME_LIB_DESIGNBYTECODENETS_H

#include "DesignBytecodeImage.h"
#include "SignalSemantics.h"
#include "VPIValueChange.h"

#include <algorithm>
#include <cstdint>
#include <memory>
struct SAIFCause;
#include <vector>

struct NetAliasCache;
struct ExactEventFeatureState;
struct talos_rt_context;

talos_rt_status talos_rt_count_design_drivers(
    talos_rt_context *context, uint64_t netHandle, uint32_t *outForced,
    uint32_t *outTotal, uint32_t *outZero, uint32_t *outOne,
    uint32_t *outUnknown, bool useNativeState) noexcept;

talos_rt_status talos_rt_design_net_strength(talos_rt_context *context,
                                             uint64_t netHandle,
                                             uint16_t *outStrengths,
                                             bool useNativeState) noexcept;
talos_rt_status talos_rt_vpi_net_strength(talos_rt_context *context,
                                          uint64_t netHandle,
                                          uint16_t *outStrengths) noexcept;

// Read one logical driver's exact published strength range. highOffset is
// UINT64_MAX for a single driver, or the matching bit in the explicitly
// validated complementary bank. Net resolution, force, and other drivers do
// not contribute. This query does not mutate scheduler or state ownership.
talos_rt_status talos_rt_design_driver_strength(talos_rt_context *context,
                                                uint64_t lowOffset,
                                                uint64_t highOffset,
                                                uint16_t *outStrengths,
                                                bool useNativeState) noexcept;
talos_rt_status talos_rt_vpi_driver_strength(talos_rt_context *context,
                                             uint64_t lowOffset,
                                             uint64_t highOffset,
                                             uint16_t *outStrengths) noexcept;

/// One logical driver bit of a net root and its published strengths.
struct talos_rt_net_driver_bit {
  uint64_t valueOffset;
  /// The state bit to read the drive from. Native code leaves the slot of a
  /// driver that alone decides its net stale.
  uint64_t readOffset;
  uint8_t strength0;
  uint8_t strength1;
};

/// List the driver bits that contribute to the net containing state bit
/// `stateBit`. Used by Extended VCD to tell drivers inside a dumped instance
/// from those outside it (IEEE 1800-2023 21.7.4.3.2). Fails for a bit that is
/// not part of a net.
talos_rt_status talos_rt_design_net_drivers(
    talos_rt_context *context, uint64_t stateBit,
    std::vector<talos_rt_net_driver_bit> &drivers) noexcept;

/// The net on the other side of a pass or MOS switch that can drive a net bit:
/// the state bits of its nets and of its drivers.
struct talos_rt_net_switch {
  std::vector<uint64_t> netBits;
  std::vector<uint64_t> driverBits;
};

/// List the switches that can drive the net containing state bit `stateBit`,
/// whatever their controls are now.
talos_rt_status talos_rt_design_net_switches(
    talos_rt_context *context, uint64_t stateBit,
    std::vector<talos_rt_net_switch> &switches) noexcept;

/// The strengths that the net containing state bit `stateBit` gets through its
/// switches now, given the state planes. A null `unknown` is all zeros.
talos_rt_status talos_rt_design_switch_strengths(talos_rt_context *context,
                                                 uint64_t stateBit,
                                                 const uint8_t *value,
                                                 const uint8_t *unknown,
                                                 uint16_t &strengths) noexcept;

namespace talos::designbytecode {

using talos::runtime::rangesOverlap;
using talos::runtime::signalEdgeMatches;
using talos::runtime::transitionEdges;

// Net and driver ranges are sorted and disjoint within each table.
template <typename Ranges>
auto firstOverlappingRange(Ranges &ranges, uint64_t begin) {
  return std::upper_bound(ranges.begin(), ranges.end(), begin,
                          [](uint64_t bit, const auto &range) {
                            return bit < range.valueOffset + range.width;
                          });
}

// Like the range tables, both the changed slice and each overlap are
// half-open. Keep the original record order when a write spans slots.
template <typename Ranges, typename Visit>
void visitOverlappingNetRanges(const Ranges &ranges, uint64_t begin,
                               uint64_t end, Visit visit) {
  if (begin == end)
    return;
  for (auto it = firstOverlappingRange(ranges, begin);
       it != ranges.end() && it->valueOffset < end; ++it)
    visit(*it, std::max(begin, it->valueOffset),
          std::min(end, it->valueOffset + it->width));
}

struct NetPublication {
  uint64_t destination;
  bool oldValue;
  bool oldUnknown;
  bool value;
  bool unknown;
  std::shared_ptr<const SAIFCause> saifCause{};
};

void collectSAIFContention(talos_rt_context *, const NetAliasCache &,
                           uint64_t root);

NetAliasCache *getNetAliasCache(const Image &image, talos_rt_context *context);
bool isComplementaryDriverPair(const Image &image, talos_rt_context *context,
                               uint64_t lowOffset, uint64_t highOffset,
                               uint64_t width);
bool publishNetBits(talos_rt_context *context, const NetAliasCache &cache,
                    std::vector<NetPublication> &publications, bool &changed);
struct DelayedNetDelivery {
  uint64_t root;
  bool chargeDecay;
};

// Installs the delivered strength of a delayed root on transition delivery.
void setDeliveredNetStrength(talos_rt_context *context, uint64_t root,
                             uint16_t strengths);
// The switches pass on the values that nets with a delay have now taken (IEEE
// 1800-2023 28.16).
bool passOnDelayedNets(const NetAliasCache &cache, talos_rt_context *context,
                       const std::vector<NetPublication> &publications,
                       const std::vector<DelayedNetDelivery> &deliveries,
                       bool &changed);
bool resolveNetRoots(const NetAliasCache &cache, talos_rt_context *context,
                     std::vector<uint64_t> roots, bool &changed,
                     bool useNativeState = false,
                     const std::vector<uint64_t> *releasedRoots = nullptr);
// One update may reach more than one exact-event clause.
class SnapshotCollection {
  VPIChangeBatch callbacks;
  talos_rt_context *context;
  ExactEventFeatureState *feature = nullptr;

public:
  explicit SnapshotCollection(talos_rt_context *context, bool changed = true);
  ~SnapshotCollection();
  bool capture();
};

struct DriverRange {
  uint64_t begin, end;
};
bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       const DriverRange *ranges, size_t count, bool &changed,
                       bool useNativeState);
bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       int64_t changedBegin, int64_t changedEnd, bool &changed);
/// Resolve a store to a canonical driver slot by the interpreter.
bool resolveBytecodeDriverStore(const Image &image, talos_rt_context *context,
                                int64_t begin, int64_t end, bool &changed,
                                bool driverStoreChanged = true);
/// Copies the driven net bits into the canonical slots of the mirror drivers
/// (TALOS_RT_DB_DRIVER_MIRRORS_NET) among state bits [begin, end). Native
/// drives leave those slots stale; an interpreted store into them must first
/// see the true old contribution.
void refreshMirrorDriverSlots(const Image &image, talos_rt_context *context,
                              uint64_t begin, uint64_t end);
bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       int64_t changedBegin, int64_t changedEnd, bool &changed,
                       bool useNativeState);
talos_rt_status applyPassSwitchControl(talos_rt_context *context,
                                       uint32_t passSwitchID, uint8_t nextState,
                                       bool &changed);
talos_rt_status applyDelayedMosEvent(talos_rt_context *context,
                                     uint64_t edgeKey, uint16_t strengths,
                                     bool &changed);

} // namespace talos::designbytecode

#endif // TALOS_RUNTIME_LIB_DESIGNBYTECODENETS_H
