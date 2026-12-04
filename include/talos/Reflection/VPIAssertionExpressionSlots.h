//===- VPIAssertionExpressionSlots.h - Compact assertion slots -*- C++ -*-===//

#ifndef TALOS_REFLECTION_VPIASSERTIONEXPRESSIONSLOTS_H
#define TALOS_REFLECTION_VPIASSERTIONEXPRESSIONSLOTS_H

#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITemporalBounds.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace talos::reflection {

// Private recipe metadata for an occurrence whose first operand is the
// matched expression and whose other operands are its ordered match items.
inline constexpr uint32_t expressionMatchProjection = UINT32_C(1) << 4;
// An untyped source constant whose spelling is #1step (Annex M).
inline constexpr uint32_t expressionOneStep = UINT32_C(1) << 5;
// A source-only operator with unsubstituted let formals.
inline constexpr uint32_t expressionLetTemplate = UINT32_C(1) << 6;
// IEEE 1800-2023 11.4.12.1. A bound zero replication retains its
// operands and has an empty packed result, with no semantic type row.
inline constexpr uint32_t expressionZeroReplication = UINT32_C(1) << 7;
// Operators in a written temporal bound have no elaborated result type.
inline constexpr uint32_t expressionLexicalBound = UINT32_C(1) << 8;
// IEEE 1800-2023 37.42 detail 8: "An argument consisting of the special value
// null shall be represented as an expression with a vpiType of vpiConstant
// and a vpiConstType of vpiNullConst." A source-only constant.
inline constexpr uint32_t expressionNullConstant = UINT32_C(1) << 9;
inline constexpr uint16_t vpiNullConstant = 11;
// 37.42 detail 8: a string literal argument "is a vpiConstant for which the
// vpiConstType is vpiStringConst".
inline constexpr uint16_t vpiStringConstant = 6;

inline constexpr bool validVPILexicalBoundArity(uint32_t code, uint32_t count) {
  if (code == 33 || code == 34) // Concatenation and replication.
    return count >= (code == 33 ? 1u : 2u);
  auto *operation = findVPISourceOperator(code);
  return operation && operation->arity == count &&
         integralOperatorRule(code) != VPIIntegralOperatorRule::Unsupported &&
         code != 67; // Cast requires a Typespec operand.
}
inline constexpr uint16_t vpiOneStepConstant = 9;
inline constexpr uint16_t vpiIntegerConstant = 7;

inline constexpr bool isVPIConcatenationDataOperand(uint32_t kind,
                                                    uint32_t code,
                                                    uint64_t ordinal) {
  return kind == uint32_t(VPIObjectKind::Operation) &&
         (code == 33 || (code == 34 && ordinal != 0));
}

inline constexpr bool isVPIZeroReplication(uint32_t kind, uint32_t code,
                                            uint32_t flags) {
  return kind == uint32_t(VPIObjectKind::Operation) && code == 34 &&
         flags == expressionZeroReplication;
}

// IEEE 1800-2023 5.7.1. The compact constant code preserves the written
// fill digit even when the numeric result has a different width or state
// domain. The two low bits use the same value and unknown planes as Packed.
inline constexpr uint16_t unbasedLiteralCodeBase = 0x100;
inline constexpr uint16_t vpiUnbasedLiteralCode(std::string_view spelling) {
  if (spelling.size() != 2 || spelling[0] != '\'')
    return 0;
  switch (spelling[1]) {
  case '0':
    return unbasedLiteralCodeBase;
  case '1':
    return unbasedLiteralCodeBase | 1;
  case 'x':
  case 'X':
    return unbasedLiteralCodeBase | 2;
  case 'z':
  case 'Z':
    return unbasedLiteralCodeBase | 3;
  default:
    return 0;
  }
}

inline constexpr bool isVPIUnbasedLiteralCode(uint32_t code) {
  return (code & ~uint32_t{3}) == unbasedLiteralCodeBase;
}

inline constexpr uint32_t vpiUnbasedLiteralPlanes(uint32_t code,
                                                  bool fourState) {
  uint32_t planes = code & 3;
  return !fourState && (planes & 2) ? 0 : planes;
}

