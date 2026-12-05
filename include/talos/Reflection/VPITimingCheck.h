//===- VPITimingCheck.h - Timing-check roles and limits --------*- C++ -*-===//

#ifndef TALOS_REFLECTION_VPITIMINGCHECK_H
#define TALOS_REFLECTION_VPITIMINGCHECK_H

#include "talos/Reflection/DesignReflection.h"

#include <cstdint>

namespace talos::reflection {

// IEEE 1800-2023 31.2 and Annex M. Indexed by the vpiTchkType value.
struct VPITimingCheckLayout {
  static constexpr uint8_t absent = 0xff;
  uint8_t reference;
  uint8_t data;
  uint8_t firstLimit;
  uint8_t limits;
  uint8_t notifier;
  uint8_t arguments;
};

inline constexpr auto noTimingArgument = VPITimingCheckLayout::absent;
inline constexpr VPITimingCheckLayout timingCheckLayouts[] = {
    {0, 0, 0, 0, 0, 0},                // Invalid.
    {1, 0, 2, 1, 3, 4},                // $setup
    {0, 1, 2, 1, 3, 4},                // $hold
    {0, noTimingArgument, 1, 1, 2, 3}, // $period
    {0, noTimingArgument, 1, 1, 3, 4}, // $width, optional threshold at slot 2
    {0, 1, 2, 1, 3, 4},                // $skew
    {0, 1, 2, 1, 3, 4},                // $recovery
    {0, 1, 2, 2, 4, 5},                // $nochange
    {0, 1, 2, 2, 4, 9},                // $setuphold
    {0, 1, 2, 2, 4, 7},                // $fullskew
    {0, 1, 2, 2, 4, 9},                // $recrem
    {0, 1, 2, 1, 3, 4},                // $removal
    {0, 1, 2, 1, 3, 6},                // $timeskew
};

constexpr const VPITimingCheckLayout *vpiTimingCheckLayout(uint32_t type) {
  return type >= 1 && type <= 12 ? &timingCheckLayouts[type] : nullptr;
}

// Timing checks and their terminals fit in the existing StaticObject record.
inline constexpr uint16_t timingCheckTypeMask = 0x0f;
inline constexpr uint16_t timingCheckHasNotifier = 0x20;
inline constexpr uint16_t timingCheckArgumentsUnavailable = 0x10;
inline constexpr uint16_t timingCheckEdgeMask = 0x3f;
inline constexpr uint16_t timingCheckFlags = timingCheckTypeMask |
                                             timingCheckHasNotifier |
                                             timingCheckArgumentsUnavailable;

constexpr unsigned vpiTimingCheckLimitCount(uint16_t flags) {
  const auto *layout = vpiTimingCheckLayout(flags & timingCheckTypeMask);
  return layout ? layout->limits : 0;
}

// Clause 31.4.4 requires an authored threshold before a width notifier.
// The threshold is an argument, separate from the pulse-width limit.
constexpr unsigned vpiTimingCheckNotifierOrdinal(uint16_t flags) {
  return (flags & timingCheckTypeMask) == 4 ? 1 : 0;
}

// One signed tick per effective limit. When all three distinct banks are
// retained, two flag bits identify the active corner (one-based).
inline constexpr uint32_t timingCheckLimitsKind =
    uint32_t(FrozenValueKind::TimingCheckLimits);
inline constexpr unsigned timingCheckActiveShift = 8;
inline constexpr uint32_t timingCheckActiveMask = 3u << timingCheckActiveShift;
inline constexpr uint32_t timingCheckLimitsInvariant = 1u << 10;
// The one-based invocation phase is retained for executable writable checks,
// including those whose original banks were invariant or selected-only.
inline constexpr unsigned timingCheckWritePhaseShift = 11;
inline constexpr uint32_t timingCheckWritePhaseMask =
    3u << timingCheckWritePhaseShift;
inline constexpr uint32_t timingCheckWriteAllCorners = 1u << 13;

// The static object ID a timing check's VPI handle carries: its anchor's
// inventory ID with the plain static-object tag (two low bits clear), as the
// design database encodes it. vpi_put_delays finds the check's delay cells
// by this ID.
inline constexpr uint64_t maxVPITimingCheckInventoryID = UINT32_MAX / 4;
constexpr uint64_t vpiTimingCheckObjectID(uint64_t inventoryId) {
  return inventoryId * 4;
}

constexpr bool vpiTimingCheckSupportsWrite(uint32_t type) {
  // Comparison-only coordinators can use a new window at the next event.
  // Nochange and skew timers retain history/deadlines in their original window.
  return vpiTimingCheckLayout(type) && type != 7 && type != 9 && type != 12;
}
inline constexpr uint32_t primitiveTimingKind =
    uint32_t(FrozenValueKind::PrimitiveTiming);
inline constexpr uint32_t delayBankFlags =
    timingCheckActiveMask | timingCheckLimitsInvariant |
    timingCheckWritePhaseMask | timingCheckWriteAllCorners;

constexpr bool isVPIPrimitiveTiming(uint32_t flags) {
  return (flags & ~delayBankFlags) == primitiveTimingKind;
}

constexpr bool isVPITimingCheckLimits(uint32_t flags) {
  return (flags & ~delayBankFlags) == timingCheckLimitsKind;
}

} // namespace talos::reflection

#endif
