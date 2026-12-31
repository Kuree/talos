//===- LowerUnitOperators.cpp - Lower expression operators ------------===//

#include "LowerUnit.h"
#include "talos/Dialect/Simulation/SimulationArrayCompare.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Math/IR/Math.h"

#include "llvm/ADT/ScopeExit.h"

#include <functional>
#include <optional>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

FailureOr<Value> UnitLowering::incrementOrDecrement(
    Value oldValue, Type destinationType, bool increment, bool isSigned,
    Location location) {
  if (isa<FloatType>(oldValue.getType())) {
    Value one = arith::ConstantOp::create(
        builder, location, oldValue.getType(),
        builder.getFloatAttr(oldValue.getType(), 1.0));
    Value newValue =
        increment
            ? Value(arith::AddFOp::create(builder, location, oldValue, one))
            : Value(arith::SubFOp::create(builder, location, oldValue, one));
    return newValue;
  }
  FailureOr<Value> oldScalar = toPackedScalar(oldValue, location);
  if (failed(oldScalar))
    return failure();
  Value one;
  Value newScalar;
  if (auto logic = dyn_cast<sim::LogicType>((*oldScalar).getType())) {
    auto planeType =
        IntegerType::get(function.getContext(), logic.getWidth());
    one = sim::SimLogicConstantOp::create(
        builder, location, logic, builder.getIntegerAttr(planeType, 1),
        builder.getIntegerAttr(planeType, 0));
    newScalar = sim::SimLogicBinaryOp::create(
        builder, location, logic,
        increment ? sim::BinaryKind::Add : sim::BinaryKind::Sub, *oldScalar,
        one);
  } else {
    auto integer = cast<IntegerType>((*oldScalar).getType());
    one = arith::ConstantOp::create(builder, location, integer,
                                    builder.getIntegerAttr(integer, 1));
    newScalar =
        increment
            ? Value(arith::AddIOp::create(builder, location, *oldScalar, one))
            : Value(
                  arith::SubIOp::create(builder, location, *oldScalar, one));
  }
  return convert(newScalar, destinationType, isSigned, location);
}

FailureOr<Value> UnitLowering::lowerUnary(semantic::SVUnaryExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 1) {
    unsupported(op) << " (unary arity)";
    return failure();
  }
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();

  semantic::SVUnaryOperator kind = op.getOperatorKind();
  bool increment = kind == semantic::SVUnaryOperator::Preincrement ||
                   kind == semantic::SVUnaryOperator::Postincrement;
  bool decrement = kind == semantic::SVUnaryOperator::Predecrement ||
                   kind == semantic::SVUnaryOperator::Postdecrement;
  if (increment || decrement) {
    // IEEE 1800-2017 11.4.2 defines increment and decrement as a read of the
    // variable followed by a blocking assignment back to it, so the operand is
    // reached the way a compound assignment (11.4.1) reaches its destination.
    // A capture also covers the destinations that have no interior reference
    // of their own -- a queue element's member, part of a class property --
    // which a plain lvalue reference cannot name.
    Value oldValue;
    FailureOr<CapturedLValue> destination =
        captureUpdateTarget(op, children.front(), oldValue, location);
    if (failed(destination))
      return failure();
    Type destinationType = destination->type;
    bool isSigned = !isa<FloatType>(oldValue.getType()) &&
                    isSignedNode(children.front());
    FailureOr<Value> newValue = incrementOrDecrement(
        oldValue, destinationType, increment, isSigned, location);
    if (failed(newValue))
      return failure();
    if (!projectingActual &&
        failed(writeCapturedLValue(*destination, *newValue, false, false,
                                   location)))
      return failure();
    bool post = kind == semantic::SVUnaryOperator::Postincrement ||
                kind == semantic::SVUnaryOperator::Postdecrement;
    return convert(post ? oldValue : *newValue, *resultType, isSigned,
                   location);
  }

  FailureOr<Value> input = lowerExpression(children.front());
  if (failed(input))
    return failure();
  if (isa<FloatType>((*input).getType())) {
    Value value;
    if (kind == semantic::SVUnaryOperator::Plus) {
      value = *input;
    } else if (kind == semantic::SVUnaryOperator::Minus) {
      value = arith::NegFOp::create(builder, location, *input);
    } else if (kind == semantic::SVUnaryOperator::LogicalNot) {
      FailureOr<Value> truth = truthValue(*input, location);
      if (failed(truth))
        return failure();
      value = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    } else {
      emitError(location)
          << "floating-point operand does not support this unary operator";
      return failure();
    }
    return convert(value, *resultType, false, location);
  }
  if (kind == semantic::SVUnaryOperator::LogicalNot &&
      isa<sim::ChandleType, sim::ProcessType, sim::ClassHandleType,
          sim::CovergroupHandleType, sim::EventType, sim::VirtualInterfaceType,
          sim::SemaphoreType, sim::MailboxType>((*input).getType())) {
    // A handle has no packed value to reduce; IEEE 1800-2017 12.4's reading of
    // a condition against zero becomes a comparison with null.
    FailureOr<Value> truth = truthValue(*input, location);
    if (failed(truth))
      return failure();
    Value value = arith::XOrIOp::create(
        builder, location, *truth,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    return convert(value, *resultType, false, location);
  }
  FailureOr<Value> scalarInput = toPackedScalar(*input, location);
  if (failed(scalarInput))
    return failure();
  input = *scalarInput;
  bool reduction = kind >= semantic::SVUnaryOperator::BitwiseAnd &&
                   kind <= semantic::SVUnaryOperator::BitwiseXnor;
  if (reduction) {
    sim::ReductionKind reductionKind;
    switch (kind) {
    case semantic::SVUnaryOperator::BitwiseAnd:
      reductionKind = sim::ReductionKind::And;
      break;
    case semantic::SVUnaryOperator::BitwiseOr:
      reductionKind = sim::ReductionKind::Or;
      break;
    case semantic::SVUnaryOperator::BitwiseXor:
      reductionKind = sim::ReductionKind::Xor;
      break;
    case semantic::SVUnaryOperator::BitwiseNand:
      reductionKind = sim::ReductionKind::Nand;
      break;
    case semantic::SVUnaryOperator::BitwiseNor:
      reductionKind = sim::ReductionKind::Nor;
      break;
    case semantic::SVUnaryOperator::BitwiseXnor:
      reductionKind = sim::ReductionKind::Xnor;
      break;
    default:
      llvm_unreachable("not a reduction operator");
    }
    if (isa<sim::LogicType>((*input).getType())) {
      Value value = sim::SimLogicReductionOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          reductionKind, *input);
      return convert(value, *resultType, false, location);
    }

    auto integer = cast<IntegerType>((*input).getType());
    Value reduced;
    bool invert = reductionKind == sim::ReductionKind::Nand ||
                  reductionKind == sim::ReductionKind::Nor ||
                  reductionKind == sim::ReductionKind::Xnor;
    if (reductionKind == sim::ReductionKind::And ||
        reductionKind == sim::ReductionKind::Nand) {
      Value ones = arith::ConstantOp::create(
          builder, location, integer,
          builder.getIntegerAttr(integer,
                                 APInt::getAllOnes(integer.getWidth())));
      reduced = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::eq, *input, ones);
    } else if (reductionKind == sim::ReductionKind::Or ||
               reductionKind == sim::ReductionKind::Nor) {
      Value zero = arith::ConstantOp::create(
          builder, location, integer, builder.getIntegerAttr(integer, 0));
      reduced = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::ne, *input, zero);
    } else {
      Value folded = *input;
      for (uint64_t shift = 1; shift < integer.getWidth(); shift <<= 1) {
        Value amount = arith::ConstantOp::create(
            builder, location, integer, builder.getIntegerAttr(integer, shift));
        Value shifted =
            arith::ShRUIOp::create(builder, location, folded, amount);
        folded = arith::XOrIOp::create(builder, location, folded, shifted);
      }
      reduced = integer.getWidth() == 1
                    ? folded
                    : Value(arith::TruncIOp::create(
                          builder, location, builder.getI1Type(), folded));
    }
    if (invert) {
      Value one = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      reduced = arith::XOrIOp::create(builder, location, reduced, one);
    }
    return convert(reduced, *resultType, false, location);
  }

  if (isa<sim::LogicType>((*input).getType())) {
    sim::UnaryKind normalized;
    switch (kind) {
    case semantic::SVUnaryOperator::Plus:
      normalized = sim::UnaryKind::Plus;
      break;
    case semantic::SVUnaryOperator::Minus:
      normalized = sim::UnaryKind::Negate;
      break;
    case semantic::SVUnaryOperator::BitwiseNot:
      normalized = sim::UnaryKind::BitNot;
      break;
    case semantic::SVUnaryOperator::LogicalNot:
      normalized = sim::UnaryKind::LogicalNot;
      break;
    default:
      unsupported(op) << " (unary operator)";
      return failure();
    }
    Type unaryResult = normalized == sim::UnaryKind::LogicalNot
                           ? sim::getPackedScalarType(*resultType)
                           : (*input).getType();
    // Slang declares the two value-returning global sampled functions as
    // `bit`, while their frozen argument type preserves the required X/Z
    // plane. Keep only that imported mismatch on a four-state unary result;
    // ordinary context-determined logical negation retains its old shape.
    if (normalized == sim::UnaryKind::LogicalNot) {
      if (auto sampledCall =
              dyn_cast<semantic::SVCallExpressionOp>(children.front());
          sampledCall && (sampledCall.getCalleeName() == "$past_gclk" ||
                          sampledCall.getCalleeName() == "$future_gclk"))
        unaryResult = sim::LogicType::get(function.getContext(), 1);
    }
    if (!unaryResult)
      return failure();
    Value value = sim::SimLogicUnaryOp::create(builder, location, unaryResult,
                                               normalized, *input)
                      .getResult();
    return convert(value, *resultType, false, location);
  }

  Value value;
  switch (kind) {
  case semantic::SVUnaryOperator::Plus:
    value = *input;
    break;
  case semantic::SVUnaryOperator::Minus:
    value = arith::SubIOp::create(
        builder, location,
        arith::ConstantOp::create(
            builder, location, (*input).getType(),
            builder.getIntegerAttr((*input).getType(), 0)),
        *input);
    break;
  case semantic::SVUnaryOperator::BitwiseNot: {
    auto integerType = cast<IntegerType>((*input).getType());
    value = arith::XOrIOp::create(
        builder, location, *input,
        arith::ConstantOp::create(
            builder, location, integerType,
            builder.getIntegerAttr(integerType,
                                   APInt::getAllOnes(integerType.getWidth()))));
    break;
  }
  case semantic::SVUnaryOperator::LogicalNot: {
    FailureOr<Value> truth = truthValue(*input, location);
    if (failed(truth))
      return failure();
    value = arith::XOrIOp::create(
        builder, location, *truth,
        arith::ConstantOp::create(builder, location, builder.getIntegerType(1),
                                  builder.getBoolAttr(true)));
    break;
  }
  default:
    unsupported(op) << " (integer unary operator)";
    return failure();
  }
  return convert(value, *resultType, false, location);
}

/// The element type of a dynamic-array or queue type, or a null type for any
/// other type.
static Type sequentialElementType(Type type) {
  if (auto dynamicArray = dyn_cast<sim::DynamicArrayType>(type))
    return dynamicArray.getElementType();
  if (auto queue = dyn_cast<sim::QueueType>(type))
    return queue.getElementType();
  return {};
}