// A let template has no instantiated variable for a written formal
// reference. Its contextual operand is the declaration handle itself.
inline constexpr bool isVPILetFormalSlot(uint32_t source, uint32_t selector,
                                          bool iterate, uint32_t target) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  return target == uint32_t(Kind::SeqFormalDecl) &&
         ((iterate && source == uint32_t(Kind::Operation) &&
           selector == uint32_t(Rel::OperandRel)) ||
          (!iterate &&
           (source == uint32_t(Kind::LetDecl) ||
            source == uint32_t(Kind::SeqFormalDecl)) &&
           selector == uint32_t(Rel::ExprRel)));
}

inline constexpr bool isVPILexicalFunctionCall(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::FuncCall) ||
         kind == uint32_t(VPIObjectKind::SysFuncCall);
}

// A live time query needs no source arguments or stored result. The compact
// SysFuncCall code distinguishes it from a lexical call with a frozen result.
enum class VPITimeQuery : uint16_t { None, Time, Stime, Realtime };
inline constexpr VPITimeQuery vpiTimeQuery(std::string_view name) {
  if (name == "$time")
    return VPITimeQuery::Time;
  if (name == "$stime")
    return VPITimeQuery::Stime;
  if (name == "$realtime")
    return VPITimeQuery::Realtime;
  return VPITimeQuery::None;
}
inline constexpr VPITimeQuery vpiTimeQuery(uint32_t kind, uint32_t code) {
  return kind == uint32_t(VPIObjectKind::SysFuncCall) &&
                 code <= uint32_t(VPITimeQuery::Realtime)
             ? static_cast<VPITimeQuery>(code)
             : VPITimeQuery::None;
}

inline constexpr std::string_view lexicalSystemFunction(std::string_view text) {
  if (vpiTimeQuery(text) != VPITimeQuery::None)
    return text;
  size_t end = text.find('(');
  if (end == std::string_view::npos || text.back() != ')')
    return {};
  auto name = text.substr(0, end);
  return name == "$clog2" || name == "$bits" ? name : std::string_view{};
}

// A written assertion formal has no storage in the lexical declaration.
// A contextual expression may refer to its declaration instead.
inline constexpr bool isVPIAssertionFormalOperandSlot(uint32_t source,
                                                      uint32_t selector,
                                                      bool iterate,
                                                      uint32_t target) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  if (!isVPIAssertionFormal(target))
    return false;
  if (iterate)
    return (source == uint32_t(Kind::Operation) &&
            selector == uint32_t(Rel::OperandRel)) ||
           (isVPILexicalFunctionCall(source) &&
            selector == uint32_t(Rel::ArgumentRel));
  if (source == uint32_t(Kind::SequenceDecl))
    return target == uint32_t(Kind::SeqFormalDecl) &&
           selector == uint32_t(Rel::ExprRel);
  if (source == uint32_t(Kind::Assignment))
    return selector == uint32_t(Rel::RhsRel);
  return source == uint32_t(Kind::PropertySpec) &&
         target == uint32_t(Kind::PropFormalDecl) &&
         (selector == uint32_t(Kind::PropertyExpr) ||
          selector == uint32_t(Rel::ClockingEventRel) ||
          selector == uint32_t(Rel::DisableConditionRel));
}

inline constexpr bool isVPIAssertionBodySlot(uint32_t source, uint32_t selector,
                                             bool iterate) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  return !iterate &&
         ((source == uint32_t(Kind::SequenceDecl) &&
           selector == uint32_t(Rel::ExprRel)) ||
          (source == uint32_t(Kind::PropertySpec) &&
           selector == uint32_t(Kind::PropertyExpr)));
}

inline constexpr bool vpiTemporalOperandRequiresSequence(uint32_t operation,
                                                          uint64_t ordinal) {
  return (operation >= 53 && operation <= 61) ||
         (ordinal == 0 && (operation == 51 || operation == 52 ||
                           operation == 87 || operation == 88));
}

inline constexpr bool vpiTemporalOperandExcludesSequenceFormal(
    uint32_t operation, uint64_t ordinal) {
  // IEEE 1800-2023 16.8.1. Sequence formals cannot be the Boolean
  // expression of throughout, or use goto or nonconsecutive repetition.
  return ordinal == 0 &&
         (operation == 57 || operation == 59 || operation == 61);
}

