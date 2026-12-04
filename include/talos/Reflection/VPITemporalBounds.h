//===- VPITemporalBounds.h - VPI assertion range validation -----*- C++ -*-===//

#ifndef TALOS_REFLECTION_VPITEMPORALBOUNDS_H
#define TALOS_REFLECTION_VPITEMPORALBOUNDS_H

#include "talos/Reflection/VPIObjectModel.h"

#include <cstdint>
#include <functional>

namespace talos::reflection {

struct VPITemporalBound {
  enum Kind { Invalid, Finite, Unbounded, Symbolic } kind = Invalid;
  uint64_t value = 0;
};

inline constexpr uint32_t firstVPITemporalBound(uint32_t code) {
  switch (code) {
  case 54: // vpiCycleDelayOp
    return 2;
  case 53: // vpiUnaryCycleDelayOp
  case 59: // vpiRepeatOp
  case 60: // vpiConsecutiveRepeatOp
  case 61: // vpiGotoRepeatOp
  case 89: // vpiNexttimeOp
  case vpiAlwaysOperation:
  case vpiEventuallyOperation:
    return 1;
  default:
    return UINT32_MAX;
  }
}

// IEEE 1800-2023 16.12: the weak always and the strong s_eventually take an
// optional cycle_delay_const_range_expression, which may end in $. s_always
// and the weak eventually require a bounded constant_range.
inline constexpr bool vpiTemporalRangeMayBeOpen(uint32_t code, bool strong) {
  return !(code == vpiAlwaysOperation && strong) &&
         !(code == vpiEventuallyOperation && !strong);
}

// The caller has already verified operator arity. IEEE 1800-2023 37.52
// and 37.54 give these bounds exact slots and distinct omission rules.
template <typename ReadBound, typename EqualSymbolic = std::equal_to<uint64_t>>
bool validVPITemporalBounds(uint32_t code, uint32_t count, bool strong,
                            ReadBound readBound, EqualSymbolic equalSymbolic = {}) {
  uint32_t first = firstVPITemporalBound(code);
  if (first >= count)
    return vpiTemporalRangeMayBeOpen(code, strong);
  VPITemporalBound lower = readBound(first);
  if (lower.kind != VPITemporalBound::Finite &&
      lower.kind != VPITemporalBound::Symbolic)
    return false;
  if (code == 89)
    return lower.kind == VPITemporalBound::Symbolic || lower.value != 1;
  if (first + 1 == count)
    return true;
  VPITemporalBound upper = readBound(first + 1);
  if (upper.kind == VPITemporalBound::Unbounded)
    return vpiTemporalRangeMayBeOpen(code, strong);
  if (upper.kind == VPITemporalBound::Invalid)
    return false;
  // A declaration has no numeric value for a formal. Its actual value and
  // order are checked at binding. The symbolic value identifies the formal.
  if (lower.kind == VPITemporalBound::Symbolic ||
      upper.kind == VPITemporalBound::Symbolic)
    return lower.kind != upper.kind || code == vpiAlwaysOperation ||
           code == vpiEventuallyOperation ||
           !equalSymbolic(lower.value, upper.value);
  if (upper.kind != VPITemporalBound::Finite)
    return false;
  return upper.value > lower.value ||
         ((code == vpiAlwaysOperation || code == vpiEventuallyOperation) &&
          upper.value == lower.value);
}

} // namespace talos::reflection

#endif // TALOS_REFLECTION_VPITEMPORALBOUNDS_H