FailureOr<Value> UnitLowering::lowerBinary(semantic::SVBinaryExpressionOp op) {
  using Binary = semantic::SVBinaryOperator;
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (binary arity)";
    return failure();
  }
  Binary kind = op.getOperatorKind();
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();

  // IEEE 1800-2017 6.23: a type reference shall only be compared with another
  // type reference, and two of them are equal exactly when the types they
  // refer to match (6.22.1). The reference carries no run-time value, so the
  // comparison of the identities the importer assigned is the whole result.
  if (llvm::any_of(children, [](Operation *child) {
        return isa<semantic::SVTypeReferenceExpressionOp>(child);
      })) {
    bool equality = kind == Binary::Equality || kind == Binary::CaseEquality;
    bool inequality =
        kind == Binary::Inequality || kind == Binary::CaseInequality;
    std::optional<int64_t> left = getTypeReferenceIdentity(children[0]);
    std::optional<int64_t> right = getTypeReferenceIdentity(children[1]);
    if ((!equality && !inequality) || !left || !right) {
      unsupported(op) << " (type reference comparison)";
      return failure();
    }
    bool matching = *left == *right;
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(),
        builder.getBoolAttr(equality ? matching : !matching));
    return convert(result, *resultType, false, location);
  }

  // Comparing an interface-local class handle reached through a virtual
  // interface (e.g. `w.obj == null` or `w.obj == w.obj2`) compares the
  // resolved object identities without escaping the per-instance class type
  // (IEEE 1800-2023 8.4, 25.9).
  if (kind == Binary::Equality || kind == Binary::Inequality ||
      kind == Binary::CaseEquality || kind == Binary::CaseInequality) {
    auto isClassHandleOperand = [&](Operation *operand) {
      FailureOr<Type> type = queryNormalizedSemanticType(operand);
      return succeeded(type) && isa<sim::ClassHandleType>(*type);
    };
    auto path = [&](Operation *operand) -> std::optional<InterfaceObject> {
      return isClassHandleOperand(operand)
                 ? matchVirtualInterfaceObject(operand)
                 : std::nullopt;
    };
    auto left = path(children[0]), right = path(children[1]);
    if (left || right) {
      auto lowerObjectID = [&](Operation *operand,
                               const std::optional<InterfaceObject> &object)
          -> FailureOr<Value> {
        if (isa<semantic::SVNullLiteralOp>(operand))
          return Value(arith::ConstantIntOp::create(builder, location, 0, 64));
        auto identity = [&](Value handle) -> FailureOr<Value> {
          if (getReferenceElementType(handle)) {
            auto value = loadReference(handle, location);
            if (failed(value))
              return failure();
            handle = *value;
          }
          if (!isa<sim::ClassHandleType>(handle.getType()))
            return failure();
          return Value(sim::SimClassIdOp::create(builder, location, handle));
        };
        if (object)
          return projectInterfaceObject(*object, builder.getI64Type(), false,
                                        identity);
        auto value = lowerExpression(operand);
        return succeeded(value) ? identity(*value)
                                : FailureOr<Value>(failure());
      };
      FailureOr<Value> lhsID = lowerObjectID(children[0], left);
      if (failed(lhsID))
        return failure();
      FailureOr<Value> rhsID = lowerObjectID(children[1], right);
      if (failed(rhsID))
        return failure();
      bool equalOp = kind == Binary::Equality || kind == Binary::CaseEquality;
      Value cmp = arith::CmpIOp::create(
          builder, location,
          equalOp ? arith::CmpIPredicate::eq : arith::CmpIPredicate::ne, *lhsID,
          *rhsID);
      return convert(cmp, *resultType, false, location);
    }
  }

  // IEEE 1800-2017 11.4.7: `a <-> b` is `(a -> b) && (b -> a)`, and each of
  // its two operands is evaluated exactly once, so neither side is skipped.
  if (kind == Binary::LogicalEquivalence) {
    Type predicateType = sim::LogicType::get(function.getContext(), 1);
    FailureOr<Value> lhs = lowerExpression(children[0]);
    if (failed(lhs))
      return failure();
    FailureOr<Value> lhsPredicate =
        conditionalPredicate(*lhs, getSemanticLocation(children[0]));
    if (failed(lhsPredicate))
      return failure();
    FailureOr<Value> rhs = lowerExpression(children[1]);
    if (failed(rhs))
      return failure();
    FailureOr<Value> rhsPredicate =
        conditionalPredicate(*rhs, getSemanticLocation(children[1]));
    if (failed(rhsPredicate))
      return failure();
    auto negate = [&](Value predicate) {
      return sim::SimLogicUnaryOp::create(builder, location, predicateType,
                                          sim::UnaryKind::LogicalNot, predicate)
          .getResult();
    };
    auto implies = [&](Value antecedent, Value consequent) {
      return sim::SimLogicLogicalOp::create(builder, location, predicateType,
                                            sim::LogicalKind::Or,
                                            negate(antecedent), consequent)
          .getResult();
    };
    Value logical = sim::SimLogicLogicalOp::create(
        builder, location, predicateType, sim::LogicalKind::And,
        implies(*lhsPredicate, *rhsPredicate),
        implies(*rhsPredicate, *lhsPredicate));
    return convert(logical, *resultType, false, location);
  }

  // Logical conjunction, disjunction, and implication only evaluate their
  // right operand when the left operand does not determine the result.  Keep
  // the four-state predicate for the eventual logical operation, but branch on
  // an ordinary i1 that recognizes only the controlling known value.
  // IEEE 1800-2017 11.4.7: `a -> b` is logically equivalent to `!a || b`, so
  // it is the disjunction of a negated left operand, short-circuited by 11.3.5
  // exactly as `||` is.
  if (kind == Binary::LogicalAnd || kind == Binary::LogicalOr ||
      kind == Binary::LogicalImplication) {
    bool disjunction = kind != Binary::LogicalAnd;
    FailureOr<Value> lhs = lowerExpression(children[0]);
    if (failed(lhs))
      return failure();
    FailureOr<Value> lhsPredicate =
        conditionalPredicate(*lhs, getSemanticLocation(children[0]));
    if (failed(lhsPredicate))
      return failure();

    Type predicateType = sim::LogicType::get(function.getContext(), 1);
    if (kind == Binary::LogicalImplication)
      lhsPredicate = sim::SimLogicUnaryOp::create(
                         builder, location, predicateType,
                         sim::UnaryKind::LogicalNot, *lhsPredicate)
                         .getResult();
    Value controlling;
    if (!disjunction) {
      Value falsePredicate = sim::SimLogicConstantOp::create(
          builder, location, predicateType,
          builder.getIntegerAttr(builder.getI1Type(), 0),
          builder.getIntegerAttr(builder.getI1Type(), 0));
      controlling = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          *lhsPredicate, falsePredicate);
    } else {
      controlling = sim::SimLogicIsTrueOp::create(
          builder, location, builder.getI1Type(), *lhsPredicate);
    }

    Value controllingPredicate = sim::SimLogicConstantOp::create(
        builder, location, predicateType,
        builder.getIntegerAttr(builder.getI1Type(), disjunction),
        builder.getIntegerAttr(builder.getI1Type(), 0));
    FailureOr<Value> controllingResult =
        convert(controllingPredicate, *resultType, false, location);
    if (failed(controllingResult))
      return failure();

    Block *rhsBlock = addBlock();
    Block *mergeBlock = addBlock();
    mergeBlock->addArgument(*resultType, location);
    cf::CondBranchOp::create(builder, location, controlling, mergeBlock,
                             ValueRange{*controllingResult}, rhsBlock,
                             ValueRange{});

    setCurrent(rhsBlock);
    FailureOr<Value> rhs = lowerExpression(children[1]);
    if (failed(rhs))
      return failure();
    FailureOr<Value> rhsPredicate =
        conditionalPredicate(*rhs, getSemanticLocation(children[1]));
    if (failed(rhsPredicate))
      return failure();
    Value logical = sim::SimLogicLogicalOp::create(
        builder, location, predicateType,
        disjunction ? sim::LogicalKind::Or : sim::LogicalKind::And,
        *lhsPredicate, *rhsPredicate);
    FailureOr<Value> rhsResult = convert(logical, *resultType, false, location);
    if (failed(rhsResult))
      return failure();
    cf::BranchOp::create(builder, location, mergeBlock, ValueRange{*rhsResult});

    setCurrent(mergeBlock);
    return mergeBlock->getArgument(0);
  }

  FailureOr<Value> lhs = failure();
  FailureOr<Value> rhs = failure();
  if (isa<semantic::SVNullLiteralOp>(children[0])) {
    rhs = lowerExpression(children[1]);
    if (succeeded(rhs)) {
      if (isa<sim::ProcessType>((*rhs).getType()))
        lhs = sim::SimProcessNullOp::create(builder, location).getResult();
      else if (isa<sim::ClassHandleType>((*rhs).getType()))
        lhs = sim::SimClassNullOp::create(builder, location, (*rhs).getType())
                  .getResult();
      else if (isa<sim::CovergroupHandleType>((*rhs).getType()))
        lhs = sim::SimCovergroupNullOp::create(builder, location,
                                               (*rhs).getType())
                  .getResult();
      else if (isa<sim::EventType>((*rhs).getType()))
        lhs = sim::SimEventNullOp::create(builder, location, (*rhs).getType())
                  .getResult();
      else if (isa<sim::VirtualInterfaceType>((*rhs).getType()))
        lhs = sim::SimVirtualInterfaceNullOp::create(builder, location,
                                                     (*rhs).getType())
                  .getResult();
      else if (isa<sim::ChandleType>((*rhs).getType()))
        lhs = sim::SimChandleNullOp::create(builder, location).getResult();
      else if (isa<sim::SemaphoreType, sim::MailboxType>((*rhs).getType()))
        lhs = sim::SimManagedNullOp::create(builder, location, (*rhs).getType())
                  .getResult();
    }
  } else if (isa<semantic::SVNullLiteralOp>(children[1])) {
    lhs = lowerExpression(children[0]);
    if (succeeded(lhs)) {
      if (isa<sim::ProcessType>((*lhs).getType()))
        rhs = sim::SimProcessNullOp::create(builder, location).getResult();
      else if (isa<sim::ClassHandleType>((*lhs).getType()))
        rhs = sim::SimClassNullOp::create(builder, location, (*lhs).getType())
                  .getResult();
      else if (isa<sim::CovergroupHandleType>((*lhs).getType()))
        rhs = sim::SimCovergroupNullOp::create(builder, location,
                                               (*lhs).getType())
                  .getResult();
      else if (isa<sim::EventType>((*lhs).getType()))
        rhs = sim::SimEventNullOp::create(builder, location, (*lhs).getType())
                  .getResult();
      else if (isa<sim::VirtualInterfaceType>((*lhs).getType()))
        rhs = sim::SimVirtualInterfaceNullOp::create(builder, location,
                                                     (*lhs).getType())
                  .getResult();
      else if (isa<sim::ChandleType>((*lhs).getType()))
        rhs = sim::SimChandleNullOp::create(builder, location).getResult();
      else if (isa<sim::SemaphoreType, sim::MailboxType>((*lhs).getType()))
        rhs = sim::SimManagedNullOp::create(builder, location, (*lhs).getType())
                  .getResult();
    }
  } else {
    lhs = lowerContextDeterminedExpression(children[0]);
    rhs = lowerContextDeterminedExpression(children[1]);
  }
  if (failed(lhs) || failed(rhs))
    return failure();
  if (isa<sim::StringType>((*lhs).getType()) ||
      isa<sim::StringType>((*rhs).getType())) {
    Type stringType = sim::StringType::get(function.getContext());
    FailureOr<Value> left =
        convert(*lhs, stringType, isSignedNode(children[0]), location);
    FailureOr<Value> right =
        convert(*rhs, stringType, isSignedNode(children[1]), location);
    if (failed(left) || failed(right))
      return failure();
    if (kind == Binary::Add) {
      Value joined = sim::SimStringConcatOp::create(
          builder, location, stringType, ValueRange{*left, *right});
      return convert(joined, *resultType, false, location);
    }
    std::optional<arith::CmpIPredicate> predicate;
    switch (kind) {
    case Binary::Equality:
    case Binary::CaseEquality:
      predicate = arith::CmpIPredicate::eq;
      break;
    case Binary::Inequality:
    case Binary::CaseInequality:
      predicate = arith::CmpIPredicate::ne;
      break;
    case Binary::GreaterThanEqual:
      predicate = arith::CmpIPredicate::sge;
      break;
    case Binary::GreaterThan:
      predicate = arith::CmpIPredicate::sgt;
      break;
    case Binary::LessThanEqual:
      predicate = arith::CmpIPredicate::sle;
      break;
    case Binary::LessThan:
      predicate = arith::CmpIPredicate::slt;
      break;
    default:
      unsupported(op) << " (string operator)";
      return failure();
    }
    Value compared = sim::SimStringCompareOp::create(
        builder, location, builder.getI32Type(), *left, *right,
        builder.getBoolAttr(false));
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI32Type(), builder.getI32IntegerAttr(0));
    Value result =
        arith::CmpIOp::create(builder, location, *predicate, compared, zero);
    return convert(result, *resultType, false, location);
  }
  if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
          (*lhs).getType()) ||
      isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
          (*rhs).getType())) {
    // IEEE 1800-2017 11.4.5 compares operands bit for bit, and 6.22.2(c) makes
    // packed arrays and built-in integral types equivalent when they hold the
    // same number of bits in the same domain with the same signedness. `int`
    // and `bit signed [31:0]` are equivalent by that rule, so two queues over
    // them compare even though the normalized element types are spelled
    // differently.
    bool sameContainerKind = (isa<sim::QueueType>((*lhs).getType()) &&
                              isa<sim::QueueType>((*rhs).getType())) ||
                             (isa<sim::DynamicArrayType>((*lhs).getType()) &&
                              isa<sim::DynamicArrayType>((*rhs).getType()));
    if (((*lhs).getType() != (*rhs).getType() && !sameContainerKind) ||
        (kind != Binary::Equality && kind != Binary::Inequality &&
         kind != Binary::CaseEquality && kind != Binary::CaseInequality)) {
      unsupported(op) << " (sequential-container operator)";
      return failure();
    }
    bool caseEquality =
        kind == Binary::CaseEquality || kind == Binary::CaseInequality;
    FailureOr<Value> equal =
        caseEquality
            ? conditionalEqual(*lhs, *rhs, (*lhs).getType(), location, true)
            : logicalEqual(*lhs, *rhs, (*lhs).getType(), location);
    if (failed(equal))
      return failure();
    Value result = *equal;
    if (kind == Binary::Inequality || kind == Binary::CaseInequality) {
      if (caseEquality)
        result = arith::XOrIOp::create(
            builder, location, result,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
      else
        result =
            sim::SimLogicUnaryOp::create(builder, location, result.getType(),
                                         sim::UnaryKind::LogicalNot, result);
    }
    return convert(result, *resultType, false, location);
  }
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType,
          sim::UnpackedUnionType>((*lhs).getType()) ||
      isa<sim::UnpackedArrayType, sim::UnpackedStructType,
          sim::UnpackedUnionType>((*rhs).getType())) {
    if (kind != Binary::Equality && kind != Binary::Inequality &&
        kind != Binary::CaseEquality && kind != Binary::CaseInequality) {
      unsupported(op) << " (unpacked-aggregate operator)";
      return failure();
    }
    Value right = *rhs;
    if ((*lhs).getType() != right.getType()) {
      auto leftArray = dyn_cast<sim::UnpackedArrayType>((*lhs).getType());
      auto rightArray = dyn_cast<sim::UnpackedArrayType>(right.getType());
      if (!leftArray || !rightArray ||
          sim::getAggregateNumElements(leftArray) !=
              sim::getAggregateNumElements(rightArray)) {
        unsupported(op) << " (unpacked-aggregate operator)";
        return failure();
      }
      // Vector array comparison and the fallback loop both compare in
      // declaration order, so compatible plain-integral arrays or matching
      // element types above the inline threshold need no conversion.
      if (!sim::getArrayCompareLayout(leftArray, rightArray) &&
          (leftArray.getElementType() != rightArray.getElementType() ||
           comparesInline(leftArray))) {
        FailureOr<Value> converted =
            convert(right, leftArray, isSignedNode(children[1]), location,
                    isSignedNode(children[0]));
        if (failed(converted))
          return failure();
        right = *converted;
      }
    }
    bool caseEquality =
        kind == Binary::CaseEquality || kind == Binary::CaseInequality;
    FailureOr<Value> equal =
        caseEquality
            ? conditionalEqual(*lhs, right, (*lhs).getType(), location, true)
            : logicalEqual(*lhs, right, (*lhs).getType(), location);
    if (failed(equal))
      return failure();
    Value result = *equal;
    if (kind == Binary::Inequality || kind == Binary::CaseInequality) {
      if (caseEquality)
        result = arith::XOrIOp::create(
            builder, location, result,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
      else
        result =
            sim::SimLogicUnaryOp::create(builder, location, result.getType(),
                                         sim::UnaryKind::LogicalNot, result);
    }
    return convert(result, *resultType, false, location);
  }
  // Handle values have no x/z representation, so wildcard equality has the
  // same identity semantics as logical and case equality. Keep this test on
  // the handle-only path; ordinary scalar operators remain unchanged.
  auto handleEquality = [&] {
    return kind == Binary::Equality || kind == Binary::CaseEquality ||
           kind == Binary::WildcardEquality;
  };
  auto handleInequality = [&] {
    return kind == Binary::Inequality || kind == Binary::CaseInequality ||
           kind == Binary::WildcardInequality;
  };
  if (isa<sim::CovergroupHandleType>((*lhs).getType()) ||
      isa<sim::CovergroupHandleType>((*rhs).getType())) {
    if (!isa<sim::CovergroupHandleType>((*lhs).getType()) ||
        !isa<sim::CovergroupHandleType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (covergroup-handle operator)";
      return failure();
    }
    Value equal =
        sim::SimCovergroupEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::ClassHandleType>((*lhs).getType()) ||
      isa<sim::ClassHandleType>((*rhs).getType())) {
    if (!isa<sim::ClassHandleType>((*lhs).getType()) ||
        !isa<sim::ClassHandleType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (class-handle operator)";
      return failure();
    }
    Value lhsID =
        sim::SimClassIdOp::create(builder, location, *lhs).getResult();
    Value rhsID =
        sim::SimClassIdOp::create(builder, location, *rhs).getResult();
    arith::CmpIPredicate predicate =
        handleEquality() ? arith::CmpIPredicate::eq : arith::CmpIPredicate::ne;
    Value compared =
        arith::CmpIOp::create(builder, location, predicate, lhsID, rhsID);
    return convert(compared, *resultType, false, location);
  }
  if (isa<sim::ChandleType>((*lhs).getType()) ||
      isa<sim::ChandleType>((*rhs).getType())) {
    if (!isa<sim::ChandleType>((*lhs).getType()) ||
        !isa<sim::ChandleType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (chandle operator)";
      return failure();
    }
    Value equal = sim::SimChandleEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::VirtualInterfaceType>((*lhs).getType()) ||
      isa<sim::VirtualInterfaceType>((*rhs).getType())) {
    if (!isa<sim::VirtualInterfaceType>((*lhs).getType()) ||
        !isa<sim::VirtualInterfaceType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (virtual-interface operator)";
      return failure();
    }
    auto lhsType = cast<sim::VirtualInterfaceType>((*lhs).getType());
    auto rhsType = cast<sim::VirtualInterfaceType>((*rhs).getType());
    if (lhsType.getInterfaceName() != rhsType.getInterfaceName()) {
      emitError(location)
          << "cannot compare different virtual-interface specializations";
      return failure();
    }
    Value equal =
        sim::SimVirtualInterfaceEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::SemaphoreType>((*lhs).getType()) ||
      isa<sim::SemaphoreType>((*rhs).getType())) {
    if (!isa<sim::SemaphoreType>((*lhs).getType()) ||
        !isa<sim::SemaphoreType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (semaphore-handle operator)";
      return failure();
    }
    Value equal =
        sim::SimSemaphoreEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::MailboxType>((*lhs).getType()) ||
      isa<sim::MailboxType>((*rhs).getType())) {
    if (!isa<sim::MailboxType>((*lhs).getType()) ||
        !isa<sim::MailboxType>((*rhs).getType()) ||
        (*lhs).getType() != (*rhs).getType() ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (mailbox-handle operator)";
      return failure();
    }
    Value equal = sim::SimMailboxEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::ProcessType>((*lhs).getType()) ||
      isa<sim::ProcessType>((*rhs).getType())) {
    if (!isa<sim::ProcessType>((*lhs).getType()) ||
        !isa<sim::ProcessType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (process-handle operator)";
      return failure();
    }
    Value equal = sim::SimProcessEqualOp::create(builder, location, *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<sim::EventType>((*lhs).getType()) ||
      isa<sim::EventType>((*rhs).getType())) {
    if (!isa<sim::EventType>((*lhs).getType()) ||
        !isa<sim::EventType>((*rhs).getType()) ||
        (!handleEquality() && !handleInequality())) {
      unsupported(op) << " (event-handle operator)";
      return failure();
    }
    Value equal = sim::SimEventEqualOp::create(builder, location,
                                               builder.getI1Type(), *lhs, *rhs);
    if (handleInequality())
      equal = arith::XOrIOp::create(
          builder, location, equal,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
    return convert(equal, *resultType, false, location);
  }
  if (isa<FloatType>((*lhs).getType()) || isa<FloatType>((*rhs).getType())) {
    Type arithmeticType = (*lhs).getType().isF64() || (*rhs).getType().isF64()
                              ? Type(builder.getF64Type())
                              : Type(builder.getF32Type());
    if ((*lhs).getType() != arithmeticType) {
      lhs = convert(*lhs, arithmeticType, isSignedNode(children[0]), location);
      if (failed(lhs))
        return failure();
    }
    if ((*rhs).getType() != arithmeticType) {
      rhs = convert(*rhs, arithmeticType, isSignedNode(children[1]), location);
      if (failed(rhs))
        return failure();
    }
    std::optional<arith::CmpFPredicate> predicate;
    switch (kind) {
    case Binary::Equality:
    case Binary::CaseEquality:
      predicate = arith::CmpFPredicate::OEQ;
      break;
    case Binary::Inequality:
    case Binary::CaseInequality:
      predicate = arith::CmpFPredicate::UNE;
      break;
    case Binary::GreaterThanEqual:
      predicate = arith::CmpFPredicate::OGE;
      break;
    case Binary::GreaterThan:
      predicate = arith::CmpFPredicate::OGT;
      break;
    case Binary::LessThanEqual:
      predicate = arith::CmpFPredicate::OLE;
      break;
    case Binary::LessThan:
      predicate = arith::CmpFPredicate::OLT;
      break;
    default:
      break;
    }
    if (predicate) {
      Value compared =
          arith::CmpFOp::create(builder, location, *predicate, *lhs, *rhs);
      return convert(compared, *resultType, false, location);
    }
    Value value;
    switch (kind) {
    case Binary::Add:
      value = arith::AddFOp::create(builder, location, *lhs, *rhs);
      break;
    case Binary::Subtract:
      value = arith::SubFOp::create(builder, location, *lhs, *rhs);
      break;
    case Binary::Multiply:
      value = arith::MulFOp::create(builder, location, *lhs, *rhs);
      break;
    case Binary::Divide:
      value = arith::DivFOp::create(builder, location, *lhs, *rhs);
      break;
    case Binary::Power:
      value =
          math::PowFOp::create(builder, location, arithmeticType, *lhs, *rhs)
              .getResult();
      break;
    default:
      emitError(location)
          << "floating-point operand does not support this binary operator";
      return failure();
    }
    return convert(value, *resultType, false, location);
  }
  FailureOr<Value> scalarLhs = toPackedScalar(*lhs, location);
  FailureOr<Value> scalarRhs = toPackedScalar(*rhs, location);
  Type scalarResultType = sim::getPackedScalarType(*resultType);
  if (failed(scalarLhs) || failed(scalarRhs) || !scalarResultType)
    return failure();
  lhs = *scalarLhs;
  rhs = *scalarRhs;
  bool signedOp = isSignedNode(children.front());

  // Integral power always produces a four-state result. Normalize its base to
  // that result plane even when the source operand was two-state so the
  // expansion below also serves generated constraint checkers.
  if (kind == Binary::Power && !isa<sim::LogicType>((*lhs).getType())) {
    auto width = sim::getPackedWidth(scalarResultType);
    if (!width)
      return failure();
    lhs = convert(*lhs, sim::LogicType::get(function.getContext(), *width),
                  signedOp, location);
    if (failed(lhs))
      return failure();
  }

  if (isa<sim::LogicType>((*lhs).getType())) {
    std::optional<sim::CompareKind> compare;
    switch (kind) {
    case Binary::Equality:
      compare = sim::CompareKind::Eq;
      break;
    case Binary::Inequality:
      compare = sim::CompareKind::Ne;
      break;
    case Binary::CaseEquality:
      compare = sim::CompareKind::CaseEq;
      // Expanded constraint cases retain their 12.5.1 comparison semantics
      // while safe captures inspect the original symbols before plane
      // normalization. This also applies beneath a symbol-consuming parent.
      if (auto condition =
              sim::get<sim::metadata::RandomFunctionCaseCondition>(op)) {
        auto kind = static_cast<semantic::SVCaseCondition>(condition.getInt());
        if (kind == semantic::SVCaseCondition::WildcardXOrZ)
          compare = sim::CompareKind::CaseXZEq;
        else if (kind == semantic::SVCaseCondition::WildcardJustZ)
          compare = sim::CompareKind::CaseZEq;
      }
      break;
    case Binary::CaseInequality:
      compare = sim::CompareKind::CaseNe;
      break;
    case Binary::WildcardEquality:
      compare = sim::CompareKind::WildEq;
      break;
    case Binary::WildcardInequality:
      compare = sim::CompareKind::WildNe;
      break;
    case Binary::GreaterThanEqual:
      compare = signedOp ? sim::CompareKind::SGE : sim::CompareKind::UGE;
      break;
    case Binary::GreaterThan:
      compare = signedOp ? sim::CompareKind::SGT : sim::CompareKind::UGT;
      break;
    case Binary::LessThanEqual:
      compare = signedOp ? sim::CompareKind::SLE : sim::CompareKind::ULE;
      break;
    case Binary::LessThan:
      compare = signedOp ? sim::CompareKind::SLT : sim::CompareKind::ULT;
      break;
    default:
      break;
    }
    if (compare) {
      // The comparison plane follows the operator, not the expression type.
      // IEEE 1800-2017 11.4.6 lets `==?` and `!=?` yield x when the left
      // operand carries an x or z outside a wildcard position, and 11.4.5
      // says the same of `==` and `!=`; only the case comparisons are
      // guaranteed known. A two-state left operand rules the unknown out, so
      // the expression type can still be `bit` — `bit [2:0] ==? logic [2:0]`
      // is one such expression. Build every four-state comparison on the
      // four-state plane, which is what the op requires of these kinds, and
      // let the conversion below narrow the result to the expression type.
      bool caseComparison = *compare == sim::CompareKind::CaseEq ||
                            *compare == sim::CompareKind::CaseNe ||
                            *compare == sim::CompareKind::CaseZEq ||
                            *compare == sim::CompareKind::CaseXZEq;
      Type comparedType =
          caseComparison
              ? builder.getI1Type()
              : cast<Type>(sim::LogicType::get(function.getContext(), 1));
      Value compared = sim::SimLogicCompareOp::create(
          builder, location, comparedType, *compare, *lhs, *rhs);
      return convert(compared, *resultType, false, location);
    }

    std::optional<sim::ShiftKind> shift;
    switch (kind) {
    case Binary::LogicalShiftLeft:
    case Binary::ArithmeticShiftLeft:
      shift = sim::ShiftKind::Left;
      break;
    case Binary::LogicalShiftRight:
      shift = sim::ShiftKind::Right;
      break;
    case Binary::ArithmeticShiftRight:
      shift = signedOp ? sim::ShiftKind::RightArith : sim::ShiftKind::Right;
      break;
    default:
      break;
    }
    if (shift) {
      Value shifted = sim::SimLogicShiftOp::create(
          builder, location, (*lhs).getType(), *shift, *lhs, *rhs);
      return convert(shifted, *resultType, signedOp, location);
    }

    if (kind == Binary::Power) {
      auto logicType = cast<sim::LogicType>((*lhs).getType());
      auto planeType = builder.getIntegerType(logicType.getWidth());
      Type predicateType = sim::LogicType::get(function.getContext(), 1);
      auto logicConstant = [&](const APInt &bits,
                               const APInt &unknown) -> Value {
        return sim::SimLogicConstantOp::create(
            builder, location, logicType,
            builder.getIntegerAttr(planeType, bits),
            builder.getIntegerAttr(planeType, unknown));
      };
      Value value;
      std::optional<unsigned> exponentWidth =
          sim::getPackedWidth((*rhs).getType());
      if (!exponentWidth || *exponentWidth == 0) {
        emitError(location) << "power exponent has no packed width";
        return failure();
      }
      auto exponentBit = [&](unsigned bit) -> Value {
        if (isa<sim::LogicType>((*rhs).getType()))
          return sim::SimLogicExtractOp::create(builder, location,
                                                predicateType, *rhs, bit);
        auto integerType = cast<IntegerType>((*rhs).getType());
        Value bitValue = *rhs;
        if (bit != 0) {
          Value amount = arith::ConstantOp::create(
              builder, location, integerType,
              builder.getIntegerAttr(integerType, bit));
          bitValue =
              arith::ShRUIOp::create(builder, location, bitValue, amount);
        }
        if (integerType.getWidth() != 1)
          bitValue = arith::TruncIOp::create(builder, location,
                                             builder.getI1Type(), bitValue);
        return sim::SimLogicFromBitsOp::create(builder, location, predicateType,
                                               bitValue);
      };
      Value exponent = *rhs;
      if (!isa<sim::LogicType>(exponent.getType())) {
        auto exponentLogicType =
            sim::LogicType::get(function.getContext(), *exponentWidth);
        exponent = sim::SimLogicFromBitsOp::create(builder, location,
                                                   exponentLogicType, exponent);
      }
      Value exponentSign;
      if (isSignedNode(children[1])) {
        auto exponentLogicType = cast<sim::LogicType>(exponent.getType());
        auto exponentPlaneType =
            builder.getIntegerType(exponentLogicType.getWidth());
        exponentSign = sim::SimLogicExtractOp::create(
            builder, location, predicateType, exponent, *exponentWidth - 1);
        Value zeroExponent = sim::SimLogicConstantOp::create(
            builder, location, exponentLogicType,
            builder.getIntegerAttr(exponentPlaneType,
                                   APInt::getZero(*exponentWidth)),
            builder.getIntegerAttr(exponentPlaneType,
                                   APInt::getZero(*exponentWidth)));
        // The negative-exponent result is selected from Table 11-4 below.
        // Avoid evaluating its two's-complement bit pattern as a huge
        // unsigned magnitude first.
        exponent =
            sim::SimLogicMuxOp::create(builder, location, exponentLogicType,
                                       exponentSign, zeroExponent, exponent);
      }
      // Keep exponentiation as one pure operation. Expanding a squaring stage
      // per exponent bit made native compilation quadratic in the packed
      // width and produced multi-gigabyte compiler peaks for ordinary wide
      // vectors. Native lowering uses a compact loop and bytecode uses one
      // limb-aware instruction.
      value = sim::SimLogicPowerOp::create(builder, location, logicType, *lhs,
                                           exponent);
      Value lhsKnown = sim::SimLogicCompareOp::create(
          builder, location, predicateType, sim::CompareKind::Eq, *lhs, *lhs);
      Value rhsKnown;
      if (isa<sim::LogicType>((*rhs).getType()))
        rhsKnown = sim::SimLogicCompareOp::create(
            builder, location, predicateType, sim::CompareKind::Eq, *rhs, *rhs);
      else
        rhsKnown = sim::SimLogicConstantOp::create(
            builder, location, predicateType,
            builder.getIntegerAttr(builder.getI1Type(), 1),
            builder.getIntegerAttr(builder.getI1Type(), 0));
      Value known = sim::SimLogicLogicalOp::create(
          builder, location, predicateType, sim::LogicalKind::And, lhsKnown,
          rhsKnown);
      Value allUnknown = logicConstant(APInt(logicType.getWidth(), 0),
                                       APInt::getAllOnes(logicType.getWidth()));
      // IEEE 1800-2017 11.4.4, Table 11-4: a negative exponent leaves the
      // result decided by the base alone. The unsigned power above read the
      // exponent's bit pattern as a magnitude, so its value is meaningless
      // here and is replaced rather than corrected. Only an exponent whose own
      // self-determined type is signed can be negative.
      if (exponentSign) {
        unsigned width = logicType.getWidth();
        Value zero = logicConstant(APInt(width, 0), APInt(width, 0));
        Value one = logicConstant(APInt(width, 1), APInt(width, 0));
        Value minusOne =
            logicConstant(APInt::getAllOnes(width), APInt(width, 0));
        auto equals = [&](Value candidate) -> Value {
          return sim::SimLogicCompareOp::create(
              builder, location, predicateType, sim::CompareKind::Eq, *lhs,
              candidate);
        };
        // Table 11-4's remaining bases -- negative below -1 and positive above
        // 1 -- both give zero, so they need no test of their own.
        Value negative = zero;
        if (signedOp) {
          // -1 alternates with the exponent's parity, which its low bit gives
          // even in two's complement.
          Value alternating = sim::SimLogicMuxOp::create(
              builder, location, logicType, exponentBit(0), minusOne, one);
          negative = sim::SimLogicMuxOp::create(builder, location, logicType,
                                                equals(minusOne), alternating,
                                                negative);
        }
        negative = sim::SimLogicMuxOp::create(builder, location, logicType,
                                              equals(one), one, negative);
        negative = sim::SimLogicMuxOp::create(
            builder, location, logicType, equals(zero), allUnknown, negative);
        value = sim::SimLogicMuxOp::create(builder, location, logicType,
                                           exponentSign, negative, value);
      }
      value = sim::SimLogicMuxOp::create(builder, location, logicType, known,
                                         value, allUnknown);
      return convert(value, *resultType, signedOp, location);
    }

    sim::BinaryKind binary;
    switch (kind) {
    case Binary::Add:
      binary = sim::BinaryKind::Add;
      break;
    case Binary::Subtract:
      binary = sim::BinaryKind::Sub;
      break;
    case Binary::Multiply:
      binary = sim::BinaryKind::Mul;
      break;
    case Binary::Divide:
      binary = signedOp ? sim::BinaryKind::SDiv : sim::BinaryKind::UDiv;
      break;
    case Binary::Mod:
      binary = signedOp ? sim::BinaryKind::SMod : sim::BinaryKind::UMod;
      break;
    case Binary::BinaryAnd:
      binary = sim::BinaryKind::And;
      break;
    case Binary::BinaryOr:
      binary = sim::BinaryKind::Or;
      break;
    case Binary::BinaryXor:
      binary = sim::BinaryKind::Xor;
      break;
    case Binary::BinaryXnor:
      binary = sim::BinaryKind::Xnor;
      break;
    default:
      unsupported(op) << " (four-state binary operator)";
      return failure();
    }
    Value value = sim::SimLogicBinaryOp::create(
        builder, location, (*lhs).getType(), binary, *lhs, *rhs);
    return convert(value, *resultType, signedOp, location);
  }

  if (kind == Binary::WildcardEquality || kind == Binary::WildcardInequality) {
    Value loweredPattern = *rhs;
    auto compared = lowerTwoStatePatternComparison(
        builder, *lhs, children[1],
        kind == Binary::WildcardEquality ? sim::CompareKind::WildEq
                                         : sim::CompareKind::WildNe,
        [&]() -> FailureOr<Value> { return loweredPattern; });
    if (failed(compared))
      return failure();
    if (*compared)
      return convert(**compared, *resultType, false, location);
  }
  std::optional<arith::CmpIPredicate> predicate;
  switch (kind) {
  case Binary::Equality:
  case Binary::CaseEquality:
    predicate = arith::CmpIPredicate::eq;
    break;
  case Binary::Inequality:
  case Binary::CaseInequality:
  case Binary::WildcardInequality:
    predicate = arith::CmpIPredicate::ne;
    break;
  case Binary::WildcardEquality:
    predicate = arith::CmpIPredicate::eq;
    break;
  case Binary::GreaterThanEqual:
    predicate =
        signedOp ? arith::CmpIPredicate::sge : arith::CmpIPredicate::uge;
    break;
  case Binary::GreaterThan:
    predicate =
        signedOp ? arith::CmpIPredicate::sgt : arith::CmpIPredicate::ugt;
    break;
  case Binary::LessThanEqual:
    predicate =
        signedOp ? arith::CmpIPredicate::sle : arith::CmpIPredicate::ule;
    break;
  case Binary::LessThan:
    predicate =
        signedOp ? arith::CmpIPredicate::slt : arith::CmpIPredicate::ult;
    break;
  default:
    break;
  }
  if (predicate) {
    Value compared =
        arith::CmpIOp::create(builder, location, *predicate, *lhs, *rhs);
    return convert(compared, *resultType, false, location);
  }

  Value value;
  switch (kind) {
  case Binary::Add:
    value = arith::AddIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::Subtract:
    value = arith::SubIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::Multiply:
    value = arith::MulIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::Divide:
  case Binary::Mod: {
    // Two-state operands have no unknown result to fall back on, so the host
    // instruction must never be handed a case that traps on it: a zero divisor
    // divides to zero, and the signed most-negative dividend over -1 wraps to
    // itself instead of overflowing (IEEE 1800-2017 11.4.4).
    auto type = cast<IntegerType>((*lhs).getType());
    auto constant = [&](const APInt &bits) {
      return arith::ConstantOp::create(builder, location, type,
                                       builder.getIntegerAttr(type, bits));
    };
    Value zero = constant(APInt::getZero(type.getWidth()));
    Value undefined = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, *rhs, zero);
    Value overflow;
    if (signedOp) {
      overflow = arith::AndIOp::create(
          builder, location,
          arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, *lhs,
              constant(APInt::getSignedMinValue(type.getWidth()))),
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                *rhs,
                                constant(APInt::getAllOnes(type.getWidth()))));
      undefined = arith::OrIOp::create(builder, location, undefined, overflow);
    }
    Value divisor =
        arith::SelectOp::create(builder, location, undefined,
                                constant(APInt(type.getWidth(), 1)), *rhs);
    if (kind == Binary::Divide) {
      value =
          signedOp
              ? Value(arith::DivSIOp::create(builder, location, *lhs, divisor))
              : Value(arith::DivUIOp::create(builder, location, *lhs, divisor));
      // The wrapped quotient of the signed overflow is the dividend itself.
      if (overflow)
        value =
            arith::SelectOp::create(builder, location, overflow, *lhs, value);
      value = arith::SelectOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                *rhs, zero),
          zero, value);
    } else {
      value =
          signedOp
              ? Value(arith::RemSIOp::create(builder, location, *lhs, divisor))
              : Value(arith::RemUIOp::create(builder, location, *lhs, divisor));
      value =
          arith::SelectOp::create(builder, location, undefined, zero, value);
    }
    break;
  }
  case Binary::BinaryAnd:
    value = arith::AndIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::BinaryOr:
    value = arith::OrIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::BinaryXor:
    value = arith::XOrIOp::create(builder, location, *lhs, *rhs);
    break;
  case Binary::BinaryXnor: {
    auto type = cast<IntegerType>((*lhs).getType());
    Value allOnes = arith::ConstantOp::create(
        builder, location, type,
        builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth())));
    Value xored = arith::XOrIOp::create(builder, location, *lhs, *rhs);
    value = arith::XOrIOp::create(builder, location, xored, allOnes);
    break;
  }
  case Binary::LogicalShiftLeft:
  case Binary::ArithmeticShiftLeft:
  case Binary::LogicalShiftRight:
  case Binary::ArithmeticShiftRight: {
    auto lhsType = cast<IntegerType>((*lhs).getType());
    auto rhsType = cast<IntegerType>((*rhs).getType());
    unsigned operationWidth = std::max(lhsType.getWidth(), rhsType.getWidth());
    auto operationType = builder.getIntegerType(operationWidth);
    bool arithmeticRight = kind == Binary::ArithmeticShiftRight && signedOp;
    FailureOr<Value> input =
        convert(*lhs, operationType, arithmeticRight, location);
    FailureOr<Value> amount = convert(*rhs, operationType, false, location);
    if (failed(input) || failed(amount))
      return failure();
    Value zero =
        arith::ConstantOp::create(builder, location, operationType,
                                  builder.getIntegerAttr(operationType, 0));
    Value width = arith::ConstantOp::create(
        builder, location, operationType,
        builder.getIntegerAttr(operationType, lhsType.getWidth()));
    Value oversized = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::uge, *amount, width);
    Value safeAmount =
        arith::SelectOp::create(builder, location, oversized, zero, *amount);
    Value shifted;
    if (kind == Binary::LogicalShiftLeft || kind == Binary::ArithmeticShiftLeft)
      shifted = arith::ShLIOp::create(builder, location, *input, safeAmount);
    else if (!arithmeticRight)
      shifted = arith::ShRUIOp::create(builder, location, *input, safeAmount);
    else
      shifted = arith::ShRSIOp::create(builder, location, *input, safeAmount);
    Value oversizedValue = zero;
    if (arithmeticRight) {
      Value negative = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::slt, *input, zero);
      Value allOnes = arith::ConstantOp::create(
          builder, location, operationType,
          builder.getIntegerAttr(operationType,
                                 APInt::getAllOnes(operationWidth)));
      oversizedValue =
          arith::SelectOp::create(builder, location, negative, allOnes, zero);
    }
    value = arith::SelectOp::create(builder, location, oversized,
                                    oversizedValue, shifted);
    if (operationType != lhsType)
      value = arith::TruncIOp::create(builder, location, lhsType, value);
    break;
  }
  default:
    unsupported(op) << " (two-state binary operator)";
    return failure();
  }
  return convert(value, *resultType, signedOp, location);
}