inline constexpr bool isVPIFormalMatchProjectionSlot(
    uint32_t source, uint32_t selector, bool iterate, uint32_t target,
    uint32_t operation = 0, uint32_t flags = 0, uint64_t ordinal = 0) {
  if (!isVPIAssertionFormalOperandSlot(source, selector, iterate, target))
    return false;
  if (!iterate)
    return isVPIAssertionBodySlot(source, selector, iterate);

  // IEEE 1800-2023 37.52 and 37.54. Boolean controls and numeric bounds
  // are data expressions. Only assertion operands can carry match items.
  const bool hasCondition =
      vpiTemporalOperandExcludesSequenceFormal(operation, 0) ||
      operation == 77 || operation == 78 || // if / if-else
      (operation >= 83 && operation <= 86);  // accept / reject variants
  return (flags & expressionTemporal) &&
         ordinal < firstVPITemporalBound(operation) &&
         (ordinal != 0 || !hasCondition);
}

inline constexpr bool isVPIClockingSkewSlot(uint32_t kind, uint32_t selector) {
  return isVPIClockingObject(kind) &&
         (selector == uint32_t(VPIRelationKind::InputSkewRel) ||
          selector == uint32_t(VPIRelationKind::OutputSkewRel));
}

inline constexpr bool vpiSkewUsesDelayControl(uint32_t kind, uint32_t selector) {
  return isVPIClockingSkewSlot(kind, selector) &&
         (kind == uint32_t(VPIObjectKind::ClockingBlock) ||
          selector == uint32_t(VPIRelationKind::InputSkewRel));
}

inline constexpr bool isVPIConstantDeclaration(uint32_t kind) {
  using Kind = VPIObjectKind;
  return kind == uint32_t(Kind::Constant) || kind == uint32_t(Kind::Parameter) ||
         kind == uint32_t(Kind::SpecParam) || kind == uint32_t(Kind::EnumConst);
}

// Source occurrences of a virtual-interface clocking block and its event.
inline constexpr bool isVPIClockingReference(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::ClockingBlock) ||
         kind == uint32_t(VPIObjectKind::NamedEvent);
}

inline constexpr bool isVPIMatchAssignment(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::Assignment);
}

// IEEE 1800-2023 16.11 permits tasks and void functions as match items.
inline constexpr bool isVPIMatchCall(uint32_t kind) {
  switch (static_cast<VPIObjectKind>(kind)) {
  case VPIObjectKind::TaskCall:
  case VPIObjectKind::SysTaskCall:
  case VPIObjectKind::MethodTaskCall:
  case VPIObjectKind::FuncCall:
  case VPIObjectKind::MethodFuncCall:
    return true;
  default:
    return false;
  }
}

// Only the projected use of a formal carries the match items.
inline constexpr bool isVPIFormalMatchItemSlot(uint32_t source,
                                               uint32_t selector, bool iterate,
                                               uint32_t target) {
  return isVPIAssertionFormal(source) && iterate &&
         selector == uint32_t(VPIRelationKind::MatchItemRel) &&
         (isVPIMatchAssignment(target) || isVPIMatchCall(target));
}

inline constexpr bool isVPIMatchLvalueSelection(uint32_t kind) {
  return isVPIBitSelection(kind) ||
         kind == uint32_t(VPIObjectKind::PartSelect) ||
         kind == uint32_t(VPIObjectKind::IndexedPartSelect);
}

// IEEE 1800-2023 11.4.1, 16.10 and 37.64.
inline constexpr uint32_t vpiMatchAssignmentArity(uint32_t code) {
  switch (code) {
  case 62:
  case 63:
  case 64:
  case 65: // post/pre increment/decrement
    return 1;
  case 11:
  case 12:
  case 13: // subtraction, division, modulus
  case 22:
  case 23:
  case 41:
  case 42: // shifts
  case 24:
  case 25: // addition, multiplication
  case 28:
  case 29:
  case 30: // bitwise and/or/xor
  case 82: // vpiAssignmentOp
    return 2;
  default:
    return 0;
  }
}

inline constexpr bool isVPIStructuredAssertionExpression(uint32_t kind) {
  return isVPIClockingReference(kind) ||
         kind == uint32_t(VPIObjectKind::CaseProperty) ||
         kind == uint32_t(VPIObjectKind::CasePropertyItem) ||
         kind == uint32_t(VPIObjectKind::ClockedProp) ||
         kind == uint32_t(VPIObjectKind::ClockedSeq) ||
         kind == uint32_t(VPIObjectKind::MulticlockSequenceExpr) ||
         kind == uint32_t(VPIObjectKind::EventControl) ||
         kind == uint32_t(VPIObjectKind::DelayControl) ||
         kind == uint32_t(VPIObjectKind::SequenceInst) ||
         isVPILexicalFunctionCall(kind);
}

