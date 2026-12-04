//===- VPIObjectModel.h - generated IEEE VPI inventory ----------*- C++ -*-===//

#ifndef TALOS_REFLECTION_VPIOBJECTMODEL_H
#define TALOS_REFLECTION_VPIOBJECTMODEL_H

#include "talos/Reflection/VPIObjectModel.h.inc"

namespace talos::reflection {
inline constexpr bool isVPIPrimitiveDelayOwner(uint32_t kind) {
  return vpiObjectSetContains(VPIObjectSetID::PrimitiveConcreteObjects, kind) ||
         vpiObjectSetContains(VPIObjectSetID::PrimitiveArrayObjects, kind);
}

// IEEE 1800-2023 28.3 and 29.8. With no subtype, use the object kind's
// structural bound until the built-in definition or array member is resolved.
inline constexpr unsigned vpiPrimitiveDelayMaxArity(uint32_t kind,
                                                    uint32_t subtype = 0) {
  if (kind == uint32_t(VPIObjectKind::Udp) ||
      kind == uint32_t(VPIObjectKind::UdpArray))
    return 2;
  switch (subtype) {
  case 19: // rtran
  case 22: // tran
  case 25: // pullup
  case 26: // pulldown
    return 0;
  default:
    // Enable gates and MOS/CMOS switches admit delay3.
    return !subtype || (subtype >= 9 && subtype <= 18) ? 3 : 2;
  }
}

// IEEE 1800-2023 37.42: the call kinds that return a value. Only these can be
// expression operands (37.59).
inline constexpr bool isVPIFunctionCall(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::FuncCall) ||
         kind == uint32_t(VPIObjectKind::MethodFuncCall) ||
         kind == uint32_t(VPIObjectKind::SysFuncCall);
}

inline constexpr bool isVPIAssertionFormal(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::PropFormalDecl) ||
         kind == uint32_t(VPIObjectKind::SeqFormalDecl);
}

inline constexpr bool isVPIAssertionFormalDirection(uint32_t kind,
                                                     uint64_t direction) {
  return isVPIAssertionFormal(kind) &&
         (direction == 5 || direction == 1 ||
          (kind == uint32_t(VPIObjectKind::SeqFormalDecl) &&
           (direction == 2 || direction == 3)));
}

inline constexpr bool hasVPILocalDeclarationDirection(uint32_t kind) {
  return isVPIAssertionFormal(kind) ||
         kind == uint32_t(VPIObjectKind::ClockingIODecl);
}

inline constexpr bool isVPIClockingIODirection(uint64_t direction) {
  return direction >= 1 && direction <= 3; // vpiInput, vpiOutput, vpiInout.
}

inline constexpr bool isVPIClockingObject(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::ClockingBlock) ||
         kind == uint32_t(VPIObjectKind::ClockingIODecl);
}

inline constexpr bool vpiAssertionFormalAllowsDefault(uint32_t direction) {
  return direction == 1 || direction == 5; // vpiInput or vpiNoDirection
}

// Reverse uses and connectivity are derived from the owning source slot;
// only these forward relations belong to a compact expression's syntax tree.
inline constexpr bool isVPIExpressionChildRelation(uint32_t selector) {
  switch (static_cast<VPIRelationKind>(selector)) {
  case VPIRelationKind::OperandRel:
  case VPIRelationKind::ParentRel:
  case VPIRelationKind::IndexRel:
  case VPIRelationKind::LeftRangeRel:
  case VPIRelationKind::RightRangeRel:
  case VPIRelationKind::BaseExprRel:
  case VPIRelationKind::WidthExprRel:
    return true;
  default:
    return false;
  }
}

// Source-only recipes preserve syntax, independently of any elaborated value.
// Concatenation and event lists have variable arity; ordinary operator arities
// come from the generated source-operator inventory.
inline constexpr VPISourceOperatorDescriptor vpiSourceEventOperators[] = {
    {"event_or", 35, 0, "or", 0, false},
    {"posedge", 39, 1, "posedge", 14, false},
    {"negedge", 40, 1, "negedge", 14, false},
    {"iff", 68, 2, "iff", 1, false}};