FailureOr<Value> UnitLowering::conditionalPredicate(Value value,
                                                    Location location) {
  // A string, a real or a handle has no unknown bits: its truth is known.
  if (!sim::getPackedScalarType(value.getType())) {
    FailureOr<Value> truth = truthValue(value, location);
    if (failed(truth))
      return failure();
    return sim::SimLogicFromBitsOp::create(
               builder, location, sim::LogicType::get(function.getContext(), 1),
               *truth)
        .getResult();
  }
  FailureOr<Value> scalar = toPackedScalar(value, location);
  if (failed(scalar))
    return failure();
  if (isa<sim::LogicType>((*scalar).getType()))
    return sim::SimLogicReductionOp::create(
               builder, location, sim::LogicType::get(function.getContext(), 1),
               sim::ReductionKind::Or, *scalar)
        .getResult();
  FailureOr<Value> truth = truthValue(*scalar, location);
  if (failed(truth))
    return failure();
  return sim::SimLogicFromBitsOp::create(
             builder, location, sim::LogicType::get(function.getContext(), 1),
             *truth)
      .getResult();
}

/// IEEE 1800-2023 7.4.6, 11.4.5. Evaluate both arrays once, comparing
/// corresponding elements in declaration order. Logical equality carries X
/// until a definite mismatch. Case equality always gives a known bit.
/// Takes the members that `type` has in all from `budget`, and gives whether
/// they were not more than that.
static bool takeComparedMembers(Type type, unsigned &budget) {
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    if (budget == 0)
      return false;
    --budget;
    return true;
  }
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (!takeComparedMembers(sim::getAggregateElementType(type, index), budget))
      return false;
  return true;
}