inline constexpr VPIObjectKind vpiInvocationDeclaration(uint32_t kind) {
  using Kind = VPIObjectKind;
  switch (static_cast<Kind>(kind)) {
  case Kind::SequenceInst:
    return Kind::SequenceDecl;
  case Kind::FuncCall:
    return Kind::Function;
  default:
    return static_cast<Kind>(0);
  }
}

inline constexpr bool validVPIAssertionExpressionArity(uint32_t kind,
                                                       uint32_t count) {
  switch (static_cast<VPIObjectKind>(kind)) {
  case VPIObjectKind::CaseProperty:
  case VPIObjectKind::MulticlockSequenceExpr:
    return count >= 2;
  case VPIObjectKind::CasePropertyItem:
  case VPIObjectKind::SequenceInst:
  case VPIObjectKind::FuncCall:
    return count >= 1;
  case VPIObjectKind::SysFuncCall:
    return count == 1;
  case VPIObjectKind::EventControl:
  case VPIObjectKind::DelayControl:
  case VPIObjectKind::ClockingBlock:
  case VPIObjectKind::NamedEvent:
    return count == 1;
  case VPIObjectKind::ClockedProp:
  case VPIObjectKind::ClockedSeq:
    return count == 2;
  default:
    return false;
  }
}

inline constexpr bool isVPIClockSyntax(uint32_t code) {
  switch (code) {
  case 35: // vpiEventOrOp
  case 39: // vpiPosedgeOp
  case 40: // vpiNegedgeOp
  case 68: // vpiIffOp
    return true;
  default:
    return false;
  }
}

inline constexpr bool vpiClockOperandPermitsEvent(uint32_t code,
                                                  uint64_t ordinal) {
  return code == 35 || (code == 68 && ordinal == 0);
}

inline constexpr bool isVPISourceControlOperand(uint32_t kind, uint32_t code,
                                                bool hasFlags, bool eventSlot) {
  if (kind == uint32_t(VPIObjectKind::SequenceInst))
    return eventSlot && !hasFlags; // IEEE 1800-2023 9.4.2.4.
  if (kind == uint32_t(VPIObjectKind::NamedEvent))
    return eventSlot && !hasFlags && !code;
  return kind == uint32_t(VPIObjectKind::Operation) && !hasFlags &&
         (eventSlot || !isVPIClockSyntax(code));
}

struct VPIAssertionOperandRange {
  uint32_t selector = 0;
  uint32_t first = 0;
  uint32_t count = 0;
  bool iterate = false;
};

// IEEE 1800-2023 37.52–37.56. Each structure stores fixed slots or dense
// groups. Default case arms have no labels.
inline constexpr std::array<VPIAssertionOperandRange, 2>
vpiAssertionOperandRanges(uint32_t kind, uint32_t count) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  if (!validVPIAssertionExpressionArity(kind, count))
    return {};
  switch (static_cast<Kind>(kind)) {
  case Kind::EventControl:
    return {{{uint32_t(Rel::ConditionRel), 0, 1, false}, {0, count, 0, false}}};
  case Kind::DelayControl:
    return {{{uint32_t(Rel::DelayRel), 0, 1, false}, {0, count, 0, false}}};
  case Kind::ClockingBlock:
  case Kind::NamedEvent:
    return {{{uint32_t(Rel::PrefixRel), 0, 1, false}, {0, count, 0, false}}};
  case Kind::CaseProperty:
    return {{{uint32_t(Rel::ConditionRel), 0, 1, false},
             {uint32_t(Kind::CasePropertyItem), 1, count - 1, true}}};
  case Kind::CasePropertyItem:
    return {{{uint32_t(Kind::PropertyExpr), 0, 1, false},
             {uint32_t(Rel::ExprRel), 1, count - 1, true}}};
  case Kind::ClockedProp:
    return {{{uint32_t(Rel::ClockingEventRel), 0, 1, false},
             {uint32_t(Kind::PropertyExpr), 1, 1, false}}};
  case Kind::ClockedSeq:
    return {{{uint32_t(Rel::ClockingEventRel), 0, 1, false},
             {uint32_t(Rel::ExprRel), 1, 1, false}}};
  case Kind::MulticlockSequenceExpr:
    return {
        {{uint32_t(Kind::ClockedSeq), 0, count, true}, {0, count, 0, false}}};
  case Kind::SysFuncCall:
    return {{{uint32_t(Rel::ArgumentRel), 0, 1, true}, {0, count, 0, false}}};
  case Kind::SequenceInst:
  case Kind::FuncCall:
    return {{{uint32_t(vpiInvocationDeclaration(kind)), 0, 1, false},
             {uint32_t(Rel::ArgumentRel), 1, count - 1, true}}};
  default:
    return {};
  }
}

