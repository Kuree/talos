//===- VPITemporalBounds.h - VPI assertion range validation -----*- C++ -*-===//

#ifndef TALOS_REFLECTION_VPITEMPORALBOUNDS_H
#define TALOS_REFLECTION_VPITEMPORALBOUNDS_H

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
  case 90: // vpiAlwaysOp
  case 91: // vpiEventuallyOp
    return 1;
  default:
    return UINT32_MAX;
  }
}

// The caller has already verified operator arity. IEEE 1800-2023 37.52
// and 37.54 give these bounds exact slots and distinct omission rules.
template <typename ReadBound, typename EqualSymbolic = std::equal_to<uint64_t>>
bool validVPITemporalBounds(uint32_t code, uint32_t count, bool strong,
                            ReadBound readBound, EqualSymbolic equalSymbolic = {}) {
  uint32_t first = firstVPITemporalBound(code);
  // IEEE 1800-2023 16.12: only the weak always and the strong s_eventually
  // are written without a range (s_always and eventually require one).
  if (first >= count)
    return !(code == 90 && strong) && !(code == 91 && !strong);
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
    return !(code == 90 && strong) && !(code == 91 && !strong);
  if (upper.kind == VPITemporalBound::Invalid)
    return false;
  // A declaration has no numeric value for a formal. Its actual value and
  // order are checked at binding. The symbolic value identifies the formal.
  if (lower.kind == VPITemporalBound::Symbolic ||
      upper.kind == VPITemporalBound::Symbolic)
    return lower.kind != upper.kind || code == 90 || code == 91 ||
           !equalSymbolic(lower.value, upper.value);
  if (upper.kind != VPITemporalBound::Finite)
    return false;
  return upper.value > lower.value ||
         ((code == 90 || code == 91) && upper.value == lower.value);
}

} // namespace talos::reflection

#endif // TALOS_REFLECTION_VPITEMPORALBOUNDS_H