inline constexpr const VPISourceOperatorDescriptor *
findVPISourceOnlyOperator(uint32_t operation) {
  if (auto descriptor = findVPISourceOperator(operation))
    return descriptor;
  for (const auto &descriptor : vpiSourceEventOperators)
    if (descriptor.value == operation)
      return &descriptor;
  return nullptr;
}
// IEEE 1800-2023 37.42 detail 8: "An empty (omitted) argument (see 21.2.1)
// shall be represented as an expression with a vpiType of vpiOperation and a
// vpiOpType of vpiNullOp." It has no operands.
inline constexpr uint32_t vpiNullOperation = 36;
inline constexpr bool validVPISourceOnlyArity(uint32_t operation,
                                              uint32_t operands) {
  // 37.59 detail 5 requires an exact target Typespec for every cast. An
  // unbound source-only recipe cannot provide that relation.
  if (operation == 67)
    return false;
  if (auto descriptor = findVPISourceOperator(operation))
    return operands == descriptor->arity;
  switch (operation) {
  case 33: // vpiConcatOp
    return operands >= 1;
  case 34: // vpiMultiConcatOp
  case 35: // vpiEventOrOp
    return operands >= 2;
  case 39: // vpiPosedgeOp
  case 40: // vpiNegedgeOp
    return operands == 1;
  case 68: // vpiIffOp
    return operands == 2;
  case vpiNullOperation:
    return operands == 0;
  default:
    return false;
  }
}
// IEEE 1800-2023 37.52 and 37.54. These are syntax operators with
// ordered operands, independently of the integral expression operators.
inline constexpr bool vpiTemporalOperatorHasStrength(uint32_t operation) {
  return operation >= 89 && operation <= 93; // nexttime through until_with
}

// IEEE 1800-2023 37.52: the always and eventually property operations. Their
// strength distinguishes s_always and s_eventually.
inline constexpr uint32_t vpiAlwaysOperation = 90;
inline constexpr uint32_t vpiEventuallyOperation = 91;

inline constexpr bool vpiTemporalSequenceOperator(uint32_t operation) {
  return (operation >= 53 && operation <= 61) || // delay/match/repetition
         operation == 79 || operation == 80;   // composite and/or
}
inline constexpr bool validVPITemporalArity(uint32_t operation,
                                            uint32_t operands) {
  switch (operation) {
  case 3:  // vpiNotOp
  case 56: // vpiFirstMatchOp
    return operands == 1;
  case 51: // vpiNonOverlapImplyOp
  case 52: // vpiOverlapImplyOp
  case 55: // vpiIntersectOp
  case 57: // vpiThroughoutOp
  case 58: // vpiWithinOp
  case 68: // vpiIffOp
  case 77: // vpiIfOp
  case 79: // vpiCompAndOp
  case 80: // vpiCompOrOp
  case 83: // vpiAcceptOnOp
  case 84: // vpiRejectOnOp
  case 85: // vpiSyncAcceptOnOp
  case 86: // vpiSyncRejectOnOp
  case 87: // vpiOverlapFollowedByOp
  case 88: // vpiNonOverlapFollowedByOp
  case 92: // vpiUntilOp
  case 93: // vpiUntilWithOp
  case 94: // vpiImpliesOp
    return operands == 2;
  case 53: // vpiUnaryCycleDelayOp
  case 59: // vpiRepeatOp
  case 60: // vpiConsecutiveRepeatOp
  case 61: // vpiGotoRepeatOp
    return operands == 2 || operands == 3;
  case 54: // vpiCycleDelayOp
    return operands == 3 || operands == 4;
  case 78: // vpiIfElseOp
    return operands == 3;
  case vpiAlwaysOperation:
  case vpiEventuallyOperation:
    // 37.52 detail 2 lists the property, then the left and right range. It
    // gives no rule for always p and s_eventually p, which have no range; our
    // reading is that their range operands are omitted.
    return operands == 1 || operands == 3;
  case 89: // vpiNexttimeOp
    return operands == 1 || operands == 2;
  default:
    return false;
  }
}

// Integral expression results include their elaborated context. Declaration
// leaves retain their declared types; context-sensitive child operations must
// already include the propagated context before their arithmetic is evaluated
// (11.6 and 11.8.2). No implicit conversion occurrence is invented.
struct VPIIntegralExpressionShape {
  uint64_t width = 0;
  bool isSigned = false;
  bool fourState = false;
  uint32_t operation = 0; // Zero for declarations and self-determined leaves.
};

// IEEE 1800-2023 11.11. Keep all three source alternatives in order. The
// one-based phase occupies the otherwise-unused value word of this operation.
inline constexpr uint32_t vpiMinTypMaxOperation = 38;
inline constexpr uint32_t vpiMinTypMaxOperand(uint32_t phase) {
  return phase - 1;
}

