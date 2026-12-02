//===- DesignReflection.h - generated design reflection schema -*- C++ -*-===//

#ifndef TALOS_REFLECTION_DESIGNREFLECTION_H
#define TALOS_REFLECTION_DESIGNREFLECTION_H

#include "talos/Reflection/DesignReflectionLayout.h.inc"

#include <cstdint>

namespace talos::reflection {

// CallSiteBinding.Flags. The call was written in a sequence_match_item slot
// (IEEE 1800-2023 16.11) and may be borrowed by its operand projection.
inline constexpr uint32_t callSiteSequenceMatchItem = UINT32_C(1) << 3;

// Statement.Flags has no separate property rows for immediate-assertion
// timing modes (IEEE 1800-2023 16.4 and 37.55).
inline constexpr uint16_t statementAssertionDeferred = UINT16_C(1) << 2;
inline constexpr uint16_t statementAssertionFinal = UINT16_C(1) << 3;
inline constexpr uint16_t statementAssertionTimingKnown = UINT16_C(1) << 4;
inline constexpr uint16_t statementAssertionTimingMask =
    statementAssertionDeferred | statementAssertionFinal |
    statementAssertionTimingKnown;
inline constexpr uint16_t statementAssertionFlag(uint32_t selector) {
  switch (selector) {
  case 657: // vpiIsDeferred
    return statementAssertionDeferred;
  case 670: // vpiIsFinal
    return statementAssertionFinal;
  default:
    return 0;
  }
}

// Assertion formals and clocking IO encode IEEE 1800-2023 37.48, 37.51 and
// 37.53 directions in StaticObject.Flags. The property-formal input bit is
// unchanged.
inline constexpr unsigned assertionFormalDirectionShift = 11;
inline constexpr uint16_t assertionFormalDirectionMask =
    UINT16_C(3) << assertionFormalDirectionShift;

inline constexpr uint16_t encodeAssertionFormalDirection(uint32_t direction) {
  return (direction == 5 ? 0 : direction) << assertionFormalDirectionShift;
}

inline constexpr uint32_t decodeAssertionFormalDirection(uint16_t flags) {
  uint16_t direction =
      (flags & assertionFormalDirectionMask) >> assertionFormalDirectionShift;
  return direction ? direction : 5; // vpiNoDirection
}

// The upper four compact StaticObject.Flags bits are private to concurrent
// assertions on concurrent assertion objects. Formal declarations reuse
// bit 12 for direction. A cleared pair preserves unavailable values in older images.
struct ConcurrentAssertionPropertyBits {
  uint16_t known;
  uint16_t value;
};
inline constexpr ConcurrentAssertionPropertyBits assertionClockInferredBits{
    UINT16_C(1) << 12, UINT16_C(1) << 13};
inline constexpr ConcurrentAssertionPropertyBits assertionCoverSequenceBits{
    UINT16_C(1) << 14, UINT16_C(1) << 15};
inline constexpr uint16_t concurrentAssertionPropertyMask =
    assertionClockInferredBits.known | assertionClockInferredBits.value |
    assertionCoverSequenceBits.known | assertionCoverSequenceBits.value;
inline constexpr ConcurrentAssertionPropertyBits
concurrentAssertionPropertyBits(uint32_t selector) {
  switch (selector) {
  case 649: // vpiIsClockInferred
    return assertionClockInferredBits;
  case 659: // vpiIsCoverSequence
    return assertionCoverSequenceBits;
  default:
    return {};
  }
}

// ExpressionRootBinding.Mode keeps the traversal mode in bit zero. Bit one
// makes OwnerIndexAndTable a DefinitionMember index in its own namespace.
inline constexpr uint16_t expressionRootDefinitionMember = UINT16_C(1) << 1;
// Bit two selects the original concrete TypeParameter default. TemplateIndex
// is then a semantic type index, FirstLeaf a source filename offset (UINT32_MAX
// when absent), and Ordinal the source line. No recipe or leaf is referenced.
inline constexpr uint16_t expressionRootConcreteTypeDefault = UINT16_C(1) << 2;

// Source-only operations reuse ExpressionNode.FrozenValueIndex. The legacy
// no-value sentinel continues to describe an ordinary source-only operation.
inline constexpr uint32_t expressionTemporal = UINT32_C(1) << 0;
inline constexpr uint32_t expressionStrengthKnown = UINT32_C(1) << 1;
inline constexpr uint32_t expressionStrong = UINT32_C(1) << 2;
inline constexpr uint32_t expressionSourceFlagMask =
    expressionTemporal | expressionStrengthKnown | expressionStrong;
inline constexpr uint32_t expressionSourceFlags(uint32_t word) {
  return word == UINT32_MAX ? 0 : word;
}
inline constexpr bool validExpressionSourceFlags(uint32_t flags) {
  return !(flags & ~expressionSourceFlagMask) &&
         (!flags || (flags & expressionTemporal)) &&
         (!(flags & expressionStrong) || (flags & expressionStrengthKnown));
}

enum class FrozenValueKind : uint8_t {
  Packed = 1,
};

inline constexpr uint32_t frozenValueKindMask = UINT32_C(0xff);
inline constexpr uint32_t frozenValueSigned = UINT32_C(1) << 8;
inline constexpr uint32_t frozenValueFourState = UINT32_C(1) << 9;

} // namespace talos::reflection

#endif // TALOS_REFLECTION_DESIGNREFLECTION_H