bool comparesInline(sim::UnpackedArrayType type) {
  constexpr unsigned maxElements = 8;
  unsigned members = 96;
  return sim::getAggregateNumElements(type) <= maxElements ||
         takeComparedMembers(type, members);
}

FailureOr<Value> UnitLowering::compareFixedArrays(Value lhs, Value rhs,
                                                  Location location,
                                                  ArrayEquality kind) {
  // A shift of the whole array for each index would cost quadratic work.
  // Read through the original reference when no intervening operation can
  // change its storage. Otherwise the operand must retain its snapshot.
  auto stableReference = [&](Value value) -> Value {
    auto load = value.getDefiningOp<sim::SimRefLoadOp>();
    if (!load || load->getBlock() != builder.getInsertionBlock())
      return {};
    for (auto it = std::next(load->getIterator());
         it != builder.getInsertionPoint(); ++it)
      if (it == load->getBlock()->end() ||
          (!isa<sim::SimRefLoadOp>(*it) && !isMemoryEffectFree(&*it)))
        return {};
    return load.getReference();
  };
  Value leftRef = stableReference(lhs);
  Value rightRef = stableReference(rhs);
  bool logical = kind == ArrayEquality::Logical;
  Type element = cast<sim::UnpackedArrayType>(lhs.getType()).getElementType();
  Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
  Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
  Value count = arith::ConstantIntOp::create(
      builder, location, sim::getAggregateNumElements(lhs.getType()), 64);
  Value initial = arith::ConstantIntOp::create(builder, location, 1, 1);
  if (logical)
    initial = sim::SimLogicFromBitsOp::create(
        builder, location, sim::LogicType::get(function.getContext(), 1),
        initial);
  Block *loop = addBlock();
  Block *result = addBlock();
  Value ordinal = loop->addArgument(builder.getI64Type(), location);
  Value accumulated;
  if (logical)
    accumulated = loop->addArgument(initial.getType(), location);
  result->addArgument(initial.getType(), location);
  SmallVector<Value> entry{zero};
  if (logical)
    entry.push_back(initial);
  cf::BranchOp::create(builder, location, loop, entry);
  setCurrent(loop);
  auto read = [&](Value array, Value reference) -> Value {
    auto type = cast<sim::UnpackedArrayType>(array.getType());
    Value first =
        arith::ConstantIntOp::create(builder, location, type.getLeft(), 64);
    Value index =
        type.getLeft() < type.getRight()
            ? Value(arith::AddIOp::create(builder, location, first, ordinal))
            : Value(arith::SubIOp::create(builder, location, first, ordinal));
    if (!reference)
      return sim::SimArrayDynExtractOp::create(builder, location, element,
                                               array, index);
    auto refType = sim::RefType::get(function.getContext(), element);
    Value slot = sim::SimRefArrayElementOp::create(builder, location, refType,
                                                   reference, index);
    return sim::SimRefLoadOp::create(builder, location, element, slot);
  };
  Value left = read(lhs, leftRef);
  Value right = read(rhs, rightRef);
  auto compared = logical ? logicalEqual(left, right, element, location)
                          : conditionalEqual(left, right, element, location,
                                             kind == ArrayEquality::Case);
  if (failed(compared))
    return failure();
  Value next = arith::AddIOp::create(builder, location, ordinal, one);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, next, count);
  Value equal = *compared;
  SmallVector<Value> back{next};
  if (logical) {
    equal =
        sim::SimLogicBinaryOp::create(builder, location, initial.getType(),
                                      sim::BinaryKind::And, accumulated, equal);
    back.push_back(equal);
  } else {
    more = arith::AndIOp::create(builder, location, more, equal);
  }
  cf::CondBranchOp::create(builder, location, more, loop, back, result,
                           ValueRange{equal});
  setCurrent(result);
  return result->getArgument(0);
}