// IEEE 1800-2023 11.3.1, 11.4.3 and 11.8.2. A real arithmetic result
// retains its authored operand types, including self-determined integers.
inline constexpr unsigned vpiRealArithmeticArity(uint32_t code) {
  switch (code) {
  case 1: // vpiMinusOp
  case 2: // vpiPlusOp
    return 1;
  case 11: // vpiSubOp
  case 12: // vpiDivOp
  case 24: // vpiAddOp
  case 25: // vpiMultOp
  case 43: // vpiPowerOp
    return 2;
  default:
    return 0;
  }
}

inline constexpr bool
validVPIRealArithmetic(uint32_t code, const VPIIntegralExpressionShape *operands,
                       unsigned arity, bool hasRealOperand) {
  if (!hasRealOperand || arity == 0 || arity != vpiRealArithmeticArity(code))
    return false;
  for (unsigned i = 0; i != arity; ++i)
    if (operands[i].width == 0 || operands[i].width > UINT32_MAX)
      return false;
  return true;
}

enum class VPIIntegralOperatorRule {
  Unsupported,
  Unary,
  Binary,
  Left,
  Comparison,
  Reduction,
  Logical,
  Conditional,
  Cast,
  MinTypMax
};

inline constexpr VPIIntegralOperatorRule integralOperatorRule(uint32_t code) {
  using Rule = VPIIntegralOperatorRule;
  switch (code) {
  case 1:
  case 2:
  case 4:
    return Rule::Unary;
  case 11:
  case 12:
  case 13:
  case 24:
  case 25:
  case 28:
  case 29:
  case 30:
  case 31:
    return Rule::Binary;
  case 22:
  case 23:
  case 41:
  case 42:
  case 43:
    return Rule::Left;
  case 14:
  case 15:
  case 16:
  case 17:
  case 18:
  case 19:
  case 20:
  case 21:
  case 69:
  case 70:
    return Rule::Comparison;
  case 3:
  case 5:
  case 6:
  case 7:
  case 8:
  case 9:
  case 10:
    return Rule::Reduction;
  case 26:
  case 27:
  case 50:
    return Rule::Logical;
  case 32:
    return Rule::Conditional;
  case vpiMinTypMaxOperation:
    return Rule::MinTypMax;
  case 67:
    return Rule::Cast;
  default:
    return Rule::Unsupported;
  }
}

inline constexpr bool hasIntegralOperatorContext(uint32_t code) {
  using Rule = VPIIntegralOperatorRule;
  auto rule = integralOperatorRule(code);
  return rule == Rule::Unary || rule == Rule::Binary || rule == Rule::Left ||
         rule == Rule::Conditional;
}

// 11.4.12 and 11.8: concatenations have unsigned results and self-determined
// operands.
// The multiplier is an immutable value proof supplied by the caller; its state
// domain does not contribute to the result. An evaluated zero replication
// has operation 34 and an empty, unsigned result.
inline constexpr bool
validVPIIntegralConcatenation(uint32_t code, VPIIntegralExpressionShape result,
                              const VPIIntegralExpressionShape *operands,
                              uint32_t count, uint64_t repetitions = 1) {
  bool repeated = code == 34;
  if ((code != 33 && !repeated) || count < (repeated ? 2u : 1u) ||
      result.width > UINT32_MAX || result.isSigned ||
      repetitions > UINT32_MAX ||
      (!repeated && repetitions != 1))
    return false;
  uint64_t width = 0;
  bool state = false;
  for (uint32_t index = 0; index != count; ++index) {
    if (!operands[index].width) {
      if ((repeated && index == 0) || operands[index].operation != 34 ||
          operands[index].fourState || operands[index].isSigned)
        return false;
      continue;
    }
    if (operands[index].width > UINT32_MAX)
      return false;
    if (repeated && index == 0)
      continue;
    width += operands[index].width;
    if (width > UINT32_MAX)
      return false;
    state |= operands[index].fourState;
  }
  if (!width)
    return false;
  if (!repetitions)
    return !result.width && !result.fourState;
  return width <= UINT32_MAX / repetitions &&
         width * repetitions == result.width && result.fourState == state;
}

// IEEE 1800-2023 11.11. A timing selection has the type and context of
// its active branch. Inactive branches retain their own representations.
inline constexpr bool validVPIMinTypMaxOperator(
    VPIIntegralExpressionShape result, const VPIIntegralExpressionShape *operands,
    uint32_t count, uint32_t phase, bool realtimeResult = false,
    uint32_t realtimeOperands = 0) {
  uint32_t selected = vpiMinTypMaxOperand(phase);
  if (count != 3 || selected >= count || !result.width ||
      result.width > UINT32_MAX || realtimeResult != bool(realtimeOperands & (1u << selected)))
    return false;
  for (uint32_t index = 0; index != count; ++index)
    if (!operands[index].width || operands[index].width > UINT32_MAX)
      return false;
  auto operand = operands[selected];
  if (realtimeResult)
    return result.width == 64 && !result.isSigned && !result.fourState &&
           operand.width == 64 && !operand.isSigned && !operand.fourState;
  return !hasIntegralOperatorContext(operand.operation) || operand.width >= result.width;
}