inline constexpr bool isVPIClockExpressionSlot(uint32_t kind,
                                               uint32_t selector) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  return ((kind == uint32_t(Kind::ClockedProp) ||
           kind == uint32_t(Kind::ClockedSeq)) &&
          selector == uint32_t(Rel::ClockingEventRel)) ||
         (kind == uint32_t(Kind::EventControl) &&
          selector == uint32_t(Rel::ConditionRel));
}

inline constexpr bool isVPIVariableOrNetDeclaration(uint32_t kind) {
  const auto *descriptor = findVPIObjectKind(kind);
  return descriptor &&
         (descriptor->families & (vpiFamilyMask(VPIObjectFamily::Variable) |
                                  vpiFamilyMask(VPIObjectFamily::Net)));
}

// Declaration leaves preserve exact identity without synthesizing a value.
inline constexpr bool isVPIInvocationLeaf(uint32_t kind, uint32_t selector,
                                          uint32_t targetKind) {
  uint32_t declaration = uint32_t(vpiInvocationDeclaration(kind));
  return declaration &&
         ((selector == declaration && targetKind == declaration) ||
          (selector == uint32_t(VPIRelationKind::ArgumentRel) &&
           isVPIVariableOrNetDeclaration(targetKind)));
}

inline constexpr bool validVPISequenceInstanceFlags(uint32_t flags) {
  return flags == expressionStrengthKnown ||
         flags == (expressionStrengthKnown | expressionStrong);
}

// IEEE 1800-2023 16.13.1 and 37.56. A later segment starts at the nearest
// possibly overlapping tick by default. This bit selects the strictly
// subsequent tick (##1). The first segment carries no handoff.
inline constexpr uint32_t clockedSequenceStrictHandoff = UINT32_C(1) << 3;

inline constexpr bool validVPIAssertionStructureFlags(uint32_t kind,
                                                      uint32_t flags) {
  using Kind = VPIObjectKind;
  return kind == uint32_t(Kind::ClockedSeq)
             ? flags == clockedSequenceStrictHandoff
             : (kind == uint32_t(Kind::SequenceInst) ||
                kind == uint32_t(Kind::MulticlockSequenceExpr)) &&
                   validVPISequenceInstanceFlags(flags);
}

inline constexpr bool isVPIAssertionValueControlSlot(uint32_t kind,
                                                     uint32_t selector) {
  using Kind = VPIObjectKind;
  using Rel = VPIRelationKind;
  return (kind == uint32_t(Kind::CaseProperty) &&
          selector == uint32_t(Rel::ConditionRel)) ||
         (kind == uint32_t(Kind::CasePropertyItem) &&
          selector == uint32_t(Rel::ExprRel));
}

inline constexpr bool isVPIComputedChildRelation(uint32_t kind,
                                                 uint32_t selector) {
  if (selector == uint32_t(VPIRelationKind::MatchItemRel))
    return true;
  if (isVPIMatchAssignment(kind))
    return selector == uint32_t(VPIRelationKind::LhsRel) ||
           selector == uint32_t(VPIRelationKind::RhsRel);
  if (kind == uint32_t(VPIObjectKind::EventControl))
    return selector == uint32_t(VPIRelationKind::ConditionRel);
  if (kind == uint32_t(VPIObjectKind::DelayControl))
    return selector == uint32_t(VPIRelationKind::DelayRel);
  if (isVPIClockingReference(kind))
    return selector == uint32_t(VPIRelationKind::PrefixRel);
  if (kind == uint32_t(VPIObjectKind::SysFuncCall))
    return selector == uint32_t(VPIRelationKind::ArgumentRel);
  if (!isVPIStructuredAssertionExpression(kind))
    return isVPIExpressionChildRelation(selector);
  for (auto range : vpiAssertionOperandRanges(kind, 2))
    if (range.count && range.selector == selector)
      return true;
  return false;
}

} // namespace talos::reflection

#endif // TALOS_REFLECTION_VPIASSERTIONEXPRESSIONSLOTS_H