FailureOr<Value> UnitLowering::conditionalEqual(Value lhs, Value rhs, Type type,
                                                Location location,
                                                bool caseEquality) {
  auto falseValue = [&]() -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                     builder.getBoolAttr(false));
  };
  if (Type scalarType = sim::getPackedScalarType(type)) {
    FailureOr<Value> left = toPackedScalar(lhs, location);
    FailureOr<Value> right = toPackedScalar(rhs, location);
    if (failed(left) || failed(right))
      return failure();
    if (isa<sim::LogicType>(scalarType)) {
      if (caseEquality)
        return sim::SimLogicCompareOp::create(
                   builder, location, builder.getI1Type(),
                   sim::CompareKind::CaseEq, *left, *right)
            .getResult();
      Value compared = sim::SimLogicCompareOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          sim::CompareKind::Eq, *left, *right);
      return sim::SimLogicIsTrueOp::create(builder, location,
                                           builder.getI1Type(), compared)
          .getResult();
    }
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 *left, *right)
        .getResult();
  }
  if (auto real = dyn_cast<FloatType>(type)) {
    if (comparison == Comparison::Expression)
      return arith::CmpFOp::create(builder, location, arith::CmpFPredicate::OEQ,
                                   lhs, rhs)
          .getResult();
    // For events, $monitor and sampled values compare the representation,
    // including the sign of zero and every NaN bit (9.4.2, 16.9.3, 20.5,
    // 21.2.3).
    Type bits = builder.getIntegerType(real.getWidth());
    Value left = arith::BitcastOp::create(builder, location, bits, lhs);
    Value right = arith::BitcastOp::create(builder, location, bits, rhs);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 left, right)
        .getResult();
  }
  if (isa<sim::StringType>(type)) {
    Value compared =
        sim::SimStringCompareOp::create(builder, location, builder.getI32Type(),
                                        lhs, rhs, builder.getBoolAttr(false));
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI32Type(), builder.getI32IntegerAttr(0));
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 compared, zero)
        .getResult();
  }
  if (isa<sim::ClassHandleType>(type)) {
    Value left = sim::SimClassIdOp::create(builder, location, lhs);
    Value right = sim::SimClassIdOp::create(builder, location, rhs);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 left, right)
        .getResult();
  }
  if (isa<sim::ProcessType>(type))
    return sim::SimProcessEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::SemaphoreType>(type))
    return sim::SimSemaphoreEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::MailboxType>(type))
    return sim::SimMailboxEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::CovergroupHandleType>(type))
    return sim::SimCovergroupEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::VirtualInterfaceType>(type))
    return sim::SimVirtualInterfaceEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::ChandleType>(type))
    return sim::SimChandleEqualOp::create(builder, location, lhs, rhs)
        .getResult();
  if (isa<sim::EventType>(type))
    return sim::SimEventEqualOp::create(builder, location, builder.getI1Type(),
                                        lhs, rhs)
        .getResult();
  if (auto associative = dyn_cast<sim::AssocArrayType>(type)) {
    Value leftSize = sim::SimContainerSizeOp::create(builder, location,
                                                     builder.getI64Type(), lhs);
    Value rightSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), rhs);
    Value sameSize = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSize, rightSize);
    Block *start = addBlock();
    Block *falseBlock = addBlock();
    Block *loop = addBlock();
    Block *body = addBlock();
    Block *next = addBlock();
    Block *result = addBlock();
    loop->addArgument(associative.getKeyType(), location);
    loop->addArgument(builder.getI1Type(), location);
    next->addArgument(associative.getKeyType(), location);
    result->addArgument(builder.getI1Type(), location);
    cf::CondBranchOp::create(builder, location, sameSize, start, ValueRange{},
                             falseBlock, ValueRange{});
    setCurrent(start);
    Value defaultKey =
        createDefaultValue(builder, location, associative.getKeyType());
    FailureOr<std::pair<Value, Value>> first =
        traverseAssoc(lhs, defaultKey, 1, true, location);
    if (failed(first))
      return failure();
    cf::BranchOp::create(builder, location, loop,
                         ValueRange{first->first, first->second});
    setCurrent(loop);
    Value key = loop->getArgument(0);
    Value valid = loop->getArgument(1);
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    cf::CondBranchOp::create(builder, location, valid, body, ValueRange{},
                             result, ValueRange{trueValue});
    setCurrent(body);
    Value exists = sim::SimAssocExistsOp::create(builder, location,
                                                 builder.getI1Type(), rhs, key);
    Block *compare = addBlock();
    cf::CondBranchOp::create(builder, location, exists, compare, ValueRange{},
                             falseBlock, ValueRange{});
    setCurrent(compare);
    Value left = sim::SimAssocReadOp::create(
        builder, location, associative.getElementType(), lhs, key);
    Value right = sim::SimAssocReadOp::create(
        builder, location, associative.getElementType(), rhs, key);
    FailureOr<Value> equal = conditionalEqual(
        left, right, associative.getElementType(), location, caseEquality);
    if (failed(equal))
      return failure();
    cf::CondBranchOp::create(builder, location, *equal, next, ValueRange{key},
                             falseBlock, ValueRange{});
    setCurrent(next);
    FailureOr<std::pair<Value, Value>> following =
        traverseAssoc(lhs, next->getArgument(0), 1, false, location);
    if (failed(following))
      return failure();
    cf::BranchOp::create(builder, location, loop,
                         ValueRange{following->first, following->second});
    setCurrent(falseBlock);
    cf::BranchOp::create(builder, location, result, ValueRange{falseValue()});
    setCurrent(result);
    return result->getArgument(0);
  }
  // Rows of packed values are compared as a whole.
  if (sim::isPackedContainerPair(lhs.getType(), rhs.getType())) {
    Value outcome = sim::SimContainerEqualOp::create(
        builder, location, builder.getI32Type(), lhs, rhs, caseEquality);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI32Type(), builder.getI32IntegerAttr(1));
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 outcome, one)
        .getResult();
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(type)) {
    Value leftSize = sim::SimContainerSizeOp::create(builder, location,
                                                     builder.getI64Type(), lhs);
    Value rightSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), rhs);
    Value sameSize = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSize, rightSize);
    Block *compareBlock = addBlock();
    Block *falseBlock = addBlock();
    Block *loopBlock = addBlock();
    Block *bodyBlock = addBlock();
    Block *resultBlock = addBlock();
    loopBlock->addArgument(builder.getI64Type(), location);
    resultBlock->addArgument(builder.getI1Type(), location);
    cf::CondBranchOp::create(builder, location, sameSize, compareBlock,
                             ValueRange{}, falseBlock, ValueRange{});

    setCurrent(compareBlock);
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    cf::BranchOp::create(builder, location, loopBlock, ValueRange{zero});

    setCurrent(loopBlock);
    Value index = loopBlock->getArgument(0);
    Value inRange = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, index, leftSize);
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    cf::CondBranchOp::create(builder, location, inRange, bodyBlock,
                             ValueRange{}, resultBlock, ValueRange{trueValue});

    setCurrent(bodyBlock);
    Type elementType = sequentialElementType(type);
    // Each side is read in its own element spelling; an equivalent element
    // type spelled differently is normalized to the left one before the
    // comparison.
    Type rightElementType = sequentialElementType(rhs.getType());
    Value left = sim::SimContainerReadOp::create(builder, location, elementType,
                                                 lhs, index);
    Value right = sim::SimContainerReadOp::create(
        builder, location, rightElementType ? rightElementType : elementType,
        rhs, index);
    if (right.getType() != elementType) {
      FailureOr<Value> normalized =
          convert(right, elementType, false, location);
      if (failed(normalized))
        return failure();
      right = *normalized;
    }
    FailureOr<Value> equal =
        conditionalEqual(left, right, elementType, location, caseEquality);
    if (failed(equal))
      return failure();
    Block *nextBlock = addBlock();
    cf::CondBranchOp::create(builder, location, *equal, nextBlock, ValueRange{},
                             falseBlock, ValueRange{});
    setCurrent(nextBlock);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(builder, location, index, one);
    cf::BranchOp::create(builder, location, loopBlock, ValueRange{next});

    setCurrent(falseBlock);
    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{falseValue});
    setCurrent(resultBlock);
    return resultBlock->getArgument(0);
  }
  if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
    unsigned count = sim::getAggregateNumElements(unionType);
    if (!unionType.getIsTagged()) {
      Value equal = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      for (unsigned index = 0; index < count; ++index) {
        Type elementType = sim::getAggregateElementType(unionType, index);
        if (!elementType)
          return failure();
        Value left = sim::SimUnionExtractOp::create(builder, location,
                                                    elementType, lhs, index);
        Value right = sim::SimUnionExtractOp::create(builder, location,
                                                     elementType, rhs, index);
        FailureOr<Value> elementEqual =
            conditionalEqual(left, right, elementType, location, caseEquality);
        if (failed(elementEqual))
          return failure();
        equal = arith::AndIOp::create(builder, location, equal, *elementEqual);
      }
      return equal;
    }

    Block *falseBlock = addBlock();
    Block *resultBlock = addBlock();
    resultBlock->addArgument(builder.getI1Type(), location);
    for (unsigned index = 0; index < count; ++index) {
      Value leftActive = sim::SimUnionIsActiveOp::create(
          builder, location, builder.getI1Type(), lhs, index);
      Value rightActive = sim::SimUnionIsActiveOp::create(
          builder, location, builder.getI1Type(), rhs, index);
      Value sameActive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, leftActive, rightActive);
      Block *sameBlock = addBlock();
      Block *compareBlock = addBlock();
      Block *nextBlock = addBlock();
      cf::CondBranchOp::create(builder, location, sameActive, sameBlock,
                               ValueRange{}, falseBlock, ValueRange{});

      setCurrent(sameBlock);
      cf::CondBranchOp::create(builder, location, leftActive, compareBlock,
                               ValueRange{}, nextBlock, ValueRange{});

      setCurrent(compareBlock);
      Type elementType = sim::getAggregateElementType(unionType, index);
      if (!elementType)
        return failure();
      Value left = sim::SimUnionExtractOp::create(builder, location,
                                                  elementType, lhs, index);
      Value right = sim::SimUnionExtractOp::create(builder, location,
                                                   elementType, rhs, index);
      FailureOr<Value> elementEqual =
          conditionalEqual(left, right, elementType, location, caseEquality);
      if (failed(elementEqual))
        return failure();
      cf::CondBranchOp::create(builder, location, *elementEqual, nextBlock,
                               ValueRange{}, falseBlock, ValueRange{});
      setCurrent(nextBlock);
    }
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    cf::BranchOp::create(builder, location, resultBlock, ValueRange{trueValue});

    setCurrent(falseBlock);
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{falseValue()});
    setCurrent(resultBlock);
    return resultBlock->getArgument(0);
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return falseValue();

  unsigned count = sim::getAggregateNumElements(type);
  if (isa<sim::UnpackedArrayType>(type)) {
    if (sim::getArrayCompareLayout(lhs.getType(), rhs.getType()))
      return sim::SimArrayCompareOp::create(
                 builder, location, builder.getI1Type(),
                 caseEquality ? sim::CompareKind::CaseEq : sim::CompareKind::Eq,
                 lhs, rhs)
          .getResult();
    if (!comparesInline(cast<sim::UnpackedArrayType>(type)))
      return compareFixedArrays(lhs, rhs, location,
                                caseEquality ? ArrayEquality::Case
                                             : ArrayEquality::Conditional);
  }

  Value equal = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  for (unsigned index = 0; index < count; ++index) {
    Type elementType = sim::getAggregateElementType(type, index);
    if (!elementType)
      return failure();
    Value left = sim::SimAggregateExtractOp::create(builder, location,
                                                    elementType, lhs, index);
    Value right = sim::SimAggregateExtractOp::create(builder, location,
                                                     elementType, rhs, index);
    FailureOr<Value> elementEqual =
        conditionalEqual(left, right, elementType, location, caseEquality);
    if (failed(elementEqual))
      return failure();
    equal = arith::AndIOp::create(builder, location, equal, *elementEqual);
  }
  return equal;
}

FailureOr<Value> UnitLowering::logicalEqual(Value lhs, Value rhs, Type type,
                                            Location location) {
  Type logicType = sim::LogicType::get(function.getContext(), 1);
  auto known = [&](bool value) -> Value {
    Type i1 = builder.getI1Type();
    return sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(i1, value ? 1 : 0),
        builder.getIntegerAttr(i1, 0));
  };
  auto fromBits = [&](Value value) -> Value {
    return sim::SimLogicFromBitsOp::create(builder, location, logicType, value);
  };
  auto conjunction = [&](Value left, Value right) -> Value {
    return sim::SimLogicBinaryOp::create(builder, location, logicType,
                                         sim::BinaryKind::And, left, right);
  };

  if (Type scalarType = sim::getPackedScalarType(type)) {
    FailureOr<Value> left = toPackedScalar(lhs, location);
    FailureOr<Value> right = toPackedScalar(rhs, location);
    if (failed(left) || failed(right))
      return failure();
    if (isa<sim::LogicType>(scalarType))
      return sim::SimLogicCompareOp::create(builder, location, logicType,
                                            sim::CompareKind::Eq, *left, *right)
          .getResult();
    Value equal = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, *left, *right);
    return fromBits(equal);
  }
  if (isa<FloatType, sim::StringType, sim::ClassHandleType, sim::ProcessType,
          sim::CovergroupHandleType, sim::EventType, sim::SemaphoreType,
          sim::MailboxType>(type)) {
    FailureOr<Value> equal = conditionalEqual(lhs, rhs, type, location);
    if (failed(equal))
      return failure();
    return fromBits(*equal);
  }
  if (auto associative = dyn_cast<sim::AssocArrayType>(type)) {
    Value leftSize = sim::SimContainerSizeOp::create(builder, location,
                                                     builder.getI64Type(), lhs);
    Value rightSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), rhs);
    Value sameSize = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSize, rightSize);
    Block *start = addBlock();
    Block *falseBlock = addBlock();
    Block *loop = addBlock();
    Block *body = addBlock();
    Block *next = addBlock();
    Block *result = addBlock();
    loop->addArgument(associative.getKeyType(), location);
    loop->addArgument(builder.getI1Type(), location);
    loop->addArgument(logicType, location);
    next->addArgument(associative.getKeyType(), location);
    next->addArgument(logicType, location);
    result->addArgument(logicType, location);
    cf::CondBranchOp::create(builder, location, sameSize, start, ValueRange{},
                             falseBlock, ValueRange{});
    setCurrent(start);
    Value defaultKey =
        createDefaultValue(builder, location, associative.getKeyType());
    FailureOr<std::pair<Value, Value>> first =
        traverseAssoc(lhs, defaultKey, 1, true, location);
    if (failed(first))
      return failure();
    cf::BranchOp::create(builder, location, loop,
                         ValueRange{first->first, first->second, known(true)});
    setCurrent(loop);
    Value key = loop->getArgument(0);
    Value valid = loop->getArgument(1);
    Value accumulated = loop->getArgument(2);
    cf::CondBranchOp::create(builder, location, valid, body, ValueRange{},
                             result, ValueRange{accumulated});
    setCurrent(body);
    Value exists = sim::SimAssocExistsOp::create(builder, location,
                                                 builder.getI1Type(), rhs, key);
    Block *compare = addBlock();
    cf::CondBranchOp::create(builder, location, exists, compare, ValueRange{},
                             falseBlock, ValueRange{});
    setCurrent(compare);
    Value left = sim::SimAssocReadOp::create(
        builder, location, associative.getElementType(), lhs, key);
    Value right = sim::SimAssocReadOp::create(
        builder, location, associative.getElementType(), rhs, key);
    FailureOr<Value> elementEqual =
        logicalEqual(left, right, associative.getElementType(), location);
    if (failed(elementEqual))
      return failure();
    Value combined = conjunction(accumulated, *elementEqual);
    cf::BranchOp::create(builder, location, next, ValueRange{key, combined});
    setCurrent(next);
    FailureOr<std::pair<Value, Value>> following =
        traverseAssoc(lhs, next->getArgument(0), 1, false, location);
    if (failed(following))
      return failure();
    cf::BranchOp::create(
        builder, location, loop,
        ValueRange{following->first, following->second, next->getArgument(1)});
    setCurrent(falseBlock);
    cf::BranchOp::create(builder, location, result, ValueRange{known(false)});
    setCurrent(result);
    return result->getArgument(0);
  }
  // Rows of packed values are compared as a whole.
  if (sim::isPackedContainerPair(lhs.getType(), rhs.getType())) {
    Value outcome = sim::SimContainerEqualOp::create(
        builder, location, builder.getI32Type(), lhs, rhs,
        /*case_equality=*/false);
    auto isOutcome = [&](int32_t value) -> Value {
      Value expected =
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(value));
      return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                   outcome, expected);
    };
    Value equal = fromBits(isOutcome(1));
    Value open = fromBits(isOutcome(2));
    Type i1 = builder.getI1Type();
    Value unknown = sim::SimLogicConstantOp::create(
        builder, location, logicType, builder.getIntegerAttr(i1, 0),
        builder.getIntegerAttr(i1, 1));
    return sim::SimLogicMuxOp::create(builder, location, logicType, open,
                                      unknown, equal)
        .getResult();
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(type)) {
    Value leftSize = sim::SimContainerSizeOp::create(builder, location,
                                                     builder.getI64Type(), lhs);
    Value rightSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), rhs);
    Value sameSize = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSize, rightSize);
    Block *compareBlock = addBlock();
    Block *falseBlock = addBlock();
    Block *loopBlock = addBlock();
    Block *bodyBlock = addBlock();
    Block *resultBlock = addBlock();
    loopBlock->addArgument(builder.getI64Type(), location);
    loopBlock->addArgument(logicType, location);
    resultBlock->addArgument(logicType, location);
    cf::CondBranchOp::create(builder, location, sameSize, compareBlock,
                             ValueRange{}, falseBlock, ValueRange{});

    setCurrent(compareBlock);
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    cf::BranchOp::create(builder, location, loopBlock,
                         ValueRange{zero, known(true)});

    setCurrent(loopBlock);
    Value index = loopBlock->getArgument(0);
    Value accumulated = loopBlock->getArgument(1);
    Value inRange = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, index, leftSize);
    cf::CondBranchOp::create(builder, location, inRange, bodyBlock,
                             ValueRange{}, resultBlock,
                             ValueRange{accumulated});

    setCurrent(bodyBlock);
    Type elementType = sequentialElementType(type);
    // Each side is read in its own element spelling; an equivalent element
    // type spelled differently is normalized to the left one before the
    // comparison.
    Type rightElementType = sequentialElementType(rhs.getType());
    Value left = sim::SimContainerReadOp::create(builder, location, elementType,
                                                 lhs, index);
    Value right = sim::SimContainerReadOp::create(
        builder, location, rightElementType ? rightElementType : elementType,
        rhs, index);
    if (right.getType() != elementType) {
      FailureOr<Value> normalized =
          convert(right, elementType, false, location);
      if (failed(normalized))
        return failure();
      right = *normalized;
    }
    FailureOr<Value> elementEqual =
        logicalEqual(left, right, elementType, location);
    if (failed(elementEqual))
      return failure();
    Value nextAccumulated = conjunction(accumulated, *elementEqual);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(builder, location, index, one);
    cf::BranchOp::create(builder, location, loopBlock,
                         ValueRange{next, nextAccumulated});

    setCurrent(falseBlock);
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{known(false)});
    setCurrent(resultBlock);
    return resultBlock->getArgument(0);
  }
  if (isa<sim::UnpackedArrayType>(type)) {
    if (auto layout =
            sim::getArrayCompareLayout(lhs.getType(), rhs.getType())) {
      if (!layout->fourState) {
        Value equal = sim::SimArrayCompareOp::create(
            builder, location, builder.getI1Type(), sim::CompareKind::Eq, lhs,
            rhs);
        return fromBits(equal);
      }
      return sim::SimArrayCompareOp::create(builder, location, logicType,
                                            sim::CompareKind::Eq, lhs, rhs)
          .getResult();
    }
    if (!comparesInline(cast<sim::UnpackedArrayType>(type)))
      return compareFixedArrays(lhs, rhs, location, ArrayEquality::Logical);
  }
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    Value equal = known(true);
    unsigned count = sim::getAggregateNumElements(type);
    for (unsigned index = 0; index < count; ++index) {
      Type elementType = sim::getAggregateElementType(type, index);
      if (!elementType)
        return failure();
      Value left = sim::SimAggregateExtractOp::create(builder, location,
                                                      elementType, lhs, index);
      Value right = sim::SimAggregateExtractOp::create(builder, location,
                                                       elementType, rhs, index);
      FailureOr<Value> elementEqual =
          logicalEqual(left, right, elementType, location);
      if (failed(elementEqual))
        return failure();
      equal = conjunction(equal, *elementEqual);
    }
    return equal;
  }

  // An unknown bit of a union member makes the relation ambiguous (11.4.5).
  // Tags are exact: tagged unions with different active members differ, and
  // otherwise compare their active member. An untagged union compares every
  // member.
  if (auto unionType = dyn_cast<sim::UnpackedUnionType>(type)) {
    unsigned count = sim::getAggregateNumElements(unionType);
    auto memberEqual = [&](unsigned index) -> FailureOr<Value> {
      Type elementType = sim::getAggregateElementType(unionType, index);
      if (!elementType)
        return failure();
      Value left = sim::SimUnionExtractOp::create(builder, location,
                                                  elementType, lhs, index);
      Value right = sim::SimUnionExtractOp::create(builder, location,
                                                   elementType, rhs, index);
      return logicalEqual(left, right, elementType, location);
    };
    if (!unionType.getIsTagged()) {
      Value equal = known(true);
      for (unsigned index = 0; index < count; ++index) {
        FailureOr<Value> member = memberEqual(index);
        if (failed(member))
          return failure();
        equal = conjunction(equal, *member);
      }
      return equal;
    }
    Block *falseBlock = addBlock();
    Block *resultBlock = addBlock();
    resultBlock->addArgument(logicType, location);
    for (unsigned index = 0; index < count; ++index) {
      Value leftActive = sim::SimUnionIsActiveOp::create(
          builder, location, builder.getI1Type(), lhs, index);
      Value rightActive = sim::SimUnionIsActiveOp::create(
          builder, location, builder.getI1Type(), rhs, index);
      Value sameActive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, leftActive, rightActive);
      Block *sameBlock = addBlock();
      Block *compareBlock = addBlock();
      Block *nextBlock = addBlock();
      cf::CondBranchOp::create(builder, location, sameActive, sameBlock,
                               ValueRange{}, falseBlock, ValueRange{});
      setCurrent(sameBlock);
      cf::CondBranchOp::create(builder, location, leftActive, compareBlock,
                               ValueRange{}, nextBlock, ValueRange{});
      setCurrent(compareBlock);
      FailureOr<Value> member = memberEqual(index);
      if (failed(member))
        return failure();
      cf::BranchOp::create(builder, location, resultBlock, ValueRange{*member});
      setCurrent(nextBlock);
    }
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{known(true)});
    setCurrent(falseBlock);
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{known(false)});
    setCurrent(resultBlock);
    return resultBlock->getArgument(0);
  }
  FailureOr<Value> equal = conditionalEqual(lhs, rhs, type, location);
  if (failed(equal))
    return failure();
  return fromBits(*equal);
}