inline constexpr bool
validVPIIntegralOperator(uint32_t code, VPIIntegralExpressionShape result,
                         const VPIIntegralExpressionShape *operands,
                         uint32_t count, uint32_t phase = 0) {
  using Rule = VPIIntegralOperatorRule;
  auto rule = integralOperatorRule(code);
  auto descriptor = findVPISourceOperator(code);
  if (rule == Rule::Unsupported || !descriptor || descriptor->arity != count ||
      !result.width || result.width > UINT32_MAX)
    return false;
  bool state = false;
  for (uint32_t index = 0; index != count; ++index) {
    if (!operands[index].width || operands[index].width > UINT32_MAX)
      return false;
    state |= operands[index].fourState;
  }
  if (rule == Rule::MinTypMax)
    return validVPIMinTypMaxOperator(result, operands, count, phase);
  // 6.24.1: casting is assignment into the target type. Context-sensitive
  // arithmetic is evaluated at max(natural width, target width), retaining
  // the operand's signing and state domain until the final conversion.
  // The cast itself is self-determined with respect to its parent.
  if (rule == Rule::Cast)
    return !hasIntegralOperatorContext(operands[0].operation) ||
           operands[0].width >= result.width;
  if (code == 12 || code == 13 || code == 43)
    state = true; // Division by zero and integral negative powers can yield X.
  if (code == 16 || code == 17)
    state = false; // Case equality is always known.
  if (code == 69 || code == 70)
    state = operands[0].fourState; // RHS X/Z positions are wildcards.

  if (!hasIntegralOperatorContext(code)) {
    if (result.width != 1 || result.isSigned || result.fourState != state)
      return false;
  } else if (state && !result.fourState)
    return false;

  uint32_t first = rule == Rule::Conditional ? 1 : 0;
  uint32_t end = rule == Rule::Unary || rule == Rule::Left ? 1 : count;
  if (rule == Rule::Reduction || rule == Rule::Logical)
    return true; // Every operand is self-determined.
  VPIIntegralExpressionShape context = result;
  if (rule == Rule::Comparison) {
    context.width = operands[0].width > operands[1].width ? operands[0].width
                                                          : operands[1].width;
    context.isSigned = operands[0].isSigned && operands[1].isSigned;
    context.fourState = operands[0].fourState || operands[1].fourState;
  }
  for (uint32_t index = first; index != end; ++index) {
    auto operand = operands[index];
    if (operand.width > context.width ||
        (context.isSigned && !operand.isSigned))
      return false;
    if (hasIntegralOperatorContext(operand.operation) &&
        (operand.width != context.width ||
         operand.isSigned != context.isSigned ||
         operand.fourState != context.fourState))
      return false;
  }
  return true;
}
// The public bit-object class follows its declaration, not index constancy.
// This bounded scalar contract excludes wider packed elements and aggregates.
inline constexpr uint32_t vpiScalarBitSelectionKind(uint32_t parent) {
  using Kind = VPIObjectKind;
  switch (static_cast<Kind>(parent)) {
  case Kind::Net:
  case Kind::BitNet:
    return uint32_t(Kind::NetBit);
  case Kind::Reg:
  case Kind::BitVar:
    return uint32_t(Kind::RegBit);
  case Kind::Parameter:
  case Kind::SpecParam:
    return uint32_t(Kind::BitSelect);
  default:
    return 0;
  }
}
inline constexpr bool isVPIBitSelection(uint32_t kind) {
  return kind == uint32_t(VPIObjectKind::NetBit) ||
         kind == uint32_t(VPIObjectKind::RegBit) ||
         kind == uint32_t(VPIObjectKind::BitSelect);
}

/// Typed expression nodes with a nonzero code in a data variable kind are
/// member occurrences. Their compact code is the one-based field ordinal.
inline constexpr bool isVPIExpressionMember(uint32_t kind, uint32_t code) {
  return code && vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                                     kind);
}
} // namespace talos::reflection

#endif // TALOS_REFLECTION_VPIOBJECTMODEL_H
