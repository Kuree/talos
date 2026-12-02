//===- DesignReflection.h - generated design reflection schema -*- C++ -*-===//

#ifndef TALOS_REFLECTION_DESIGNREFLECTION_H
#define TALOS_REFLECTION_DESIGNREFLECTION_H

#include "talos/Reflection/DesignReflectionLayout.h.inc"

#include <cstdint>
#include <string_view>

namespace talos::reflection {

inline constexpr std::string_view compilationUnitName = "$unit";
inline constexpr std::string_view compilationUnitPrefix = "$unit::";

constexpr bool isVPICompilationUnitName(std::string_view name) {
  return name == compilationUnitName ||
         name.substr(0, compilationUnitPrefix.size()) == compilationUnitPrefix;
}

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

// IEEE 1800-2023 37.62. Statement.Flags carries both values of vpiBlocking
// for event triggers and leaves the property unavailable in older images.
inline constexpr uint16_t statementEventBlockingKnown = UINT16_C(1) << 5;
inline constexpr uint16_t statementEventBlocking = UINT16_C(1) << 6;
inline constexpr uint16_t statementEventBlockingMask =
    statementEventBlockingKnown | statementEventBlocking;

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

// IEEE 1800-2023 37.48 and Annex M. Each side uses two bits for its
// edge and one presence bit so old images still report unavailable data.
inline constexpr uint16_t clockingEdgeMask = 0x3f;
inline constexpr uint16_t clockingEdgePresent = 4;
inline constexpr uint32_t vpiClockingEdgeValue(uint16_t edge) {
  constexpr uint32_t values[] = {0, 0x0d, 0x32, 0x3f};
  return values[edge & 3];
}
inline constexpr bool isVPIClockingEdgeProperty(uint32_t selector) {
  return selector == 651 || selector == 652;
}
inline constexpr bool isVPIClockingEdgeValue(uint64_t edge) {
  return edge == 0 || edge == 0x0d || edge == 0x32 || edge == 0x3f;
}
inline constexpr unsigned clockingEdgeShift(uint32_t selector) {
  return selector == 651 ? 0 : 3;
}
inline constexpr uint16_t encodeClockingEdge(uint32_t selector, uint32_t value) {
  uint16_t edge = value == 0 ? 0 : value == 0x0d ? 1 : value == 0x32 ? 2 : 3;
  return (edge | clockingEdgePresent) << clockingEdgeShift(selector);
}
inline constexpr uint16_t clockingEdgeField(uint16_t flags, uint32_t selector) {
  return (flags >> clockingEdgeShift(selector)) & 7;
}
inline constexpr bool validClockingEdgeFlags(uint16_t flags) {
  uint16_t input = clockingEdgeField(flags, 651);
  uint16_t output = clockingEdgeField(flags, 652);
  return (!input || (input & clockingEdgePresent)) &&
         (!output || (output & clockingEdgePresent));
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
  TimeLiteral = 2,
  RealLiteral = 3,
  Real = 4,
  String = 5,
};

// IEEE 1800-2023 37.83. The attribute's name and definition location
// occupy the ordinary compact record fields, with one bit for provenance.
inline constexpr uint16_t attributeOnDefinition = UINT16_C(1) << 0;
inline constexpr uint32_t expressionAttributeProfile = UINT32_C(1) << 2;

inline constexpr uint16_t vpiRealConstant = 2;
inline constexpr uint16_t vpiTimeConstant = 8;

inline constexpr bool isVPIFloatingLiteral(uint32_t kindAndFlags) {
  return kindAndFlags == uint32_t(FrozenValueKind::TimeLiteral) ||
         kindAndFlags == uint32_t(FrozenValueKind::RealLiteral);
}

inline constexpr bool consumeVPIDecimalDigits(std::string_view &text) {
  auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
  if (text.empty() || !digit(text.front()))
    return false;
  do {
    text.remove_prefix(1);
  } while (!text.empty() && (digit(text.front()) || text.front() == '_'));
  return true;
}

// IEEE 1800-2023 5.7.2 and Syntax 5-2. A sign belongs to the exponent or
// to a separate unary expression. A bare digit run is an integer.
inline constexpr bool isVPIRealLiteralSpelling(std::string_view text) {
  if (!consumeVPIDecimalDigits(text))
    return false;
  bool hasPoint = !text.empty() && text.front() == '.';
  if (hasPoint) {
    text.remove_prefix(1);
    if (!consumeVPIDecimalDigits(text))
      return false;
  }
  if (text.empty())
    return hasPoint;
  if (text.front() != 'e' && text.front() != 'E')
    return false;
  text.remove_prefix(1);
  if (!text.empty() && (text.front() == '+' || text.front() == '-'))
    text.remove_prefix(1);
  return consumeVPIDecimalDigits(text) && text.empty();
}

// IEEE 1800-2023 5.8. A time literal has unsigned decimal syntax and a
// unit suffix. Exponents are only available for ordinary real literals.
inline constexpr bool isVPITimeLiteralSpelling(std::string_view text) {
  if (!consumeVPIDecimalDigits(text))
    return false;
  if (!text.empty() && text.front() == '.') {
    text.remove_prefix(1);
    if (!consumeVPIDecimalDigits(text))
      return false;
  }
  return text == "s" || text == "ms" || text == "us" || text == "ns" ||
         text == "ps" || text == "fs";
}

inline constexpr uint32_t frozenValueKindMask = UINT32_C(0xff);
inline constexpr uint32_t frozenValueSigned = UINT32_C(1) << 8;
inline constexpr uint32_t frozenValueFourState = UINT32_C(1) << 9;

} // namespace talos::reflection

#endif // TALOS_REFLECTION_DESIGNREFLECTION_H