FailureOr<Value> UnitLowering::mergeConditionalValues(Value condition,
                                                      Value trueValue,
                                                      Value falseValue,
                                                      Type type,
                                                      Location location) {
  // IEEE 1800-2017 11.4.11 defines the ambiguous result of an event-valued
  // conditional as the default null event. This applies even when both
  // already-evaluated arms happen to name the same event object.
  if (isa<sim::EventType>(type))
    return sim::SimEventNullOp::create(builder, location, type).getResult();
  if (sim::getPackedScalarType(type)) {
    FailureOr<Value> leftScalar = toPackedScalar(trueValue, location);
    FailureOr<Value> rightScalar = toPackedScalar(falseValue, location);
    if (failed(leftScalar) || failed(rightScalar))
      return failure();
    FailureOr<Value> left = toLogic(*leftScalar, location);
    FailureOr<Value> right = toLogic(*rightScalar, location);
    if (failed(left) || failed(right))
      return failure();
    Value merged = sim::SimLogicMuxOp::create(
        builder, location, (*left).getType(), condition, *left, *right);
    return convert(merged, type, false, location);
  }
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    SmallVector<Value> elements;
    unsigned count = sim::getAggregateNumElements(array);
    elements.reserve(count);
    for (unsigned index = 0; index < count; ++index) {
      Type elementType = array.getElementType();
      Value left = sim::SimAggregateExtractOp::create(
          builder, location, elementType, trueValue, index);
      Value right = sim::SimAggregateExtractOp::create(
          builder, location, elementType, falseValue, index);
      FailureOr<Value> equal =
          conditionalEqual(left, right, elementType, location);
      if (failed(equal))
        return failure();
      Value defaultValue = createDefaultValue(builder, location, elementType);
      if (!defaultValue) {
        emitError(location)
            << "cannot materialize conditional default for " << elementType;
        return failure();
      }
      elements.push_back(arith::SelectOp::create(builder, location, *equal,
                                                 left, defaultValue));
    }
    return sim::SimAggregateConstructOp::create(builder, location, type,
                                                elements)
        .getResult();
  }
  if (isa<sim::DynamicArrayType, sim::QueueType>(type)) {
    Type elementType = isa<sim::DynamicArrayType>(type)
                           ? cast<sim::DynamicArrayType>(type).getElementType()
                           : cast<sim::QueueType>(type).getElementType();
    Value leftSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), trueValue);
    Value rightSize = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), falseValue);
    Value sameSize = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSize, rightSize);
    Block *createBlock = addBlock();
    Block *defaultBlock = addBlock();
    Block *loopBlock = addBlock();
    Block *bodyBlock = addBlock();
    Block *resultBlock = addBlock();
    loopBlock->addArgument(builder.getI64Type(), location);
    resultBlock->addArgument(type, location);
    cf::CondBranchOp::create(builder, location, sameSize, createBlock,
                             ValueRange{}, defaultBlock, ValueRange{});

    setCurrent(defaultBlock);
    Value defaultContainer = createDefaultValue(builder, location, type);
    if (!defaultContainer)
      return failure();
    cf::BranchOp::create(builder, location, resultBlock,
                         ValueRange{defaultContainer});

    setCurrent(createBlock);
    Value result = sim::SimContainerCreateLikeOp::create(
        builder, location, type, trueValue, falseValue, leftSize);
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    cf::BranchOp::create(builder, location, loopBlock, ValueRange{zero});

    setCurrent(loopBlock);
    Value index = loopBlock->getArgument(0);
    Value inRange = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, index, leftSize);
    cf::CondBranchOp::create(builder, location, inRange, bodyBlock,
                             ValueRange{}, resultBlock, ValueRange{result});

    setCurrent(bodyBlock);
    Value left = sim::SimContainerReadOp::create(builder, location, elementType,
                                                 trueValue, index);
    Value right = sim::SimContainerReadOp::create(
        builder, location, elementType, falseValue, index);
    FailureOr<Value> equal =
        conditionalEqual(left, right, elementType, location);
    if (failed(equal))
      return failure();
    Value defaultElement = createDefaultValue(builder, location, elementType);
    if (!defaultElement)
      return failure();
    Value selected = arith::SelectOp::create(builder, location, *equal, left,
                                             defaultElement);
    sim::SimContainerWriteOp::create(builder, location, result, index,
                                     selected);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(builder, location, index, one);
    cf::BranchOp::create(builder, location, loopBlock, ValueRange{next});

    setCurrent(resultBlock);
    return resultBlock->getArgument(0);
  }
  Value defaultValue = createDefaultValue(builder, location, type);
  if (!defaultValue) {
    emitError(location) << "cannot materialize ambiguous conditional default "
                        << type;
    return failure();
  }
  // 11.4.11 reaches the type's default only once the arms have been "compared
  // for logical equivalence as described in 11.4.5"; two arms that already
  // agree return that value whatever their type. The aggregate paths above
  // apply the same rule per element.
  FailureOr<Value> equal =
      conditionalEqual(trueValue, falseValue, type, location);
  if (failed(equal))
    return failure();
  return arith::SelectOp::create(builder, location, *equal, trueValue,
                                 defaultValue)
      .getResult();
}

