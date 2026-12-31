//===- DesignReflection.h - generated design reflection schema -*- C++ -*-===//

#ifndef TALOS_REFLECTION_DESIGNREFLECTION_H
#define TALOS_REFLECTION_DESIGNREFLECTION_H

#include "talos/Reflection/DesignReflectionLayout.h.inc"
#include "talos/Reflection/VPIObjectModel.h"

#include <cstdint>
#include <string_view>

namespace talos::reflection {

inline constexpr std::string_view compilationUnitName = "$unit";
inline constexpr std::string_view compilationUnitPrefix = "$unit::";

constexpr bool isVPICompilationUnitName(std::string_view name) {
  return name == compilationUnitName ||
         name.substr(0, compilationUnitPrefix.size()) == compilationUnitPrefix;
}

// IEEE 1800-2023 9.3.4: the items declared in an unnamed block cannot be
// hierarchically referenced (6.21). A record is such an item when its vpiScope
// relation targets a begin or fork statement without a block name (a named
// block has its own kind, vpiNamedBegin or vpiNamedFork). The serializer
// leaves such a record out of the name index, and the validator requires that.
inline constexpr bool isUnnamedBlockItemScope(TableKind scopeTable,
                                              uint32_t scopeKind) {
  return scopeTable == TableKind::Statement &&
         (scopeKind == uint32_t(VPIObjectKind::Begin) ||
          scopeKind == uint32_t(VPIObjectKind::Fork));
}

// Definition.Flags stores these directives for modules, interfaces and
// programs (IEEE 1800-2023 22.8, 22.9 and 37.10). Zero means unavailable.
// Gate and switch definitions use the same field for their primitive subtype.
inline constexpr uint16_t definitionDirectiveMask = 0x3f;
inline constexpr unsigned definitionUnconnectedDriveShift = 4;
inline constexpr uint16_t encodeDefinitionDirectives(uint16_t netType,
                                                     uint16_t drive) {
  return netType | (drive << definitionUnconnectedDriveShift);
}
inline constexpr uint16_t definitionDefaultNetType(uint16_t flags) {
  return flags & 0xf;
}
inline constexpr uint16_t definitionUnconnectedDrive(uint16_t flags) {
  return (flags & definitionDirectiveMask) >> definitionUnconnectedDriveShift;
}

// CallSiteBinding.Flags. The call was written in a sequence_match_item slot
// (IEEE 1800-2023 16.11) and may be borrowed by its operand projection.
inline constexpr uint32_t callSiteSequenceMatchItem = UINT32_C(1) << 3;
// The call is a user-defined system task (IEEE 1800-2023 36.9.1); Reserved
// carries its dense slot.
inline constexpr uint32_t callSiteUserSystemTask = UINT32_C(1) << 4;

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

// IEEE 1800-2023 37.12 detail 6. Statement.Flags retains the join value
// plus one, with zero denoting unavailable metadata in older images.
inline constexpr unsigned statementJoinTypeShift = 7;
inline constexpr uint16_t statementJoinTypeMask = UINT16_C(3)
                                                  << statementJoinTypeShift;
inline constexpr uint16_t encodeStatementJoinType(uint32_t join) {
  return (join + 1) << statementJoinTypeShift;
}
inline constexpr uint16_t statementJoinTypeCode(uint16_t flags) {
  return (flags & statementJoinTypeMask) >> statementJoinTypeShift;
}

// A generated process retains its enclosing generate scope in vpiScope.
inline constexpr uint16_t statementGeneratedScope = UINT16_C(1) << 9;

inline constexpr bool processMatchesGenerateScope(std::string_view process,
                                                  std::string_view scope) {
  if (scope.empty() || process.substr(0, scope.size()) != scope)
    return false;
  process.remove_prefix(scope.size());
  constexpr std::string_view suffix = ".$code_unit_";
  if (process.substr(0, suffix.size()) != suffix)
    return false;
  process.remove_prefix(suffix.size());
  for (char digit : process)
    if (digit < '0' || digit > '9')
      return false;
  return !process.empty();
}

// Static IO declarations store their exact vpiDirection in the low bits.
inline constexpr uint16_t staticIODirectionMask = UINT16_C(7);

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

// IEEE 1800-2023 37.39 and Annex M. Both kinds use their compact static
// flags for fixed properties. Zero denotes omitted polarity internally.
inline constexpr uint16_t modulePathFlagMask = 0x3f;
inline constexpr uint16_t pathTermFlagMask = 0x07;
// IEEE 1800-2023 37.3.4 and Syntax 30-6. A min/typ/max expression
// occupies one operand of a multiple-delay list.
inline constexpr uint16_t vpiPathDelayListOperation = 37;
inline constexpr bool validVPIPathDelayListArity(uint64_t count) {
  return count == 2 || count == 3 || count == 6 || count == 12;
}
inline constexpr bool isModulePathProperty(uint32_t selector) {
  return selector == 34 || selector == 35 || selector == 37 || selector == 71;
}
inline constexpr bool isPathTermProperty(uint32_t selector) {
  return selector == 20 || selector == 36;
}
inline constexpr bool validModulePathProperty(uint32_t selector, uint64_t value) {
  if (selector == 34 || selector == 35)
    return value >= 1 && value <= 3;
  if (selector == 37)
    return value == 1 || value == 2;
  return selector == 71 && value <= 1;
}
inline constexpr bool validPathTermProperty(uint32_t selector, uint64_t value) {
  if (selector == 20)
    return value == 1 || value == 2;
  return selector == 36 && isVPIClockingEdgeValue(value);
}
inline constexpr uint16_t encodeModulePathProperty(uint32_t selector, uint32_t value) {
  if (selector == 34 || selector == 35)
    return (value == 3 ? 0 : value) << (selector == 34 ? 0 : 2);
  return selector == 37 ? (value == 1 ? 0x10 : 0) : (value ? 0x20 : 0);
}
inline constexpr uint16_t encodePathTermProperty(uint32_t selector, uint32_t value) {
  if (selector == 20)
    return value == 2 ? 1 : 0;
  return (encodeClockingEdge(651, value) & 3) << 1;
}
inline constexpr uint32_t modulePathProperty(uint32_t selector, uint16_t flags) {
  if (selector == 34 || selector == 35) {
    uint32_t polarity = (flags >> (selector == 34 ? 0 : 2)) & 3;
    return polarity ? polarity : 3;
  }
  return selector == 37 ? (flags & 0x10 ? 1 : 2) : bool(flags & 0x20);
}
inline constexpr uint32_t pathTermProperty(uint32_t selector, uint16_t flags) {
  return selector == 20 ? (flags & 1 ? 2 : 1)
                        : vpiClockingEdgeValue(flags >> 1);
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

// A bound expression leaf can name a whole instance through its definition
// binding. This sentinel is the absence of a member of that definition.
inline constexpr uint32_t expressionWholeInstance = UINT32_MAX;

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
  PathTiming = 6,
  TimingCheckLimits = 7,
  PrimitiveTiming = 8,
  UdpTableEntry = 9,
};

// An authored symbol occupies two ASCII bytes. The second byte is zero
// for a simple field and carries the destination state for a transition.
inline constexpr uint16_t udpTableSymbol(uint8_t first, uint8_t second = 0) {
  return uint16_t(first) << 8 | second;
}
inline constexpr uint32_t udpTableSequential = UINT32_C(1) << 8;
inline constexpr bool isVPIUdpTableEntry(uint32_t kindAndFlags) {
  return (kindAndFlags & ~udpTableSequential) ==
         uint32_t(FrozenValueKind::UdpTableEntry);
}
inline constexpr uint32_t vpiSequentialUdpPrimitive = 27;
inline constexpr uint32_t vpiCombinationalUdpPrimitive = 28;
inline constexpr bool isVPIUdpPrimitive(uint32_t type) {
  return type == vpiSequentialUdpPrimitive || type == vpiCombinationalUdpPrimitive;
}

// PathTiming holds one bank of signed 64-bit design precision ticks followed
// by the optional reject and error banks. BitWidth records one bank's width.
inline constexpr uint32_t pathTimingReject = UINT32_C(1) << 8;
inline constexpr uint32_t pathTimingError = UINT32_C(1) << 9;
inline constexpr uint32_t pathTimingDelayInvariant = UINT32_C(1) << 10;
inline constexpr uint32_t pathTimingPulseInvariant = UINT32_C(1) << 11;
// Optional additional banks are followed by a 64-bit map. Each of the nine
// low nibbles selects a bank, in delay/reject/error then min/typ/max order.
inline constexpr uint32_t pathTimingCornerMap = UINT32_C(1) << 12;
// With runtime annotation, the last word is the SDF row of the path.
inline constexpr uint32_t pathTimingSDF = UINT32_C(1) << 13;
inline constexpr unsigned pathTimingMissingCorner = 15;
inline constexpr uint32_t pathTimingFlags =
    pathTimingReject | pathTimingError | pathTimingDelayInvariant |
    pathTimingPulseInvariant | pathTimingCornerMap | pathTimingSDF;
inline constexpr bool isVPIPathTiming(uint32_t kindAndFlags) {
  return (kindAndFlags & ~pathTimingFlags) == uint32_t(FrozenValueKind::PathTiming);
}
inline constexpr unsigned pathTimingBankIndex(uint32_t flags, unsigned bank) {
  if (bank == 1)
    return (flags & pathTimingReject) ? 1 : 0;
  if (bank == 2 && (flags & pathTimingError))
    return (flags & pathTimingReject) ? 2 : 1;
  return 0;
}
inline constexpr unsigned pathTimingCornerShift(unsigned bank,
                                                 unsigned corner) {
  return 4 * (bank * 3 + corner);
}
inline constexpr unsigned pathTimingCornerIndex(uint64_t map, unsigned bank,
                                                 unsigned corner) {
  return (map >> pathTimingCornerShift(bank, corner)) & 15;
}

// IEEE 1800-2023 37.83. The attribute's name and definition location
// occupy the ordinary compact record fields, with one bit for provenance.
inline constexpr uint16_t attributeOnDefinition = UINT16_C(1) << 0;
inline constexpr uint32_t expressionAttributeProfile = UINT32_C(1) << 2;
inline constexpr uint32_t coverageScopeProfile = UINT32_C(1) << 3;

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