FailureOr<Value>
UnitLowering::lowerConditionalExpression(semantic::SVConditionalExpressionOp op,
                                         Type contextType) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  ArrayRef<int64_t> patternFlags = op.getConditionPatternFlags();
  if (op.getConditionCount() == 0 ||
      patternFlags.size() != op.getConditionCount()) {
    emitError(location) << "malformed conditional-expression metadata";
    return failure();
  }
  size_t conditionChildren = op.getConditionCount();
  for (int64_t flag : patternFlags) {
    if (flag != 0 && flag != 1) {
      emitError(location)
          << "conditional-expression pattern flags must be zero or one";
      return failure();
    }
    conditionChildren += static_cast<size_t>(flag);
  }
  if (children.size() != conditionChildren + 2) {
    emitError(location) << "malformed conditional-expression inventory";
    return failure();
  }
  Type resultType;
  if (contextType) {
    auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
    if (semanticType && isa<semantic::NullType>(semanticType.getValue()))
      resultType = contextType;
  }
  if (!resultType) {
    FailureOr<Type> normalized = getNormalizedSemanticType(op);
    if (failed(normalized))
      return failure();
    resultType = *normalized;
  }

  ArrayRef<Operation *> conditions =
      ArrayRef<Operation *>(children).take_front(conditionChildren);
  Operation *trueExpression = children[conditionChildren];
  Operation *falseExpression = children[conditionChildren + 1];

  // bindInterfaceObjectCalls gives each generated instance test the call's
  // node ID. The copies of the receiver are one evaluation (25.9), including
  // any function in an index. Keep the value only for this dispatch.
  SmallVector<Operation *> captured;
  llvm::scope_exit clear([&] {
    for (Operation *receiver : captured)
      expressionCaptures.erase(receiver);
  });
  auto node = op->getAttr("node_id");
  auto receiverOf = [&](Operation *condition) -> Operation * {
    if (!node || condition->getAttr("node_id") != node ||
        !isa<semantic::SVBinaryExpressionOp>(condition))
      return nullptr;
    auto operands = getChildren(condition);
    if (operands.size() != 2 ||
        !isa<semantic::SVArbitrarySymbolExpressionOp>(operands.back()))
      return nullptr;
    auto type = operands.front()->getAttrOfType<TypeAttr>("semantic_type");
    return type && isa<semantic::VirtualInterfaceType>(type.getValue())
               ? operands.front()
               : nullptr;
  };
  if (Operation *receiver = receiverOf(conditions.front());
      receiver && !expressionCaptures.contains(receiver)) {
    auto value = lowerExpression(receiver);
    if (failed(value))
      return failure();
    op.walk([&](semantic::SVBinaryExpressionOp test) {
      if (Operation *copy = receiverOf(test))
        if (expressionCaptures.try_emplace(copy, *value).second)
          captured.push_back(copy);
    });
  }

  // An unknown condition has to merge both arm values, but each arm is lowered
  // exactly once and the ambiguous path routes through the same blocks. Giving
  // the ambiguous case its own copy of both arms doubles the work per nesting
  // level, so a chain of N conditionals costs 2^N.
  Block *trueBlock = addBlock();
  Block *falseBlock = addBlock();
  Block *ambiguousBlock = addBlock();
  Block *mergeBlock = addBlock();
  Type predicateType = sim::LogicType::get(function.getContext(), 1);
  Type i1Type = builder.getI1Type();
  // trueBlock(ambiguous), falseBlock(trueArmValue, ambiguous). The saved true
  // value is only meaningful when the ambiguous flag is set.
  trueBlock->addArgument(i1Type, location);
  falseBlock->addArgument(resultType, location);
  falseBlock->addArgument(i1Type, location);
  ambiguousBlock->addArgument(resultType, location);
  ambiguousBlock->addArgument(resultType, location);
  mergeBlock->addArgument(resultType, location);

  Value sawUnknown = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  // Placeholder for the true-arm slot on the paths that never evaluate it.
  Value unusedArm = createDefaultValue(builder, location, resultType);
  if (!unusedArm)
    return failure();
  Value notAmbiguous = arith::ConstantOp::create(builder, location, i1Type,
                                                 builder.getBoolAttr(false));
  size_t childIndex = 0;
  for (size_t conditionIndex = 0; conditionIndex < op.getConditionCount();
       ++conditionIndex) {
    Operation *expression = conditions[childIndex++];
    FailureOr<Value> input = lowerExpression(expression);
    if (failed(input))
      return failure();
    FailureOr<Value> predicate;
    if (patternFlags[conditionIndex]) {
      Operation *pattern = conditions[childIndex++];
      FailureOr<Value> matched =
          lowerPattern(*input, pattern, semantic::SVCaseCondition::Normal);
      if (failed(matched))
        return failure();
      predicate =
          conditionalPredicate(*matched, getSemanticLocation(expression));
    } else {
      predicate = conditionalPredicate(*input, getSemanticLocation(expression));
    }
    if (failed(predicate))
      return failure();

    Value known = splitKnownBits(*predicate, location).second;
    Value isTrue =
        sim::SimLogicIsTrueOp::create(builder, getSemanticLocation(expression),
                                      builder.getI1Type(), *predicate);
    Value isFalse = arith::AndIOp::create(
        builder, getSemanticLocation(expression), known,
        arith::XOrIOp::create(
            builder, getSemanticLocation(expression), isTrue,
            arith::ConstantOp::create(builder, getSemanticLocation(expression),
                                      builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    sawUnknown = arith::OrIOp::create(
        builder, getSemanticLocation(expression), sawUnknown,
        arith::XOrIOp::create(
            builder, getSemanticLocation(expression), known,
            arith::ConstantOp::create(builder, getSemanticLocation(expression),
                                      builder.getI1Type(),
                                      builder.getBoolAttr(true))));

    Block *nonFalse = addBlock();
    cf::CondBranchOp::create(builder, getSemanticLocation(expression), isFalse,
                             falseBlock, ValueRange{unusedArm, notAmbiguous},
                             nonFalse, ValueRange{});
    setCurrent(nonFalse);
    if (conditionIndex + 1 != op.getConditionCount())
      continue;
    // Both the known-true and the ambiguous case start by evaluating the true
    // arm; the flag decides whether the false arm follows and merges.
    cf::BranchOp::create(builder, getSemanticLocation(expression), trueBlock,
                         ValueRange{sawUnknown});
  }

  auto lowerArm = [&](Operation *expression) -> FailureOr<Value> {
    if (isa<semantic::SVNullLiteralOp>(expression)) {
      // The missing arm of an interface dispatch is fatal when executed
      // (25.9). Constraints check the same arm under their own guards.
      if (sim::has<sim::metadata::RandomEvaluationError>(expression) &&
          !expression->getParentOfType<semantic::SVConstraintListOp>())
        return emitNullVirtualInterfaceAccess(resultType, location);
      Value value = createDefaultValue(builder, getSemanticLocation(expression),
                                       resultType);
      return value ? FailureOr<Value>(value) : FailureOr<Value>(failure());
    }
    // Both arms are context-determined operands of the conditional, so a
    // widening conversion follows the signedness of the result rather than of
    // the arm itself (IEEE 1800-2017 11.8.2).
    FailureOr<Value> value = lowerContextDeterminedExpression(expression);
    if (failed(value))
      return failure();
    return convert(*value, resultType, isSignedNode(expression),
                   getSemanticLocation(expression), isSignedNode(op));
  };

  setCurrent(trueBlock);
  FailureOr<Value> trueResult = lowerArm(trueExpression);
  if (failed(trueResult))
    return failure();
  // Known-true takes this value; ambiguous carries it into the false arm.
  cf::CondBranchOp::create(builder, getSemanticLocation(trueExpression),
                           trueBlock->getArgument(0), falseBlock,
                           ValueRange{*trueResult, trueBlock->getArgument(0)},
                           mergeBlock, ValueRange{*trueResult});

  setCurrent(falseBlock);
  FailureOr<Value> falseResult = lowerArm(falseExpression);
  if (failed(falseResult))
    return failure();
  cf::CondBranchOp::create(builder, getSemanticLocation(falseExpression),
                           falseBlock->getArgument(1), ambiguousBlock,
                           ValueRange{falseBlock->getArgument(0), *falseResult},
                           mergeBlock, ValueRange{*falseResult});

  setCurrent(ambiguousBlock);
  Type i1 = builder.getI1Type();
  Value ambiguousCondition = sim::SimLogicConstantOp::create(
      builder, location, predicateType, builder.getIntegerAttr(i1, 0),
      builder.getIntegerAttr(i1, 1));
  FailureOr<Value> merged = mergeConditionalValues(
      ambiguousCondition, ambiguousBlock->getArgument(0),
      ambiguousBlock->getArgument(1), resultType, location);
  if (failed(merged))
    return failure();
  cf::BranchOp::create(builder, location, mergeBlock, ValueRange{*merged});

  setCurrent(mergeBlock);
  return mergeBlock->getArgument(0);
}

FailureOr<Value> UnitLowering::compareFloatMember(
    Value selector, Value candidate, bool signedCandidate,
    arith::CmpIPredicate integerPredicate, Location location) {
  auto selectorType = dyn_cast<FloatType>(selector.getType());
  if (!selectorType) {
    emitError(location) << "float member comparison has no float selector";
    return failure();
  }
  // IEEE 1800-2017 11.3.1: an expression is real when either operand is, so a
  // shortreal selector still compares a real bound in double precision.
  Type comparisonType = selectorType;
  if (auto candidateType = dyn_cast<FloatType>(candidate.getType());
      candidateType && candidateType.getWidth() > selectorType.getWidth())
    comparisonType = candidateType;
  FailureOr<Value> comparisonSelector =
      convert(selector, comparisonType, false, location);
  FailureOr<Value> comparisonCandidate =
      convert(candidate, comparisonType, signedCandidate, location);
  if (failed(comparisonSelector) || failed(comparisonCandidate))
    return failure();
  arith::CmpFPredicate predicate = arith::CmpFPredicate::OEQ;
  switch (integerPredicate) {
  case arith::CmpIPredicate::sge:
  case arith::CmpIPredicate::uge:
    predicate = arith::CmpFPredicate::OGE;
    break;
  case arith::CmpIPredicate::sle:
  case arith::CmpIPredicate::ule:
    predicate = arith::CmpFPredicate::OLE;
    break;
  default:
    break;
  }
  return arith::CmpFOp::create(builder, location, predicate,
                               *comparisonSelector, *comparisonCandidate)
      .getResult();
}

FailureOr<std::pair<Value, Value>>
UnitLowering::lowerToleranceBounds(semantic::SVValueRangeExpressionOp range,
                                   Location location) {
  SmallVector<Operation *> endpoints = getChildren(range);
  if (endpoints.size() != 2) {
    emitError(location) << "malformed inside range inventory";
    return failure();
  }
  return lowerToleranceBounds(endpoints[0], endpoints[1], range.getRangeKind(),
                              location);
}

FailureOr<std::pair<Value, Value>> UnitLowering::lowerToleranceBounds(
    Operation *centerNode, Operation *toleranceNode,
    semantic::SVValueRangeKind kind, Location location) {
  // IEEE 1800-2023 11.4.13: [A +/- B] spans A -/+ type(A)'(B), and [A +%- B]
  // spans A -/+ type(A)'(A*B/100.0). An integral A truncates a real
  // tolerance instead of rounding it.
  FailureOr<Type> centerType = getNormalizedSemanticType(centerNode);
  FailureOr<Value> center = lowerExpression(centerNode);
  FailureOr<Value> tolerance = lowerExpression(toleranceNode);
  if (failed(centerType) || failed(center) || failed(tolerance))
    return failure();
  bool centerSigned = isSignedNode(centerNode);
  Value amount = *tolerance;
  bool amountSigned = isSignedNode(toleranceNode);
  Type f64 = builder.getF64Type();
  if (kind == semantic::SVValueRangeKind::RelativeTolerance) {
    FailureOr<Value> realCenter = convert(*center, f64, centerSigned, location);
    FailureOr<Value> percent = convert(amount, f64, amountSigned, location);
    if (failed(realCenter) || failed(percent))
      return failure();
    Value hundred = arith::ConstantOp::create(builder, location,
                                              builder.getF64FloatAttr(100.0));
    amount = arith::DivFOp::create(
        builder, location,
        arith::MulFOp::create(builder, location, *realCenter, *percent),
        hundred);
    amountSigned = true;
  }
  bool realCenter = isa<FloatType>((*center).getType());
  if (!realCenter && isa<FloatType>(amount.getType())) {
    FailureOr<Value> real = convert(amount, f64, amountSigned, location);
    if (failed(real))
      return failure();
    amount = truncateReal(*real, location);
  }
  FailureOr<Value> step =
      convert(amount, *centerType, amountSigned, location, centerSigned);
  if (failed(step))
    return failure();
  if (realCenter)
    return std::pair<Value, Value>(
        arith::SubFOp::create(builder, location, *center, *step),
        arith::AddFOp::create(builder, location, *center, *step));
  FailureOr<Value> base = toPackedScalar(*center, location);
  FailureOr<Value> offset = toPackedScalar(*step, location);
  if (failed(base) || failed(offset))
    return failure();
  if (isa<sim::LogicType>((*base).getType()))
    return std::pair<Value, Value>(
        sim::SimLogicBinaryOp::create(builder, location, (*base).getType(),
                                      sim::BinaryKind::Sub, *base, *offset),
        sim::SimLogicBinaryOp::create(builder, location, (*base).getType(),
                                      sim::BinaryKind::Add, *base, *offset));
  return std::pair<Value, Value>(
      arith::SubIOp::create(builder, location, *base, *offset),
      arith::AddIOp::create(builder, location, *base, *offset));
}

FailureOr<std::pair<Value, Value>>
UnitLowering::lowerCoverageToleranceBounds(Operation *centerNode,
                                           Operation *toleranceNode,
                                           semantic::SVValueRangeKind kind) {
  Location location = getSemanticLocation(centerNode);
  FailureOr<std::pair<Value, Value>> bounds =
      lowerToleranceBounds(centerNode, toleranceNode, kind, location);
  if (failed(bounds))
    return failure();
  auto [low, high] = *bounds;
  Value descending;
  if (isa<FloatType>(low.getType())) {
    descending = arith::CmpFOp::create(builder, location,
                                       arith::CmpFPredicate::OLT, high, low);
  } else {
    unsigned width = *sim::getPackedWidth(low.getType());
    auto integer = builder.getIntegerType(width);
    if (isa<IntegerType>(low.getType())) {
      // Two-state execution keeps the unknown bits a bound spells. The A*B of
      // a relative tolerance is real, where an X or Z bit of B reads as zero.
      bool unknown = false;
      for (Operation *operand : {centerNode, toleranceNode}) {
        if (operand == toleranceNode &&
            kind == semantic::SVValueRangeKind::RelativeTolerance)
          continue;
        FailureOr<Type> type = getNormalizedSemanticType(operand);
        if (failed(type))
          return failure();
        std::optional<unsigned> operandWidth = sim::getPackedWidth(*type);
        if (!operandWidth)
          continue;
        FailureOr<std::optional<TwoStatePattern>> pattern =
            getTwoStatePattern(operand, *operandWidth);
        if (failed(pattern))
          return failure();
        unknown |= pattern->has_value();
      }
      if (unknown) {
        Value bound = sim::SimLogicConstantOp::create(
            builder, location,
            sim::LogicType::get(function.getContext(), width),
            builder.getIntegerAttr(integer, APInt::getZero(width)),
            builder.getIntegerAttr(integer, APInt::getAllOnes(width)));
        return std::pair<Value, Value>(bound, bound);
      }
    }
    // Bounds with unknown bits are X as a whole, so their order is irrelevant.
    auto bits = [&](Value bound) -> Value {
      if (isa<IntegerType>(bound.getType()))
        return bound;
      return sim::SimLogicToBitsOp::create(builder, location, integer, bound);
    };
    Value highBits = bits(high);
    Value lowBits = bits(low);
    descending = arith::CmpIOp::create(builder, location,
                                       isSignedNode(centerNode)
                                           ? arith::CmpIPredicate::slt
                                           : arith::CmpIPredicate::ult,
                                       highBits, lowBits);
  }
  Value first =
      arith::SelectOp::create(builder, location, descending, high, low);
  Value last =
      arith::SelectOp::create(builder, location, descending, low, high);
  return std::pair<Value, Value>(first, last);
}

FailureOr<std::optional<Value>> lowerTwoStatePatternComparison(
    OpBuilder &builder, Value value, Operation *pattern, sim::CompareKind kind,
    function_ref<FailureOr<Value>()> lowerPattern) {
  auto type = dyn_cast<IntegerType>(value.getType());
  if (!type ||
      (kind != sim::CompareKind::WildEq && kind != sim::CompareKind::WildNe &&
       kind != sim::CompareKind::CaseZEq && kind != sim::CompareKind::CaseXZEq))
    return std::optional<Value>{};
  FailureOr<std::optional<TwoStatePattern>> parsed =
      getTwoStatePattern(pattern, type.getWidth());
  if (failed(parsed))
    return failure();
  if (!*parsed)
    return std::optional<Value>{};
  const TwoStatePattern &bits = **parsed;
  Location location = getSemanticLocation(pattern);
  APInt wildcard = kind == sim::CompareKind::CaseZEq ? bits.value & bits.unknown
                                                     : bits.unknown;
  // IEEE 1800-2023 12.5.1: only z is a do-not-care in casez. An x item bit
  // compares literally, and no two-state selector bit equals x, so the item
  // never matches rather than matching a projected zero.
  if (kind == sim::CompareKind::CaseZEq && !(bits.unknown & ~wildcard).isZero())
    return std::optional<Value>{arith::ConstantOp::create(
        builder, location, builder.getI1Type(),
        builder.getIntegerAttr(builder.getI1Type(), 0))};
  if (wildcard.isZero())
    return std::optional<Value>{};
  auto constant = [&](const APInt &planes) {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, planes));
  };
  Value masked =
      arith::AndIOp::create(builder, location, value, constant(~wildcard));
  Value expected;
  if ((bits.dynamic & ~wildcard).isZero()) {
    expected = constant(bits.value & ~bits.unknown & ~wildcard);
  } else {
    // A non-constant operand supplies its bits at run time (11.4.6): mask the
    // retained wildcard positions out of its value as well.
    FailureOr<Value> runtime = lowerPattern();
    if (failed(runtime))
      return failure();
    if ((*runtime).getType() != type) {
      emitError(location) << "wildcard pattern operand does not normalize to "
                             "the compared type";
      return failure();
    }
    expected =
        arith::AndIOp::create(builder, location, *runtime, constant(~wildcard));
  }
  Value compared = arith::CmpIOp::create(
      builder, location,
      kind == sim::CompareKind::WildNe ? arith::CmpIPredicate::ne
                                       : arith::CmpIPredicate::eq,
      masked, expected);
  return std::optional<Value>{compared};
}

Value UnitLowering::readElement(Value collection, Value index,
                                Location location) {
  if (auto type = dyn_cast<sim::AssocArrayType>(collection.getType()))
    return sim::SimAssocReadOp::create(builder, location, type.getElementType(),
                                       collection, index,
                                       /*quiet=*/readsSpeculatively);
  auto dynamic = dyn_cast<sim::DynamicArrayType>(collection.getType());
  Type type = dynamic
                  ? dynamic.getElementType()
                  : cast<sim::QueueType>(collection.getType()).getElementType();
  return sim::SimContainerReadOp::create(builder, location, type, collection,
                                         index);
}

FailureOr<SmallVector<Value>> UnitLowering::lowerElementLoop(
    Value collection, ValueRange initial, Location location,
    function_ref<FailureOr<SmallVector<Value>>(Value, ValueRange)> body) {
  auto associative = dyn_cast<sim::AssocArrayType>(collection.getType());
  SmallVector<Value> entry;
  Value count;
  if (associative) {
    auto first = traverseAssoc(
        collection,
        createDefaultValue(builder, location, associative.getKeyType()), 1,
        /*endpoint=*/true, location);
    if (failed(first))
      return failure();
    entry = {first->first, first->second};
  } else {
    count = sim::SimContainerSizeOp::create(builder, location,
                                            builder.getI64Type(), collection);
    entry = {arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                       builder.getI64IntegerAttr(0))};
  }
  unsigned position = entry.size();
  llvm::append_range(entry, initial);
  Block *header = addBlock();
  for (Value value : entry)
    header->addArgument(value.getType(), location);
  Block *element = addBlock();
  Block *exit = addBlock();
  for (Value value : initial)
    exit->addArgument(value.getType(), location);
  cf::BranchOp::create(builder, location, header, entry);
  setCurrent(header);
  Value index = header->getArgument(0);
  ValueRange carried = header->getArguments().drop_front(position);
  Value more = associative ? Value(header->getArgument(1))
                           : arith::CmpIOp::create(builder, location,
                                                   arith::CmpIPredicate::ult,
                                                   index, count)
                                 .getResult();
  cf::CondBranchOp::create(builder, location, more, element, ValueRange{}, exit,
                           carried);
  setCurrent(element);
  FailureOr<SmallVector<Value>> results = body(index, carried);
  if (failed(results))
    return failure();
  SmallVector<Value> next;
  if (associative) {
    auto following =
        traverseAssoc(collection, index, 1, /*endpoint=*/false, location);
    if (failed(following))
      return failure();
    next = {following->first, following->second};
  } else {
    next = {arith::AddIOp::create(
        builder, location, index,
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(1)))};
  }
  llvm::append_range(next, *results);
  cf::BranchOp::create(builder, location, header, next);
  setCurrent(exit);
  return SmallVector<Value>(exit->getArguments());
}

FailureOr<Value> UnitLowering::foldSingularValues(
    Value member, Value initial, Location location,
    function_ref<FailureOr<Value>(Value, Value)> body) {
  Value accumulated = initial;
  auto descend = [&](Value element) -> LogicalResult {
    FailureOr<Value> next =
        foldSingularValues(element, accumulated, location, body);
    if (failed(next))
      return failure();
    accumulated = *next;
    return success();
  };
  // An assertion samples an array of state element by element.
  if (auto reference = dyn_cast<sim::RefType>(member.getType()))
    if (auto array =
            dyn_cast<sim::UnpackedArrayType>(reference.getElementType())) {
      unsigned count = sim::getAggregateNumElements(array);
      Type element =
          sim::RefType::get(function.getContext(), array.getElementType());
      for (unsigned index = 0; index < count; ++index) {
        Value position = arith::ConstantOp::create(
            builder, location, builder.getI64Type(),
            builder.getI64IntegerAttr(
                std::min(array.getLeft(), array.getRight()) + index));
        FailureOr<Value> loaded =
            loadReference(sim::SimRefArrayElementOp::create(
                              builder, location, element, member, position),
                          location);
        if (failed(loaded) || failed(descend(*loaded)))
          return failure();
      }
      return accumulated;
    }
  if (auto array = dyn_cast<sim::UnpackedArrayType>(member.getType())) {
    unsigned count = sim::getAggregateNumElements(array);
    for (unsigned index = 0; index < count; ++index)
      if (failed(descend(sim::SimAggregateExtractOp::create(
              builder, location, array.getElementType(), member, index))))
        return failure();
    return accumulated;
  }
  // Only the run knows how many elements the other arrays have.
  if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
          member.getType())) {
    auto results = lowerElementLoop(
        member, accumulated, location,
        [&](Value index, ValueRange carried) -> FailureOr<SmallVector<Value>> {
          FailureOr<Value> next =
              foldSingularValues(readElement(member, index, location),
                                 carried.front(), location, body);
          if (failed(next))
            return failure();
          return SmallVector<Value>{*next};
        });
    if (failed(results))
      return failure();
    return results->front();
  }
  return body(accumulated, member);
}

FailureOr<Value> UnitLowering::lowerSequenceMatch(Value value, Value unknown,
                                                  Value collection,
                                                  bool signExtend,
                                                  bool possible,
                                                  Location location) {
  auto type = cast<IntegerType>(value.getType());
  auto constant = [&](const APInt &bits) -> Value {
    auto integer = builder.getIntegerType(bits.getBitWidth());
    return arith::ConstantOp::create(builder, location, integer,
                                     builder.getIntegerAttr(integer, bits));
  };
  return foldSingularValues(
      collection, constant(APInt(1, 0)), location,
      [&](Value carried, Value element) -> FailureOr<Value> {
        auto planes = elementPlanes(element, location);
        if (failed(planes))
          return failure();
        auto bits =
            convert(planes->first, type, signExtend, location, signExtend);
        if (failed(bits))
          return failure();
        Value different =
            arith::XOrIOp::create(builder, location, value, *bits);
        // An unknown bit of the value differs from every known one.
        Value known =
            arith::XOrIOp::create(builder, location, unknown,
                                  constant(APInt::getAllOnes(type.getWidth())));
        different = possible ? Value(arith::AndIOp::create(builder, location,
                                                           different, known))
                             : Value(arith::OrIOp::create(builder, location,
                                                          different, unknown));
        if (planes->second) {
          auto wild =
              convert(planes->second, type, signExtend, location, signExtend);
          if (failed(wild))
            return failure();
          Value compared = arith::XOrIOp::create(
              builder, location, *wild,
              constant(APInt::getAllOnes(type.getWidth())));
          different =
              arith::AndIOp::create(builder, location, different, compared);
        }
        Value equal = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, different,
            constant(APInt::getZero(type.getWidth())));
        return arith::OrIOp::create(builder, location, carried, equal)
            .getResult();
      });
}

FailureOr<std::pair<Value, Value>>
UnitLowering::elementPlanes(Value element, Location location) {
  FailureOr<Value> scalar = toPackedScalar(element, location);
  if (failed(scalar))
    return failure();
  auto logic = dyn_cast<sim::LogicType>(scalar->getType());
  if (!logic)
    return std::pair<Value, Value>{*scalar, Value{}};
  auto type = builder.getIntegerType(logic.getWidth());
  Value bits = sim::SimLogicToBitsOp::create(builder, location, type, *scalar);
  Value restored =
      sim::SimLogicFromBitsOp::create(builder, location, logic, bits);
  return std::pair<Value, Value>{
      bits, sim::SimLogicCaseDifferenceMaskOp::create(builder, location, type,
                                                      *scalar, restored)};
}

Value UnitLowering::createNullMember(Operation *member, Type selectorType) {
  if (!isa<semantic::SVNullLiteralOp>(member))
    return {};
  return createNullValue(builder, getSemanticLocation(member), selectorType);
}

FailureOr<Value> UnitLowering::lowerInside(semantic::SVInsideExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (auto match = sim::get<sim::metadata::RandomSequenceMatch>(op)) {
    if (children.size() != 3)
      return failure();
    auto value = lowerExpression(children[0]);
    auto unknown = lowerExpression(children[1]);
    auto collection = lowerExpression(children[2]);
    if (failed(value) || failed(unknown) || failed(collection))
      return failure();
    int64_t flags = match.getInt();
    return lowerSequenceMatch(*value, *unknown, *collection, flags & 1,
                              flags & 2, location);
  }
  if (children.empty() ||
      children.size() != static_cast<size_t>(1 + op.getItemCount())) {
    emitError(location) << "malformed inside item inventory";
    return failure();
  }
  FailureOr<Value> loweredSelector = lowerExpression(children.front());
  if (failed(loweredSelector))
    return failure();
  bool stringSelector = isa<sim::StringType>((*loweredSelector).getType());
  // IEEE 1800-2017 11.4.13: `inside` compares nonintegral expressions with the
  // equality operator, and 11.3.1 gives the operator real operands. A
  // floating-point selector therefore keeps its own type instead of being
  // forced through a packed scalar.
  bool floatSelector = isa<FloatType>((*loweredSelector).getType());
  Value selector = *loweredSelector;
  // A handle or an event equals another one that names the same object.
  bool handleSelector = !stringSelector && !floatSelector &&
                        !sim::getPackedScalarType(selector.getType());
  if (!stringSelector && !floatSelector && !handleSelector) {
    FailureOr<Value> scalarSelector = toPackedScalar(selector, location);
    if (failed(scalarSelector))
      return failure();
    selector = *scalarSelector;
  }
  bool logic = isa<sim::LogicType>(selector.getType());
  Value matched;
  if (logic) {
    auto i1 = builder.getI1Type();
    matched = sim::SimLogicConstantOp::create(
        builder, location, sim::LogicType::get(function.getContext(), 1),
        builder.getIntegerAttr(i1, 0), builder.getIntegerAttr(i1, 0));
  } else {
    matched = arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(false));
  }

  auto combine = [&](Value lhs, Value rhs, bool conjunction,
                     Location itemLocation) -> Value {
    if (logic)
      return sim::SimLogicLogicalOp::create(
          builder, itemLocation, sim::LogicType::get(function.getContext(), 1),
          conjunction ? sim::LogicalKind::And : sim::LogicalKind::Or, lhs, rhs);
    return conjunction
               ? Value(arith::AndIOp::create(builder, itemLocation, lhs, rhs))
               : Value(arith::OrIOp::create(builder, itemLocation, lhs, rhs));
  };
  auto compare = [&](Value candidate, sim::CompareKind logicKind,
                     arith::CmpIPredicate integerKind, Location itemLocation,
                     bool isSigned = false) -> FailureOr<Value> {
    if (floatSelector)
      return compareFloatMember(selector, candidate, isSigned, integerKind,
                                itemLocation);
    FailureOr<Value> normalized = convert(
        candidate, (*loweredSelector).getType(), isSigned, itemLocation);
    if (failed(normalized))
      return failure();
    if (stringSelector) {
      if (!isa<sim::StringType>((*normalized).getType())) {
        emitError(itemLocation)
            << "inside item does not normalize to the string selector type";
        return failure();
      }
      Value comparison = sim::SimStringCompareOp::create(
          builder, itemLocation, builder.getI32Type(), selector, *normalized,
          builder.getBoolAttr(false));
      Value zero =
          arith::ConstantOp::create(builder, itemLocation, builder.getI32Type(),
                                    builder.getI32IntegerAttr(0));
      return arith::CmpIOp::create(builder, itemLocation, integerKind,
                                   comparison, zero)
          .getResult();
    }
    if (handleSelector) {
      if (integerKind != arith::CmpIPredicate::eq) {
        emitError(itemLocation) << "a handle has no order for an inside range";
        return failure();
      }
      return conditionalEqual(selector, *normalized, selector.getType(),
                              itemLocation);
    }
    FailureOr<Value> scalar = toPackedScalar(*normalized, itemLocation);
    if (failed(scalar))
      return failure();
    if ((*scalar).getType() != selector.getType()) {
      emitError(itemLocation)
          << "inside item does not normalize to the selector type";
      return failure();
    }
    if (logic)
      return sim::SimLogicCompareOp::create(
                 builder, itemLocation,
                 sim::LogicType::get(function.getContext(), 1), logicKind,
                 selector, *scalar)
          .getResult();
    return arith::CmpIOp::create(builder, itemLocation, integerKind, selector,
                                 *scalar)
        .getResult();
  };
  // The operands have one common type (11.8.2, Table 11-21): the frontend has
  // converted all but the elements of arrays, which are signed if it is.
  bool signedSelector = isSignedNode(children.front());
  for (Operation *item : ArrayRef<Operation *>(children).drop_front()) {
    Location itemLocation = getSemanticLocation(item);
    auto pattern = lowerTwoStatePatternComparison(
        builder, selector, item, sim::CompareKind::WildEq,
        [&]() -> FailureOr<Value> {
          FailureOr<Value> candidate = lowerExpression(item);
          if (failed(candidate))
            return failure();
          FailureOr<Value> normalized = convert(
              *candidate, (*loweredSelector).getType(), false, itemLocation);
          if (failed(normalized))
            return failure();
          return toPackedScalar(*normalized, itemLocation);
        });
    if (failed(pattern))
      return failure();
    if (*pattern) {
      matched = combine(matched, **pattern, false, itemLocation);
      continue;
    }
    if (auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item)) {
      SmallVector<Operation *> endpoints = getChildren(item);
      if (endpoints.size() != 2) {
        emitError(itemLocation) << "malformed inside range inventory";
        return failure();
      }
      auto atLeast = [&](Value low) {
        return compare(
            low, signedSelector ? sim::CompareKind::SGE : sim::CompareKind::UGE,
            stringSelector || signedSelector ? arith::CmpIPredicate::sge
                                             : arith::CmpIPredicate::uge,
            itemLocation);
      };
      auto atMost = [&](Value high) {
        return compare(
            high,
            signedSelector ? sim::CompareKind::SLE : sim::CompareKind::ULE,
            stringSelector || signedSelector ? arith::CmpIPredicate::sle
                                             : arith::CmpIPredicate::ule,
            itemLocation);
      };
      if (range.getRangeKind() != semantic::SVValueRangeKind::Simple) {
        FailureOr<std::pair<Value, Value>> bounds =
            lowerToleranceBounds(range, itemLocation);
        if (failed(bounds))
          return failure();
        // The bounds are swapped as necessary (11.4.13): the ascending order
        // matches the range, and the other one is empty unless both bounds
        // are equal.
        auto [low, high] = *bounds;
        FailureOr<Value> aboveLow = atLeast(low);
        FailureOr<Value> belowHigh = atMost(high);
        FailureOr<Value> aboveHigh = atLeast(high);
        FailureOr<Value> belowLow = atMost(low);
        if (failed(aboveLow) || failed(belowHigh) || failed(aboveHigh) ||
            failed(belowLow))
          return failure();
        Value ascending = combine(*aboveLow, *belowHigh, true, itemLocation);
        Value descending = combine(*aboveHigh, *belowLow, true, itemLocation);
        matched = combine(matched,
                          combine(ascending, descending, false, itemLocation),
                          false, itemLocation);
        continue;
      }
      Value inRange;
      if (!isUnboundedEndpoint(endpoints[0])) {
        FailureOr<Value> lower = lowerExpression(endpoints[0]);
        if (failed(lower))
          return failure();
        FailureOr<Value> above = atLeast(*lower);
        if (failed(above))
          return failure();
        inRange = *above;
      }
      if (!isUnboundedEndpoint(endpoints[1])) {
        FailureOr<Value> upper = lowerExpression(endpoints[1]);
        if (failed(upper))
          return failure();
        FailureOr<Value> below = atMost(*upper);
        if (failed(below))
          return failure();
        inRange =
            inRange ? combine(inRange, *below, true, itemLocation) : *below;
      }
      if (!inRange) {
        emitError(itemLocation)
            << "inside range cannot have two unbounded endpoints";
        return failure();
      }
      matched = combine(matched, inRange, false, itemLocation);
      continue;
    }
    // A real operand converts each integral one from its own type (11.8.2).
    bool signedElement =
        floatSelector ? hasSignedElements(item) : signedSelector;
    Value null = createNullMember(item, selector.getType());
    FailureOr<Value> candidate =
        null ? FailureOr<Value>(null) : lowerExpression(item);
    if (failed(candidate))
      return failure();
    FailureOr<Value> next = foldSingularValues(
        *candidate, matched, itemLocation,
        [&](Value accumulated, Value value) -> FailureOr<Value> {
          FailureOr<Value> equal =
              compare(value, sim::CompareKind::WildEq, arith::CmpIPredicate::eq,
                      itemLocation, signedElement);
          if (failed(equal))
            return failure();
          return combine(accumulated, *equal, false, itemLocation);
        });
    if (failed(next))
      return failure();
    matched = *next;
  }
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  return convert(matched, *resultType, false, location);
}

} // namespace talos::simlowering
