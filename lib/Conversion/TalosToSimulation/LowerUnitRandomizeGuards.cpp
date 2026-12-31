//===- LowerUnitRandomizeGuards.cpp - randomize() fallback guards ---------===//
//
// The fallback program of one randomize() call: the guard prefixes of its
// constraints, the priority inputs they read, and the safe evaluation of
// constraint expressions (value, validity, random inputs and errors).
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"
#include "RandomArithmetic.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Support/SaveAndRestore.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {
FailureOr<RandomizeLowering::SafeConstraintValue>
RandomizeLowering::safeQueueIndexValue(Operation *index, Value queue) {
  Value size = sim::SimContainerSizeOp::create(builder, location, i64, queue);
  Value last = arith::SubIOp::create(builder, location, size, constant64(1));
  if (isUnboundedEndpoint(index)) {
    Value valid = guardConstant(true);
    Value empty = constantAssignment64(0);
    return SafeConstraintValue{last,  valid, guardConstant(false),
                               empty, empty, valid};
  }
  // The same index means another element in another queue.
  SafeValueScope scope(*this);
  llvm::SaveAndRestore placeholder(unit.unboundedPlaceholder, last);
  return safeConstraintValue(index);
}

/// The guards that may exclude `expression` from the evaluation of its
/// constraint in the call `randomize`, each with the value that includes it
/// (IEEE 1800-2023 18.5.12). The first operand of a guarded form is the guard,
/// which that form always evaluates.
static SmallVector<std::pair<Operation *, bool>>
getGuards(Operation *expression, Operation *randomize) {
  SmallVector<std::pair<Operation *, bool>> guards;
  Operation *child = expression;
  for (Operation *parent = child->getParentOp(); parent && parent != randomize;
       child = parent, parent = parent->getParentOp()) {
    bool alternative = false;
    if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(parent)) {
      switch (binary.getOperatorKind()) {
      case semantic::SVBinaryOperator::LogicalOr:
        alternative = true;
        break;
      case semantic::SVBinaryOperator::LogicalAnd:
      case semantic::SVBinaryOperator::LogicalImplication:
        break;
      default:
        continue;
      }
    } else if (!isa<semantic::SVImplicationConstraintOp,
                    semantic::SVConditionalConstraintOp,
                    semantic::SVConditionalExpressionOp>(parent)) {
      continue;
    }
    SmallVector<Operation *> children = getChildren(parent);
    if (child == children.front())
      continue;
    if (isa<semantic::SVConditionalConstraintOp,
            semantic::SVConditionalExpressionOp>(parent))
      alternative = child == children.back() && children.size() > 2;
    guards.push_back({children.front(), !alternative});
  }
  return guards;
}

bool RandomizeLowering::reportsSameReads(Operation *reader,
                                         Operation *expression) {
  if (!reader || reader == expression)
    return true;
  auto guards = getGuards(reader, op);
  auto others = getGuards(expression, op);
  if (llvm::equal(guards, others, [&](const auto &guard, const auto &other) {
        return guard.second == other.second &&
               arithmetic->canonical(guard.first) ==
                   arithmetic->canonical(other.first);
      }))
    return true;
  return !expression
              ->walk([](semantic::SVElementSelectExpressionOp select) {
                auto type = queryNormalizedSemanticType(
                    getChildren(select.getOperation()).front());
                return succeeded(type) && isa<sim::AssocArrayType>(*type)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted();
}

/// A placeholder for a constraint arm whose value is never observed, without
/// allocating containers or events.
static Value createUnusedValue(OpBuilder &builder, Location location,
                               Type type) {
  if (sim::isAggregateType(type))
    return sim::SimAggregateDefaultOp::create(builder, location, type);
  if (isa<sim::EventType>(type))
    return sim::SimEventNullOp::create(builder, location, type);
  return createDefaultValue(builder, location, type);
}

/// Whether a value of `type`, or an element of it, can be x or z.
static bool hasFourStateBits(Type type) {
  while (Type element =
             TypeSwitch<Type, Type>(type)
                 .Case<sim::DynamicArrayType, sim::QueueType,
                       sim::AssocArrayType, sim::UnpackedArrayType>(
                     [](auto array) { return array.getElementType(); })
                 .Default(Type{}))
    type = element;
  return sim::containsFourStateLeaf(type);
}

/// Whether the value of an operand of `expression` is no operand of the
/// constraint. A function reads the x and z bits of its arguments as they are,
/// and what it computes from them does not count, only what it returns (IEEE
/// 1800-2023 18.5.11). A conversion to two states takes them as 0 (6.11.2), and
/// a selection leaves out bits.
static bool consumesOperands(Operation *expression) {
  if (sim::has<sim::metadata::RandomArithmeticNode>(expression))
    return false;
  if (sim::has<sim::metadata::RandomNativeFunction>(expression) ||
      sim::has<sim::metadata::RandomFunctionExpression>(expression) ||
      sim::has<sim::metadata::RandomEvaluationInputs>(expression) ||
      isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(expression))
    return true;
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression))
    return !call.getIsSystemCall() || (call.getCalleeName() != "$signed" &&
                                       call.getCalleeName() != "$unsigned");
  if (!isa<semantic::SVConversionExpressionOp>(expression))
    return false;
  auto input = queryNormalizedSemanticType(getChildren(expression).front());
  auto result = queryNormalizedSemanticType(expression);
  return succeeded(input) && succeeded(result) && hasFourStateBits(*input) &&
         !hasFourStateBits(*result);
}

/// Whether the value of `expression` is one that a constraint reads, rather
/// than what an operator makes of such values.
static bool isRead(Operation *expression) {
  if (sim::has<sim::metadata::RandomArithmeticNode>(expression))
    return false;
  // An index can be a literal with an x or z.
  if (auto spelling = getConstantSpelling(expression))
    return spelling->find_first_of("xXzZ?") != StringRef::npos;
  if (isa<semantic::SVConversionExpressionOp>(expression))
    return sim::has<sim::metadata::RandomFunctionExpression>(expression) ||
           sim::has<sim::metadata::RandomEvaluationInputs>(expression);
  return consumesOperands(expression) ||
         !isa<semantic::SVBinaryExpressionOp, semantic::SVUnaryExpressionOp,
              semantic::SVConditionalExpressionOp,
              semantic::SVConcatenationExpressionOp,
              semantic::SVReplicationExpressionOp,
              semantic::SVInsideExpressionOp, semantic::SVCallExpressionOp>(
             expression);
}

FailureOr<Value> RandomizeLowering::isKnown(Value value) {
  Type type = value.getType();
  if (!hasFourStateBits(type))
    return guardConstant(true);
  auto fold = [&](Value earlier, Value element) -> FailureOr<Value> {
    FailureOr<Value> known = isKnown(element);
    return succeeded(known) ? FailureOr<Value>(guardAnd(earlier, *known))
                            : FailureOr<Value>(failure());
  };
  if (isa<sim::UnpackedStructType>(type)) {
    Value result = guardConstant(true);
    for (unsigned field = 0, end = sim::getAggregateNumElements(type);
         field != end; ++field) {
      auto next = fold(result, sim::SimAggregateExtractOp::create(
                                   builder, location,
                                   sim::getAggregateElementType(type, field),
                                   value, field));
      if (failed(next))
        return failure();
      result = *next;
    }
    return result;
  }
  // No operator has an unpacked union as its operand.
  if (isa<sim::UnpackedUnionType>(type))
    return guardConstant(true);
  if (!sim::getPackedScalarType(type) && !getIntegralRandomWidth(type))
    return unit.foldSingularValues(value, guardConstant(true), location, fold);
  auto scalar = toRandomScalar(value, location);
  if (failed(scalar))
    return failure();
  auto logic = cast<sim::LogicType>(scalar->getType());
  Type bitsType = builder.getIntegerType(logic.getWidth());
  Value bits =
      sim::SimLogicToBitsOp::create(builder, location, bitsType, *scalar);
  Value restored =
      sim::SimLogicFromBitsOp::create(builder, location, logic, bits);
  return sim::SimLogicCompareOp::create(builder, location, builder.getI1Type(),
                                        sim::CompareKind::CaseEq, *scalar,
                                        restored)
      .getResult();
}

bool RandomizeLowering::isStateTested(Operation *expression) {
  return !freezeSafeStateValues && !dependsOnCandidate(expression);
}

FailureOr<Value> RandomizeLowering::operandValid(SafeConstraintValue operand) {
  if (!operand.untested || (operand.reader && isStateTested(operand.reader)))
    return operand.valid;
  FailureOr<Value> known = isKnown(operand.value);
  if (failed(known))
    return failure();
  Value valid = guardAnd(operand.valid, guardOr(operand.random, *known));
  // The test of an array is a loop. The other readers of the array share it.
  for (auto *values : {&safeStateValues, &safeRawStateValues})
    for (auto &[reader, safe] : *values)
      if (safe.untested && safe.value == operand.value &&
          safe.valid == operand.valid && safe.random == operand.random) {
        safe.valid = valid;
        safe.untested = false;
      }
  return valid;
}

FailureOr<Value> RandomizeLowering::readIsIncluded(Operation *expression) {
  llvm::SaveAndRestore arithmeticValues(preserveArithmeticSource, false);
  Value included = guardConstant(true);
  // Evaluate guards outer-to-inner using Figure 18-3 (IEEE 1800-2023 18.5.12):
  // 0 && R is 0 and 1 || R is 1, while an unresolved R leaves a conditional
  // constraint whose read is included.
  auto guards = getGuards(expression, op);
  for (auto [guard, expected] : llvm::reverse(guards)) {
    auto state = safeConstraintValue(guard);
    if (failed(state))
      return failure();
    auto eliminated = stateGuard(*state, !expected);
    if (failed(eliminated))
      return failure();
    included =
        guardAnd(included, guardAnd(state->valid, guardNot(*eliminated)));
  }
  return included;
}

FailureOr<RandomizeLowering::SafeConstraintValue>
RandomizeLowering::safeConstraintValue(Operation *expression) {
  // Every recursive evaluation appends straight-line values and guarded
  // reads followed by their merge blocks. Shared plane values therefore
  // dominate later uses in this evaluation. Start a fresh bank for the next
  // root: candidate bindings and enclosing control flow may have changed.
  if (safeEvaluationDepth++ == 0) {
    safeArithmeticValues.clear();
    safeRawArithmeticValues.clear();
  }
  auto finishEvaluation = llvm::scope_exit([&] { --safeEvaluationDepth; });
  // `$` within an index of a queue is the last index of that queue.
  if (isa<semantic::SVUnboundedLiteralOp>(expression) &&
      unit.unboundedPlaceholder) {
    Value valid = guardConstant(true);
    Value empty = constantAssignment64(0);
    return SafeConstraintValue{unit.unboundedPlaceholder,
                               valid,
                               guardConstant(false),
                               empty,
                               empty,
                               valid};
  }
  bool graphNode = arithmetic->isNode(expression);
  auto &graphValues =
      preserveArithmeticSource ? safeRawArithmeticValues : safeArithmeticValues;
  if (graphNode)
    if (auto found = graphValues.find(expression); found != graphValues.end())
      return found->second;
  bool candidate = dependsOnCandidate(expression);
  // Plane construction retains immutable source expressions. Reuse their
  // pre-solve captures by structural identity, including beneath a case or
  // wildcard comparison that needs the original X/Z symbols. Keep those
  // raw captures separate from normalized arithmetic values.
  Operation *stateKey = candidate ? nullptr : arithmetic->canonical(expression);
  auto &stateValues =
      preserveArithmeticSource ? safeRawStateValues : safeStateValues;
  if (stateKey)
    if (auto found = stateValues.find(stateKey);
        found != stateValues.end() &&
        reportsSameReads(found->second.reader, expression))
      return found->second;
  FailureOr<Type> resultType = getNormalizedSemanticType(expression);
  if (failed(resultType))
    return failure();
  if (sim::has<sim::metadata::RandomObjectIndex>(expression)) {
    auto object = randomObjectPosition(expression);
    if (failed(object))
      return failure();
    SafeConstraintValue safe = object->handle;
    safe.value = object->found;
    if (auto bit = sim::get<sim::metadata::RandomObjectIndexBit>(expression)) {
      Value position = object->position;
      if (int64_t shift = bit.getInt())
        position = arith::ShRUIOp::create(
            builder, location, position,
            arith::ConstantOp::create(builder, location,
                                      builder.getI32IntegerAttr(shift)));
      safe.value = arith::TruncIOp::create(builder, location,
                                           builder.getI1Type(), position);
    }
    if (stateKey && freezeSafeStateValues)
      stateValues[stateKey] = safe;
    return safe;
  }
  if (sim::has<sim::metadata::RandomObjectRead>(expression) && !graphNode) {
    auto read = readRandomObject(expression, *resultType);
    if (failed(read))
      return failure();
    if (*read)
      return **read;
  }
  // One that is read through a handle or an index can fail like any operand.
  if (!candidate && isa<sim::DynamicArrayType, sim::QueueType>(*resultType) &&
      isa<semantic::SVNamedValueExpressionOp>(expression)) {
    auto value = unit.lowerExpression(expression);
    if (failed(value))
      return failure();
    Value valid = guardConstant(true);
    Value empty = constantAssignment64(0);
    SafeConstraintValue safe{*value, valid, guardConstant(false),
                             empty,  empty, valid};
    safe.reader = expression;
    safe.untested = hasFourStateBits(value->getType());
    if (stateKey && freezeSafeStateValues)
      stateValues[stateKey] = safe;
    return safe;
  }
  if (nativeRemaining &&
      sim::has<sim::metadata::RandomNativeFunction>(expression) &&
      !evaluatingNativeCalls.contains(expression)) {
    // Materialize the shared prefix before entering this call's private
    // argument-ready branch. It then dominates sibling calls and stages.
    if (failed(nativeGuardValue(expression)))
      return failure();
    // Argument addresses and data are evaluated only after their random
    // inputs have been accepted. In particular, an old out-of-range index
    // must not reject an argument stage that has not chosen that index yet.
    auto argumentMask = liveArgumentInputs(expression);
    if (failed(argumentMask))
      return failure();
    Value inputs = *argumentMask;
    Value arguments = *argumentMask;
    APInt constantArguments;
    bool dynamicInputs =
        !matchPattern(arguments, m_ConstantInt(&constantArguments)) ||
        constantArguments.zextOrTrunc(assignmentWidth) !=
            sourceFunctionArguments(expression);
    Value unresolved =
        arith::AndIOp::create(builder, location, nativeRemaining, arguments);
    Value ready =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              unresolved, constantAssignment64(0));
    Block *evaluate = unit.addBlock();
    Block *defer = unit.addBlock();
    Block *merge = unit.addBlock();
    Type mergeTypes[] = {*resultType, builder.getI1Type(), builder.getI1Type(),
                         builder.getI1Type()};
    for (Type type : mergeTypes)
      merge->addArgument(type, location);
    cf::CondBranchOp::create(builder, location, ready, evaluate, ValueRange{},
                             defer, ValueRange{});
    unit.setCurrent(defer);
    Value dummy = createUnusedValue(builder, location, *resultType);
    if (!dummy)
      return failure();
    Value valid = guardConstant(true);
    cf::BranchOp::create(builder, location, merge,
                         ValueRange{dummy, valid, valid, valid});
    unit.setCurrent(evaluate);
    FailureOr<SafeConstraintValue> evaluated = failure();
    {
      // Branch-local reads cannot escape through a shared expression bank.
      // Only the merged function value below dominates subsequent captures.
      auto savedState = std::move(safeStateValues);
      auto savedRawState = std::move(safeRawStateValues);
      auto savedArithmetic = std::move(safeArithmeticValues);
      auto savedRawArithmetic = std::move(safeRawArithmeticValues);
      auto savedInputMasks = std::move(argumentInputMasks);
      auto savedPositions = std::move(randomObjectPositions);
      size_t savedGuardPrefixes = emittedNativeGuardPrefixes.size();
      evaluatingNativeCalls.insert(expression);
      auto restore = llvm::scope_exit([&] {
        safeStateValues = std::move(savedState);
        safeRawStateValues = std::move(savedRawState);
        safeArithmeticValues = std::move(savedArithmetic);
        safeRawArithmeticValues = std::move(savedRawArithmetic);
        argumentInputMasks = std::move(savedInputMasks);
        randomObjectPositions = std::move(savedPositions);
        // Existing prefixes dominate this branch. Prefixes first emitted
        // inside it must not escape to a sibling call or a later root.
        while (emittedNativeGuardPrefixes.size() > savedGuardPrefixes)
          nativeGuardValues.erase(emittedNativeGuardPrefixes.pop_back_val());
        evaluatingNativeCalls.erase(expression);
      });
      evaluated = safeConstraintValue(expression);
    }
    if (failed(evaluated))
      return failure();
    cf::BranchOp::create(builder, location, merge,
                         ValueRange{evaluated->value, evaluated->valid,
                                    evaluated->errors, evaluated->isDefined()});
    unit.setCurrent(merge);
    // Source function arguments establish ordering even if the body ignores
    // their values. Preserve that inventory while the call is deferred;
    // once ready, its result is a state value with ordinary symbols.
    Value known = matchPattern(evaluated->valid, m_One())
                      ? guardConstant(true)
                      : merge->getArgument(1);
    Value errors = matchPattern(evaluated->errors, m_One())
                       ? guardConstant(true)
                       : merge->getArgument(2);
    SafeConstraintValue safe{merge->getArgument(0),
                             known,
                             guardNot(ready),
                             inputs,
                             arguments,
                             errors,
                             dynamicInputs};
    safe.defined = merge->getArgument(3);
    safe.untested = evaluated->untested;
    if (stateKey && freezeSafeStateValues) {
      safeStateValues[stateKey] = safe;
      safeRawStateValues[stateKey] = safe;
    }
    return safe;
  }
  SmallVector<Operation *> operands = arithmetic->operands(expression);
  // A sampled function of state is one input to the solve (18.5.11,
  // 16.9.3). Binding its arguments here would replace the sampled reads
  // with live values before the call can evaluate them.
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
      !candidate && call && call.getIsSystemCall() &&
      isSampledValueFunction(call.getCalleeName()))
    operands.clear();
  // An array method's with clause reads its iterator, which only lowering the
  // whole call binds. Only the array is read whatever the iterator is; the
  // errors of the clause are collected as the call evaluates it.
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
      call && call.getHasIteratorExpression()) {
    if (candidate) {
      emitError(getSemanticLocation(expression))
          << "array reduction over a container this randomize call does not "
             "write cannot read a random variable in its with clause yet";
      return failure();
    }
    // The array follows the clause.
    operands = {getChildren(expression).back()};
  }
  if (auto plane = sim::get<sim::metadata::RandomArithmeticPlane>(expression)) {
    if (operands.size() != 1 || plane.getInt() < 0 ||
        plane.getInt() >
            static_cast<int32_t>(RandomArithmeticPlane::FrozenHighImpedance))
      return failure();
    auto kind = static_cast<RandomArithmeticPlane>(plane.getInt());
    bool frozen = kind == RandomArithmeticPlane::FrozenUnknown ||
                  kind == RandomArithmeticPlane::FrozenHighImpedance;
    bool saved = preserveArithmeticSource;
    preserveArithmeticSource = true;
    auto input = safeConstraintValue(operands.front());
    preserveArithmeticSource = saved;
    if (failed(input))
      return failure();
    Type bitsType = sim::getPackedScalarType(*resultType);
    Value source = input->value;
    unsigned precision = cast<IntegerType>(bitsType).getWidth();
    unsigned offset = 0;
    if (frozen) {
      APInt sourceMask = priorityInputs(operands.front());
      offset = sourceMask.countTrailingZeros();
      if (offset >= assignmentWidth || precision > assignmentWidth - offset ||
          sourceMask !=
              APInt::getBitsSet(assignmentWidth, offset, offset + precision)) {
        emitError(getSemanticLocation(expression))
            << "frozen unknown-plane property binding is not a fixed bit "
               "range";
        return failure();
      }
      auto propertyEnd = llvm::upper_bound(propertyOffsets, offset);
      if (propertyEnd == propertyOffsets.begin())
        return failure();
      unsigned property =
          std::distance(propertyOffsets.begin(), propertyEnd) - 1;
      unsigned localOffset = offset - propertyOffsets[property];
      if (localOffset >= planned[property].width ||
          precision > planned[property].width - localOffset)
        return failure();
      // Candidate checkers temporarily replace ordinary variable reads with
      // proposed bits. Frozen unknown symbols must always come from the
      // pre-solve snapshot, including inside those checkers.
      source = planned[property].originalScalar;
      if (!source)
        return failure();
      if (auto logic = dyn_cast<sim::LogicType>(source.getType());
          logic && (localOffset || logic.getWidth() != precision))
        source = sim::SimLogicExtractOp::create(
            builder, location,
            sim::LogicType::get(builder.getContext(), precision), source,
            builder.getI64IntegerAttr(localOffset));
    }
    auto scalar = toRandomScalar(source, location);
    if (failed(scalar))
      return failure();
    Value value;
    if (auto logic = dyn_cast<sim::LogicType>(scalar->getType())) {
      Value bits =
          sim::SimLogicToBitsOp::create(builder, location, bitsType, *scalar);
      if (kind == RandomArithmeticPlane::Value)
        value = bits;
      else if (kind == RandomArithmeticPlane::HighImpedance ||
               kind == RandomArithmeticPlane::FrozenHighImpedance) {
        auto all =
            builder.getIntegerAttr(bitsType, APInt::getAllOnes(precision));
        Value highImpedance =
            sim::SimLogicConstantOp::create(builder, location, logic, all, all);
        Value difference = sim::SimLogicCaseDifferenceMaskOp::create(
            builder, location, bitsType, *scalar, highImpedance);
        value = arith::XOrIOp::create(
            builder, location, difference,
            arith::ConstantOp::create(builder, location, bitsType, all));
      } else {
        Value known =
            sim::SimLogicFromBitsOp::create(builder, location, logic, bits);
        value = sim::SimLogicCaseDifferenceMaskOp::create(
            builder, location, bitsType, *scalar, known);
      }
    } else {
      auto converted = unit.convert(*scalar, bitsType, false, location);
      if (failed(converted))
        return failure();
      value =
          kind == RandomArithmeticPlane::Value
              ? *converted
              : arith::ConstantOp::create(builder, location, bitsType,
                                          builder.getIntegerAttr(bitsType, 0))
                    .getResult();
    }
    Value random = input->random;
    if (frozen) {
      Value active = activeGuardBits;
      if (offset)
        active = arith::ShRUIOp::create(builder, location, active,
                                        constantAssignment64(offset));
      auto selected = unit.convert(active, bitsType, false, location);
      if (failed(selected))
        return failure();
      Value inactive = arith::XOrIOp::create(
          builder, location, *selected,
          arith::ConstantOp::create(
              builder, location, bitsType,
              builder.getIntegerAttr(bitsType, APInt::getAllOnes(precision))));
      value = arith::AndIOp::create(builder, location, value, inactive);
      random = guardConstant(false);
    }
    SafeConstraintValue safe{value,
                             input->errors,
                             random,
                             input->inputs,
                             input->arguments,
                             input->errors,
                             input->dynamicInputs};
    if (stateKey && freezeSafeStateValues)
      stateValues[stateKey] = safe;
    if (graphNode)
      graphValues[expression] = safe;
    return safe;
  }
  SmallVector<Operation *> inputs;
  for (Operation *operand : operands) {
    if (isa<semantic::SVNullLiteralOp>(operand) &&
        !isa<semantic::SVConditionalExpressionOp>(expression)) {
      // Handle comparisons materialize null in the type of the other
      // operand. It has no independent runtime type or evaluation error.
      continue;
    } else if (isa<semantic::SVValueRangeExpressionOp>(operand)) {
      auto endpoints = getChildren(operand);
      for (Operation *endpoint : endpoints)
        if (!isUnboundedEndpoint(endpoint))
          inputs.push_back(endpoint);
    } else {
      inputs.push_back(operand);
    }
  }
  SmallVector<SafeConstraintValue> safeValues;
  Value valid = guardConstant(true);
  Value errors = guardConstant(true);
  // Whether the operands have no other error than an x or z.
  Value defined = errors;
  bool consumes = consumesOperands(expression);
  bool selects = isa<semantic::SVElementSelectExpressionOp,
                     semantic::SVRangeSelectExpressionOp>(expression) &&
                 !sim::has<sim::metadata::RandomArithmeticNode>(expression);
  auto caseComparison = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
  bool inlinedTwoStateVectorSelect = false;
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(expression) &&
      sim::has<sim::metadata::RandomFunctionExpression>(expression) &&
      !inputs.empty()) {
    if (auto loweredBase = queryNormalizedSemanticType(inputs.front());
        succeeded(loweredBase) && sim::getPackedWidth(*loweredBase) &&
        isa<IntegerType>(sim::getPackedScalarType(*loweredBase)))
      inlinedTwoStateVectorSelect = true;
  }
  bool consumesIndexSymbols =
      inlinedTwoStateVectorSelect || isQueueSlice(expression);
  if (!consumesIndexSymbols && inputs.size() >= 2) {
    if (auto baseAttr =
            inputs.front()->getAttrOfType<TypeAttr>("semantic_type")) {
      Type baseSemantic = baseAttr.getValue();
      if (isa<semantic::SVElementSelectExpressionOp>(expression)) {
        consumesIndexSymbols =
            isa<semantic::AssocArrayType, semantic::StringType>(baseSemantic);
      } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
                 call && call.getIsSystemCall()) {
        StringRef name = call.getCalleeName();
        consumesIndexSymbols =
            (isa<semantic::AssocArrayType>(baseSemantic) && name == "exists") ||
            (isa<semantic::StringType>(baseSemantic) &&
             (name == "getc" || name == "substr"));
      }
    }
  }
  bool consumesSymbols =
      inlinedTwoStateVectorSelect ||
      sim::has<sim::metadata::RandomNativeFunction>(expression) ||
      isa<semantic::SVInsideExpressionOp>(expression) ||
      (caseComparison && (caseComparison.getOperatorKind() ==
                              semantic::SVBinaryOperator::CaseEquality ||
                          caseComparison.getOperatorKind() ==
                              semantic::SVBinaryOperator::CaseInequality ||
                          caseComparison.getOperatorKind() ==
                              semantic::SVBinaryOperator::WildcardEquality ||
                          caseComparison.getOperatorKind() ==
                              semantic::SVBinaryOperator::WildcardInequality));
  {
    bool saved = preserveArithmeticSource;
    auto restore = llvm::scope_exit([&] { preserveArithmeticSource = saved; });
    preserveArithmeticSource |= consumesSymbols;
    bool realConditional =
        isa<semantic::SVConditionalExpressionOp>(expression) &&
        getRandomRealElementType(*resultType);
    for (auto [index, input] : llvm::enumerate(inputs)) {
      bool indexArg = index != 0 && isIndexOperand(input);
      // X/Z in an address is a structural evaluation error, even if a
      // surrounding two-state cast consumes unknown data bits. Bounds
      // checks need the original index symbols, rather than canonical
      // arithmetic value bits that replace those symbols with zero.
      preserveArithmeticSource =
          saved || consumesSymbols ||
          // IEEE data conditionals consume an ambiguous selector by
          // merging their arms; retain X/Z instead of its zero value plane.
          (index == 0 && realConditional) || indexArg ||
          (index != 0 && isa<semantic::SVElementSelectExpressionOp,
                             semantic::SVRangeSelectExpressionOp>(expression));
      bool relativeToLast =
          index != 0 &&
          isa<semantic::SVElementSelectExpressionOp,
              semantic::SVRangeSelectExpressionOp>(expression) &&
          isa<sim::QueueType>(safeValues.front().value.getType()) &&
          (isUnboundedEndpoint(input) || containsUnboundedLiteral(input));
      // Some selections have a value for an index with an x or z.
      bool selectsWith = selects && index != 0 && !consumesIndexSymbols;
      if (hasConstantInvalidIndex(input)) {
        Value invalid = createDefaultValue(
            builder, location, sim::LogicType::get(builder.getContext(), 1));
        Value empty = constantAssignment64(0);
        Value error = guardConstant(false);
        safeValues.push_back(
            {invalid, error, error, empty, empty, guardConstant(true)});
        if (selectsWith)
          valid = errors = error;
        continue;
      }
      if (isa<semantic::SVNullLiteralOp>(input)) {
        // An arm of a conditional has the type of its result.
        Value null = createDefaultValue(builder, location, *resultType);
        if (!null)
          return failure();
        Value empty = constantAssignment64(0);
        Value known = guardConstant(true);
        safeValues.push_back(
            {null, known, guardConstant(false), empty, empty, known});
        continue;
      }
      Operation *evaluatedInput = (indexArg && !relativeToLast)
                                      ? peelImplicitIndexSource(input)
                                      : input;
      FailureOr<SafeConstraintValue> value =
          relativeToLast ? safeQueueIndexValue(input, safeValues.front().value)
                         : safeConstraintValue(evaluatedInput);
      if (failed(value))
        return failure();
      safeValues.push_back(*value);
      bool needsKnown = !consumes || selectsWith;
      auto operand =
          needsKnown ? operandValid(*value) : FailureOr<Value>(value->errors);
      if (failed(operand))
        return failure();
      // A conditional and the logical operators combine the operands again.
      if (needsKnown)
        safeValues.back().valid = *operand;
      valid = guardAnd(valid, *operand);
      // Nothing is read at an index with an error.
      errors = guardAnd(errors, selectsWith ? *operand : value->errors);
      defined = guardAnd(defined, value->isDefined());
    }
  }
  bool boundPath = sim::has<sim::metadata::RandomVariable>(expression) ||
                   sim::has<sim::metadata::RandomVariableBitOffset>(expression);
  APInt inputMask = graphNode && !boundPath ? APInt::getZero(assignmentWidth)
                                            : priorityInputs(expression);
  Value guardInputs = constantAssignment(inputMask);
  Value guardArguments =
      graphNode ? constantAssignment64(0)
                : constantAssignment(sourceFunctionArguments(expression));
  bool dynamicInputs = false;
  if (graphNode && !boundPath) {
    for (const SafeConstraintValue &value : safeValues) {
      guardInputs = unionGuardInputs(guardInputs, value.inputs);
      guardArguments = unionGuardInputs(guardArguments, value.arguments);
      dynamicInputs |= value.dynamicInputs;
    }
  } else if (llvm::any_of(
                 safeValues,
                 [](const auto &value) { return value.dynamicInputs; }) &&
             !sim::has<sim::metadata::RandomVariable>(expression) &&
             !sim::has<sim::metadata::RandomVariableBitOffset>(expression)) {
    dynamicInputs = true;
    APInt remainingInputs = inputMask;
    APInt remainingArguments = sourceFunctionArguments(expression);
    Value selectedInputs = constantAssignment64(0);
    Value selectedArguments = constantAssignment64(0);
    for (auto [input, value] : llvm::zip_equal(inputs, safeValues)) {
      // Rebuild every child contribution: an unselected element may overlap
      // a different, independently referenced sibling's static bit range.
      remainingInputs &= ~priorityInputs(input);
      remainingArguments &= ~sourceFunctionArguments(input);
      selectedInputs = unionGuardInputs(selectedInputs, value.inputs);
      selectedArguments = unionGuardInputs(selectedArguments, value.arguments);
    }
    guardInputs =
        unionGuardInputs(constantAssignment(remainingInputs), selectedInputs);
    guardArguments = unionGuardInputs(constantAssignment(remainingArguments),
                                      selectedArguments);
  }
  if (auto count = sim::get<sim::metadata::RandomEvaluationInputs>(expression);
      count && sim::has<sim::metadata::RandomGuardInputs>(expression)) {
    if (count.getValue().isNegative() ||
        count.getValue().getActiveBits() > 64 ||
        count.getValue().getZExtValue() + 1 != inputs.size())
      return failure();
    guardInputs = constantAssignment64(0);
    for (Operation *actual :
         ArrayRef(inputs).take_front(count.getValue().getZExtValue())) {
      auto mask = liveArgumentInputs(actual);
      if (failed(mask))
        return failure();
      guardInputs = unionGuardInputs(guardInputs, *mask);
    }
    guardArguments = guardInputs;
    APInt sourceMask;
    dynamicInputs |= !matchPattern(guardInputs, m_ConstantInt(&sourceMask)) ||
                     sourceMask.zextOrTrunc(assignmentWidth) !=
                         sourceFunctionArguments(expression);
  }
  Value random = guardConstant(false);
  if (!matchPattern(guardInputs, m_Zero())) {
    Value active = nativeRemaining ? nativeRemaining : activeGuardBits;
    Value chosen =
        arith::AndIOp::create(builder, location, active, guardInputs);
    random = arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   chosen, constantAssignment64(0));
  }

  // A state-selected conditional evaluates only its selected arm. Retain
  // both arms while the condition is RANDOM, just as for an if constraint,
  // and drop inactive arm dependencies from implicit function ordering.
  if (auto conditional =
          dyn_cast<semantic::SVConditionalExpressionOp>(expression);
      conditional && conditional.getConditionCount() == 1 &&
      conditional.getConditionPatternFlags().size() == 1 &&
      conditional.getConditionPatternFlags().front() == 0 &&
      !safeValues.empty()) {
    if (safeValues.size() != 3)
      return failure();
    if (sim::has<sim::metadata::RandomFunctionConditional>(expression) &&
        !matchPattern(safeValues[0].random, m_Zero()) &&
        (!matchPattern(safeValues[1].errors, m_One()) ||
         !matchPattern(safeValues[2].errors, m_One()))) {
      emitError(getSemanticLocation(expression))
          << "candidate-conditioned constraint function evaluation errors "
             "require staged function execution";
      return failure();
    }
    FailureOr<Value> trueGuard = stateGuard(safeValues[0], true);
    FailureOr<Value> falseGuard = stateGuard(safeValues[0], false);
    if (failed(trueGuard) || failed(falseGuard))
      return failure();
    Value yesEnabled = guardNot(*falseGuard);
    Value noEnabled = guardNot(*trueGuard);
    // Each operand in a statement of its own: the order in which a call
    // evaluates its arguments, and so that of the operations, is unspecified.
    Value yes = guardOr(*falseGuard, safeValues[1].valid);
    Value no = guardOr(*trueGuard, safeValues[2].valid);
    valid = guardAnd(safeValues[0].valid, guardAnd(yes, no));
    yes = guardOr(*falseGuard, safeValues[1].errors);
    no = guardOr(*trueGuard, safeValues[2].errors);
    errors = guardAnd(safeValues[0].errors, guardAnd(yes, no));
    // Neither arm is read if the condition has an error.
    yes = guardOr(*falseGuard, safeValues[1].isDefined());
    no = guardOr(*trueGuard, safeValues[2].isDefined());
    Value invalid = guardNot(safeValues[0].valid);
    Value arms = guardAnd(yes, no);
    defined = guardAnd(safeValues[0].isDefined(), guardOr(invalid, arms));
    yes = guardAnd(yesEnabled, safeValues[1].random);
    no = guardAnd(noEnabled, safeValues[2].random);
    random = guardAnd(valid, guardOr(safeValues[0].random, guardOr(yes, no)));
    yes = selectGuardInputs(yesEnabled, safeValues[1].inputs);
    no = selectGuardInputs(noEnabled, safeValues[2].inputs);
    guardInputs =
        unionGuardInputs(safeValues[0].inputs, unionGuardInputs(yes, no));
    yes = selectGuardInputs(yesEnabled, safeValues[1].arguments);
    no = selectGuardInputs(noEnabled, safeValues[2].arguments);
    guardArguments =
        unionGuardInputs(safeValues[0].arguments, unionGuardInputs(yes, no));
    dynamicInputs = true;
  }

  Value result;
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
  auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression);
  if (sim::has<sim::metadata::RandomEvaluationInputs>(expression)) {
    auto count = sim::get<sim::metadata::RandomEvaluationInputs>(expression);
    if (count.getValue().isNegative() ||
        count.getValue().getActiveBits() > 64 ||
        count.getValue().getZExtValue() + 1 != safeValues.size())
      return failure();
    FailureOr<Value> converted =
        unit.convert(safeValues.back().value, *resultType,
                     UnitLowering::isSignedNode(inputs.back()), location);
    if (failed(converted))
      return failure();
    result = *converted;
  } else if (sim::has<sim::metadata::RandomRealFinite>(expression)) {
    if (safeValues.size() != 1 ||
        !isa<FloatType>(safeValues.front().value.getType()))
      return failure();
    unsigned precision =
        cast<FloatType>(safeValues.front().value.getType()).getWidth();
    unsigned fraction = precision == 32 ? 23 : 52;
    uint64_t exponentMask = precision == 32 ? 255 : 2047;
    Type integer = builder.getIntegerType(precision);
    auto constant = [&](uint64_t value) {
      return arith::ConstantOp::create(builder, location, integer,
                                       builder.getIntegerAttr(integer, value));
    };
    Value payload = arith::BitcastOp::create(builder, location, integer,
                                             safeValues.front().value);
    Value shifted =
        arith::ShRUIOp::create(builder, location, payload, constant(fraction));
    Value exponent = arith::AndIOp::create(builder, location, shifted,
                                           constant(exponentMask));
    result = arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                   exponent, constant(exponentMask));
    valid = errors;
  } else if (binary &&
             (binary.getOperatorKind() ==
                  semantic::SVBinaryOperator::LogicalAnd ||
              binary.getOperatorKind() ==
                  semantic::SVBinaryOperator::LogicalOr ||
              binary.getOperatorKind() ==
                  semantic::SVBinaryOperator::LogicalImplication ||
              sim::has<sim::metadata::RandomArithmeticLogical>(expression))) {
    if (safeValues.size() != 2)
      return failure();
    bool conjunction =
        binary.getOperatorKind() == semantic::SVBinaryOperator::LogicalAnd ||
        binary.getOperatorKind() == semantic::SVBinaryOperator::BinaryAnd;
    // p -> q is !p || q (11.4.7).
    bool implication = binary.getOperatorKind() ==
                       semantic::SVBinaryOperator::LogicalImplication;
    FailureOr<Value> lhsAbsorbs =
        stateGuard(safeValues[0], !conjunction && !implication);
    FailureOr<Value> rhsAbsorbs = stateGuard(safeValues[1], !conjunction);
    FailureOr<Value> lhs = unit.truthValue(safeValues[0].value, location);
    FailureOr<Value> rhs = unit.truthValue(safeValues[1].value, location);
    if (failed(lhsAbsorbs) || failed(rhsAbsorbs) || failed(lhs) || failed(rhs))
      return failure();
    Value absorbs = guardOr(*lhsAbsorbs, *rhsAbsorbs);
    valid = guardOr(absorbs, valid);
    errors = guardOr(absorbs, errors);
    defined = guardOr(absorbs, defined);
    Value decides = guardNot(absorbs);
    random = guardAnd(decides, guardAnd(valid, guardOr(safeValues[0].random,
                                                       safeValues[1].random)));
    decides = guardNot(absorbs);
    guardInputs = selectGuardInputs(
        decides, unionGuardInputs(safeValues[0].inputs, safeValues[1].inputs));
    decides = guardNot(absorbs);
    guardArguments = selectGuardInputs(
        decides,
        unionGuardInputs(safeValues[0].arguments, safeValues[1].arguments));
    Value first = implication ? guardNot(*lhs) : *lhs;
    Value predicate =
        conjunction ? guardAnd(first, *rhs) : guardOr(first, *rhs);
    if (isa<sim::LogicType>(*resultType)) {
      FailureOr<Value> left =
          unit.conditionalPredicate(safeValues[0].value, location);
      FailureOr<Value> right =
          unit.conditionalPredicate(safeValues[1].value, location);
      if (failed(left) || failed(right))
        return failure();
      if (implication)
        left = sim::SimLogicUnaryOp::create(
                   builder, location,
                   sim::LogicType::get(function.getContext(), 1),
                   sim::UnaryKind::LogicalNot, *left)
                   .getResult();
      predicate = sim::SimLogicLogicalOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          conjunction ? sim::LogicalKind::And : sim::LogicalKind::Or, *left,
          *right);
    }
    FailureOr<Value> converted =
        unit.convert(predicate, *resultType, false, location);
    if (failed(converted))
      return failure();
    result = *converted;
  } else if (unary &&
             unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot) {
    if (safeValues.size() != 1)
      return failure();
    FailureOr<Value> predicate = unit.truthValue(safeValues[0].value, location);
    if (failed(predicate))
      return failure();
    random = safeValues[0].random;
    guardInputs = safeValues[0].inputs;
    guardArguments = safeValues[0].arguments;
    Value negated = guardNot(*predicate);
    if (isa<sim::LogicType>(*resultType)) {
      FailureOr<Value> logical =
          unit.conditionalPredicate(safeValues[0].value, location);
      if (failed(logical))
        return failure();
      negated = sim::SimLogicUnaryOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          sim::UnaryKind::LogicalNot, *logical);
    }
    FailureOr<Value> converted =
        unit.convert(negated, *resultType, false, location);
    if (failed(converted))
      return failure();
    result = *converted;
  } else {
    // Capture each address operand once. Runtime reads of a null member or
    // an invalid element occur only on the valid edge; the other edge carries
    // a typed dummy and ERROR, allowing the guard algebra to sift it safely.
    Value readEnabled;
    auto requireSafeRead = [&](Value condition) {
      // After an error in an operand the condition says nothing.
      defined = guardAnd(defined, guardOr(guardNot(errors), condition));
      valid = guardAnd(valid, condition);
      errors = guardAnd(errors, condition);
    };
    // An address that this call still chooses is a relation for the solver.
    // Its value from before the call says nothing about the one it gets.
    auto requireSafeAddress = [&](ArrayRef<SafeConstraintValue> address,
                                  Value inRange) {
      Value chosenLater = guardConstant(false);
      for (const SafeConstraintValue &part : address)
        chosenLater = guardOr(chosenLater, part.random);
      requireSafeRead(guardOr(chosenLater, inRange));
    };
    if (sim::has<sim::metadata::RandomEvaluationError>(expression))
      requireSafeRead(guardConstant(false));
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
        call && call.getHasThisClass() && !safeValues.empty() &&
        sim::has<sim::metadata::RandomNativeFunction>(call) &&
        isa<sim::ClassHandleType>(safeValues.front().value.getType()) &&
        !nonNullReceivers.contains(safeValues.front().value)) {
      Value missingReceiver = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), safeValues.front().value);
      requireSafeRead(guardNot(missingReceiver));
    }
    if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
        !safeValues.empty() &&
        sim::has<sim::metadata::ClassField>(expression) &&
        isa<sim::ClassHandleType>(safeValues.front().value.getType()) &&
        !nonNullReceivers.contains(safeValues.front().value)) {
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), safeValues.front().value);
      requireSafeRead(guardNot(isNull));
    }
    // So does a member of a virtual interface that is null, or a call through
    // it (25.9).
    auto nativeCall = dyn_cast<semantic::SVCallExpressionOp>(expression);
    bool interfaceCall =
        nativeCall && nativeCall.getHasThisClass() &&
        sim::has<sim::metadata::RandomNativeFunction>(nativeCall);
    if ((isa<semantic::SVMemberAccessExpressionOp>(expression) ||
         interfaceCall) &&
        !safeValues.empty())
      if (auto handleType = dyn_cast<sim::VirtualInterfaceType>(
              safeValues.front().value.getType())) {
        Value null = sim::SimVirtualInterfaceNullOp::create(builder, location,
                                                            handleType);
        Value isNull = sim::SimVirtualInterfaceEqualOp::create(
            builder, location, builder.getI1Type(), safeValues.front().value,
            null);
        requireSafeRead(guardNot(isNull));
      }
    if (isa<semantic::SVMemberAccessExpressionOp>(expression) &&
        !safeValues.empty() && !dependsOnCandidate(inputs.front())) {
      Type aggregate = safeValues.front().value.getType();
      bool tagged = (isa<sim::PackedUnionType>(aggregate) &&
                     cast<sim::PackedUnionType>(aggregate).getIsTagged()) ||
                    (isa<sim::UnpackedUnionType>(aggregate) &&
                     cast<sim::UnpackedUnionType>(aggregate).getIsTagged());
      if (tagged) {
        auto ordinal = expression->getAttrOfType<IntegerAttr>("field_ordinal");
        if (!ordinal || ordinal.getValue().getActiveBits() > 32)
          return failure();
        // An opaque function's deferred dummy has no meaningful tag until
        // its arguments become state. Keep the consumer RANDOM meanwhile,
        // including when it is an enclosing constraint guard.
        Value active = sim::SimUnionIsActiveOp::create(
            builder, location, builder.getI1Type(), safeValues.front().value,
            ordinal.getValue().getZExtValue());
        readEnabled = guardNot(safeValues.front().random);
        requireSafeRead(guardOr(safeValues.front().random, active));
      }
    }
    // Bits of a two-state vector that do not exist read as 0 (11.5.1), so any
    // address of one is good. An element that an unpacked array does not have
    // is an error (18.5.12), and so is an x (18.3), which bits of a four-state
    // vector that do not exist read as. A two-state vector select inside an
    // inlined constraint function returns 0 on X/Z (11.5.1, 18.5.11).
    // The loop over the operands has tested the indices for x and z.
    auto getIndexBits =
        [&](const UnitLowering::EvaluatedIndex &index) -> Value {
      if (isa<sim::LogicType>(index.value.getType()))
        return unit.splitKnownBits(index.value, location).first;
      return index.value;
    };
    bool readsTwoStateVector = false;
    if (!inlinedTwoStateVectorSelect &&
        isa<semantic::SVElementSelectExpressionOp,
            semantic::SVRangeSelectExpressionOp>(expression) &&
        !safeValues.empty()) {
      Type base = safeValues[0].value.getType();
      readsTwoStateVector = sim::getPackedWidth(base) &&
                            isa<IntegerType>(sim::getPackedScalarType(base));
    }
    if (!inlinedTwoStateVectorSelect &&
        isa<semantic::SVElementSelectExpressionOp>(expression) &&
        safeValues.size() == 2 && !readsTwoStateVector) {
      Type baseType = safeValues[0].value.getType();
      Value left, right;
      if (auto array = dyn_cast<sim::UnpackedArrayType>(baseType)) {
        left = constant64(array.getLeft());
        right = constant64(array.getRight());
      } else if (auto array = dyn_cast<sim::PackedArrayType>(baseType)) {
        left = constant64(array.getLeft());
        right = constant64(array.getRight());
      } else if (isa<sim::DynamicArrayType, sim::QueueType>(baseType)) {
        left = constant64(0);
        Value size = sim::SimContainerSizeOp::create(builder, location, i64,
                                                     safeValues[0].value);
        right = arith::SubIOp::create(builder, location, size, constant64(1));
      } else if (auto width = sim::getPackedWidth(baseType)) {
        auto source = inputs[0]->getAttrOfType<TypeAttr>("semantic_type");
        auto layout = source ? getSemanticSelectionLayout(source.getValue())
                             : std::nullopt;
        left = constant64(layout ? layout->left : *width - 1);
        right = constant64(layout ? layout->right : 0);
      }
      Operation *written =
          inputs[1] ? peelImplicitIndexSource(inputs[1]) : nullptr;
      auto sourceType = written
                            ? written->getAttrOfType<TypeAttr>("semantic_type")
                            : TypeAttr{};
      bool signedIndex =
          sourceType && isSignedSemanticType(sourceType.getValue());
      APInt constantIndex, leftBound, rightBound;
      if (left && right && !hasConstantInvalidIndex(inputs[1]) &&
          matchPattern(left, m_ConstantInt(&leftBound)) &&
          matchPattern(right, m_ConstantInt(&rightBound)) &&
          matchPattern(safeValues[1].value, m_ConstantInt(&constantIndex))) {
        // A known constant address against static bounds is decided here,
        // so the guard algebra sees an error-free read as such (11.5.1).
        int64_t low =
            std::min(leftBound.getSExtValue(), rightBound.getSExtValue());
        int64_t high =
            std::max(leftBound.getSExtValue(), rightBound.getSExtValue());
        std::optional<int64_t> address =
            signedIndex ? (constantIndex.getSignificantBits() <= 64
                               ? std::optional(constantIndex.getSExtValue())
                               : std::nullopt)
                        : (constantIndex.getActiveBits() <= 63
                               ? std::optional(static_cast<int64_t>(
                                     constantIndex.getZExtValue()))
                               : std::nullopt);
        requireSafeRead(
            guardConstant(address && *address >= low && *address <= high));
      } else if (left && right) {
        FailureOr<UnitLowering::EvaluatedIndex> normalized =
            unit.normalizeIndexValue(safeValues[1].value, signedIndex,
                                     /*fillsTarget=*/false,
                                     hasConstantInvalidIndex(inputs[1]),
                                     UnitLowering::IndexKind::Array, location);
        if (failed(normalized))
          return failure();
        Value index = getIndexBits(*normalized);
        FailureOr<Value> lower =
            unit.convert(left, index.getType(), true, location);
        FailureOr<Value> upper =
            unit.convert(right, index.getType(), true, location);
        if (failed(lower) || failed(upper))
          return failure();
        Value ascending = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, *lower, *upper);
        Value min = arith::SelectOp::create(builder, location, ascending,
                                            *lower, *upper);
        Value max = arith::SelectOp::create(builder, location, ascending,
                                            *upper, *lower);
        Value aboveMin = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sge, index, min);
        Value belowMax = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, index, max);
        Value inRange = guardAnd(aboveMin, belowMax);
        if (isa<sim::DynamicArrayType, sim::QueueType>(baseType))
          inRange =
              guardAnd(inRange, arith::CmpIOp::create(builder, location,
                                                      arith::CmpIPredicate::sge,
                                                      right, constant64(0)));
        requireSafeAddress(safeValues[1], inRange);
      }
    }
    if (!inlinedTwoStateVectorSelect && !isQueueSlice(expression) &&
        isa<semantic::SVRangeSelectExpressionOp>(expression) &&
        safeValues.size() == 3 && !readsTwoStateVector &&
        !sim::has<sim::metadata::RandomEvaluationError>(expression)) {
      auto requireFixedIndex = [&](unsigned operand, int64_t first,
                                   int64_t last) -> LogicalResult {
        Operation *written = peelImplicitIndexSource(inputs[operand]);
        auto normalized = unit.normalizeIndexValue(
            safeValues[operand].value, UnitLowering::isSignedNode(written),
            /*fillsTarget=*/false, hasConstantInvalidIndex(inputs[operand]),
            UnitLowering::IndexKind::Array, location);
        if (failed(normalized))
          return failure();
        Value index = getIndexBits(*normalized);
        auto boundary = [&](int64_t value) -> Value {
          auto type = cast<IntegerType>(index.getType());
          return arith::ConstantOp::create(
              builder, location, type,
              builder.getIntegerAttr(
                  type,
                  APInt(type.getWidth(), static_cast<uint64_t>(value), true)));
        };
        Value aboveFirst =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sge,
                                  index, boundary(first));
        Value belowLast =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sle,
                                  index, boundary(last));
        Value inRange = guardAnd(aboveFirst, belowLast);
        requireSafeAddress(safeValues[operand], inRange);
        return success();
      };
      if (auto window = getRandomSelectionWindow(expression)) {
        // Array defaults and two-state conversions may consume unknown
        // data. The original address remains a structural error, including
        // unpacked IEEE slices and ranges wider than their source.
        if (failed(requireFixedIndex(1, window->first, window->last)))
          return failure();
      } else if (isa<sim::UnpackedArrayType>(safeValues[0].value.getType())) {
        auto layout = getRandomSelectionLayout(inputs[0]);
        if (!layout ||
            failed(requireFixedIndex(1, std::min(layout->left, layout->right),
                                     std::max(layout->left, layout->right))) ||
            failed(requireFixedIndex(2, std::min(layout->left, layout->right),
                                     std::max(layout->left, layout->right))))
          return failure();
      } else {
        auto sourceWidth = sim::getPackedWidth(safeValues[0].value.getType());
        auto selectedWidth = sim::getPackedWidth(*resultType);
        if (sourceWidth && selectedWidth) {
          if (*selectedWidth > *sourceWidth) {
            requireSafeRead(guardConstant(false));
          } else {
            // The ordinary selection lowering already normalizes declared
            // coordinates, directions, element widths and indexed bases in
            // a widened arithmetic type. Reuse that exact address for bounds
            // validation.
            SmallVector<std::pair<
                Operation *, std::optional<UnitLowering::CapturedRawIndex>>>
                previousRaw;
            for (unsigned index = 1; index < inputs.size(); ++index) {
              auto found = unit.capturedRawIndices.find(inputs[index]);
              previousRaw.push_back(
                  {inputs[index],
                   found != unit.capturedRawIndices.end()
                       ? std::optional<UnitLowering::CapturedRawIndex>(
                             found->second)
                       : std::nullopt});
              unit.capturedRawIndices[inputs[index]] = {
                  safeValues[index].value,
                  peelImplicitIndexSource(inputs[index]),
                  hasConstantInvalidIndex(inputs[index])};
            }
            auto restore = llvm::scope_exit([&] {
              for (auto &[input, saved] : llvm::reverse(previousRaw)) {
                if (saved)
                  unit.capturedRawIndices[input] = *saved;
                else
                  unit.capturedRawIndices.erase(input);
              }
            });
            auto address = unit.lowerPackedSelectionAddress(
                expression, safeValues[0].value.getType(), *resultType);
            if (failed(address))
              return failure();
            if (!address->constant) {
              Value low = address->dynamicLow;
              Value aboveFirst = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::sge, low,
                  constantLike(low, 0));
              Value belowLast = arith::CmpIOp::create(
                  builder, location, arith::CmpIPredicate::sle, low,
                  constantLike(low, *sourceWidth - *selectedWidth));
              Value inRange = guardAnd(aboveFirst, belowLast);
              requireSafeAddress(ArrayRef(safeValues).drop_front(), inRange);
            }
          }
        }
      }
    }
    // An undefined result is an error like an x that is read.
    auto requireDefined = [&](Value condition) {
      defined = guardAnd(defined, guardOr(guardNot(valid), condition));
      valid = guardAnd(valid, condition);
    };
    if (binary && !consumes && safeValues.size() == 2 &&
        !isa<FloatType>(*resultType) &&
        (binary.getOperatorKind() == semantic::SVBinaryOperator::Divide ||
         binary.getOperatorKind() == semantic::SVBinaryOperator::Mod)) {
      auto right =
          unit.convert(safeValues[1].value, *resultType,
                       UnitLowering::isSignedNode(inputs[1]), location);
      auto nonzero = succeeded(right) ? unit.truthValue(*right, location)
                                      : FailureOr<Value>(failure());
      if (failed(nonzero))
        return failure();
      requireDefined(guardOr(safeValues[1].random, *nonzero));
    }
    if (binary && !consumes && safeValues.size() == 2 &&
        binary.getOperatorKind() == semantic::SVBinaryOperator::Power &&
        UnitLowering::isSignedNode(inputs[1])) {
      auto base = unit.convert(safeValues[0].value, *resultType,
                               UnitLowering::isSignedNode(inputs[0]), location);
      auto baseNonzero = succeeded(base) ? unit.truthValue(*base, location)
                                         : FailureOr<Value>(failure());
      auto exponent = unit.toPackedScalar(safeValues[1].value, location);
      if (failed(baseNonzero) || failed(exponent))
        return failure();
      auto exponentWidth = sim::getPackedWidth(exponent->getType());
      auto signedType = builder.getIntegerType(*exponentWidth);
      auto signedExponent =
          unit.convert(*exponent, signedType, false, location);
      if (failed(signedExponent))
        return failure();
      Value negative = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::slt, *signedExponent,
          arith::ConstantOp::create(builder, location, signedType,
                                    builder.getIntegerAttr(signedType, 0)));
      Value chosen = guardOr(safeValues[0].random, safeValues[1].random);
      requireDefined(
          guardOr(chosen, guardOr(*baseNonzero, guardNot(negative))));
    }
    SmallVector<std::pair<Operation *, Value>> previous;
    SmallVector<
        std::pair<Operation *, std::optional<UnitLowering::CapturedRawIndex>>>
        previousRaw;
    auto captureOperands = graphNode ? getChildren(expression) : inputs;
    for (auto [operandIndex, pair] :
         llvm::enumerate(llvm::zip_equal(captureOperands, safeValues))) {
      Operation *input = std::get<0>(pair);
      const SafeConstraintValue &value = std::get<1>(pair);
      if (operandIndex != 0 && isIndexOperand(input)) {
        auto found = unit.capturedRawIndices.find(input);
        previousRaw.push_back(
            {input,
             found != unit.capturedRawIndices.end()
                 ? std::optional<UnitLowering::CapturedRawIndex>(found->second)
                 : std::nullopt});
        unit.capturedRawIndices[input] = {value.value,
                                          peelImplicitIndexSource(input),
                                          hasConstantInvalidIndex(input)};
      } else {
        previous.push_back({input, expressionCaptures.lookup(input)});
        expressionCaptures[input] = value.value;
      }
    }
    llvm::scope_exit restore([&] {
      for (auto [input, value] : llvm::reverse(previous)) {
        if (value)
          expressionCaptures[input] = value;
        else
          expressionCaptures.erase(input);
      }
      for (auto &[input, saved] : llvm::reverse(previousRaw)) {
        if (saved)
          unit.capturedRawIndices[input] = *saved;
        else
          unit.capturedRawIndices.erase(input);
      }
    });
    // The clause is evaluated for each element, where it may read through a
    // null handle or an index out of range like any other expression (18.5.12).
    // Any such error makes the whole call one.
    Value clauseErrors;
    auto lowerReduction =
        [&](semantic::SVCallExpressionOp call) -> FailureOr<Value> {
      Operation *clause = getChildren(call).front();
      auto cell = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), builder.getI1Type()),
          guardConstant(true));
      auto evaluate = [&]() -> FailureOr<Value> {
        // What the clause reads belongs to one element.
        SafeValueScope scope(*this);
        auto element = safeConstraintValue(clause);
        if (failed(element))
          return failure();
        if (!matchPattern(element->errors, m_One())) {
          Value earlier = sim::SimRefLoadOp::create(builder, location, cell);
          sim::SimRefStoreOp::create(builder, location,
                                     guardAnd(earlier, element->errors), cell);
        }
        return element->value;
      };
      unit.clauseEvaluators[clause] = evaluate;
      auto value = unit.lowerExpression(call);
      unit.clauseEvaluators.erase(clause);
      if (failed(value))
        return failure();
      if (cell->use_empty())
        cell->erase();
      else
        clauseErrors = sim::SimRefLoadOp::create(builder, location, cell);
      return value;
    };
    auto canSelect = [](Type type) {
      return isa<FloatType>(type) || sim::getPackedScalarType(type);
    };
    // Whether no guard excludes a read of an associative array, which warns
    // about a missing entry only then (7.8.6).
    Value included;
    if (!candidate && isa<semantic::SVElementSelectExpressionOp>(expression) &&
        isa<sim::AssocArrayType>(safeValues.front().value.getType())) {
      auto condition = readIsIncluded(expression);
      if (failed(condition))
        return failure();
      if (!matchPattern(*condition, m_One()))
        included = *condition;
    }
    auto lowerUncachedExpression = [&]() -> FailureOr<Value> {
      // An operand that depends on a random variable is read for each
      // candidate, and one below a guard also where the guard excludes it.
      llvm::SaveAndRestore speculative(unit.readsSpeculatively,
                                       candidate || included || quietReads);
      llvm::SaveAndRestore reported(unit.speculativeReadCounts,
                                    quietReads ? Value{} : included);
      SmallVector<std::pair<Operation *, Value>> references;
      auto restore = llvm::scope_exit([&] {
        for (auto [actual, reference] : llvm::reverse(references)) {
          if (reference)
            lvalueExpressionCaptures[actual] = reference;
          else
            lvalueExpressionCaptures.erase(actual);
        }
      });
      if (sim::has<sim::metadata::RandomNativeFunction>(expression)) {
        auto call = cast<semantic::SVCallExpressionOp>(expression);
        auto formals = sim::get<sim::metadata::CalleeFormals>(expression);
        auto operands = getChildren(expression);
        if (!formals || call.getArgumentCount() > operands.size() ||
            formals.size() != call.getArgumentCount())
          return failure();
        auto actuals = ArrayRef(operands).take_back(call.getArgumentCount());
        for (auto [source, attribute] : llvm::zip_equal(actuals, formals)) {
          auto formal = cast<sim::CalleeFormalAttr>(attribute);
          if (formal.getDirection() != sim::FormalDirection::Ref)
            continue;
          // Purity validation admitted only const-ref formals. Bind them to
          // the accepted argument value, while body-only reads still see
          // the unchanged original object or scope storage.
          Value value = expressionCaptures.lookup(source);
          if (!value)
            return failure();
          auto converted = unit.convert(value, formal.getType(),
                                        UnitLowering::isSignedNode(source),
                                        location, formal.getIsSigned());
          if (failed(converted))
            return failure();
          Operation *actual = unit.getCopyOutActual(source);
          references.push_back(
              {actual, lvalueExpressionCaptures.lookup(actual)});
          lvalueExpressionCaptures[actual] = sim::SimRefAllocOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), formal.getType()),
              *converted);
        }
      }
      auto method = dyn_cast<semantic::SVCallExpressionOp>(expression);
      if (method && method.getHasIteratorExpression())
        return lowerReduction(method);
      // The operands are evaluated already, so that a two-state condition only
      // selects one of them.
      if (auto conditional =
              dyn_cast<semantic::SVConditionalExpressionOp>(expression);
          conditional && conditional.getConditionCount() == 1 &&
          conditional.getConditionPatternFlags() == ArrayRef<int64_t>{0} &&
          safeValues.size() == 3 && canSelect(*resultType) &&
          isa_and_nonnull<IntegerType>(
              sim::getPackedScalarType(safeValues[0].value.getType()))) {
        auto condition = unit.truthValue(safeValues[0].value, location);
        SmallVector<Value, 2> arms;
        for (size_t arm : {1, 2}) {
          auto value =
              unit.convert(safeValues[arm].value, *resultType,
                           UnitLowering::isSignedNode(inputs[arm]), location,
                           UnitLowering::isSignedNode(expression));
          if (failed(value))
            return failure();
          arms.push_back(*value);
        }
        if (failed(condition))
          return failure();
        return arith::SelectOp::create(builder, location, *condition, arms[0],
                                       arms[1])
            .getResult();
      }
      return unit.lowerExpression(expression);
    };
    auto lowerEvaluatedExpression = [&]() -> FailureOr<Value> {
      if (!hasNativeFunctionStages ||
          !sim::has<sim::metadata::RandomNativeFunction>(expression))
        return lowerUncachedExpression();
      auto found = nativeResultCaches.find(expression);
      if (found == nativeResultCaches.end()) {
        NativeResultCache cache;
        {
          OpBuilder::InsertionGuard insertion(builder);
          Block *savedCurrent = current;
          unit.setCurrent(nativeDispatch);
          // Reset per source occurrence and randomize request, including
          // after a failed solve. These private automatic cells promote to
          // loop-carried SSA; no object or RNG state is published here.
          cache.value = sim::SimRefAllocOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), *resultType),
              createDefaultValue(builder, location, *resultType));
          cache.ready = sim::SimRefAllocOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), builder.getI1Type()),
              guardConstant(false));
          current = savedCurrent;
        }
        found = nativeResultCaches.try_emplace(expression, cache).first;
      }
      NativeResultCache cache = found->second;
      Value cached = sim::SimRefLoadOp::create(builder, location, cache.ready);
      Block *reuse = unit.addBlock();
      Block *invoke = unit.addBlock();
      Block *done = unit.addBlock();
      Value result = done->addArgument(*resultType, location);
      cf::CondBranchOp::create(builder, location, cached, reuse, ValueRange{},
                               invoke, ValueRange{});
      unit.setCurrent(reuse);
      Value previous =
          sim::SimRefLoadOp::create(builder, location, cache.value);
      cf::BranchOp::create(builder, location, done, ValueRange{previous});
      unit.setCurrent(invoke);
      auto value = lowerUncachedExpression();
      if (failed(value))
        return failure();
      // Only an actual invocation fills the cache. An unready argument or
      // inactive/invalid guard must not freeze a deferred dummy value.
      // Accepted arguments and body-only state stay fixed for later stages
      // (18.5.11), so a pure return, including its X/Z symbols, is reusable.
      sim::SimRefStoreOp::create(builder, location, *value, cache.value);
      sim::SimRefStoreOp::create(builder, location, guardConstant(true),
                                 cache.ready);
      cf::BranchOp::create(builder, location, done, ValueRange{*value});
      unit.setCurrent(done);
      return result;
    };
    // Deferred tagged data is semantically RANDOM, but reading an inactive
    // dummy member would still trigger the ordinary runtime access guard.
    Value evaluate = readEnabled ? guardAnd(errors, readEnabled) : errors;
    if (sim::has<sim::metadata::RandomNativeFunction>(expression)) {
      auto enabled = nativeGuardValue(expression);
      if (failed(enabled))
        return failure();
      evaluate = guardAnd(evaluate, *enabled);
    }
    if (matchPattern(evaluate, m_One())) {
      FailureOr<Value> lowered = lowerEvaluatedExpression();
      if (failed(lowered))
        return failure();
      result = *lowered;
      if (clauseErrors)
        requireSafeRead(clauseErrors);
    } else {
      Block *read = unit.addBlock();
      Block *invalid = unit.addBlock();
      Block *done = unit.addBlock();
      result = done->addArgument(*resultType, location);
      Block *entry = current;
      auto enter =
          cf::CondBranchOp::create(builder, location, evaluate, read,
                                   ValueRange{}, invalid, ValueRange{});
      unit.setCurrent(invalid);
      Value dummy = createUnusedValue(builder, location, *resultType);
      if (!dummy)
        return failure();
      auto skip =
          cf::BranchOp::create(builder, location, done, ValueRange{dummy});
      unit.setCurrent(read);
      FailureOr<Value> lowered = lowerEvaluatedExpression();
      if (failed(lowered))
        return failure();
      // A few operations that cannot fail need no branch around them.
      constexpr size_t maxSpeculated = 8;
      if (!clauseErrors && current == read && canSelect(*resultType) &&
          llvm::hasNItemsOrLess(*read, maxSpeculated) &&
          llvm::all_of(*read, [](Operation &op) { return isPure(&op); })) {
        skip.erase();
        enter.erase();
        for (Block *block : {invalid, read}) {
          entry->getOperations().splice(entry->end(), block->getOperations());
          block->erase();
        }
        done->erase();
        unit.setCurrent(entry);
        // Nobody looks at a value whose operands are not valid, but a predicate
        // must not hold then.
        result = *lowered;
        if (result.getType().isInteger(1))
          result = guardAnd(evaluate, result);
      } else {
        auto leave =
            cf::BranchOp::create(builder, location, done, ValueRange{*lowered});
        if (clauseErrors) {
          Value readable = done->addArgument(builder.getI1Type(), location);
          // Without the read, the operands already carry the error.
          OpBuilder before(skip);
          Value none = arith::ConstantOp::create(before, location,
                                                 before.getBoolAttr(true));
          skip.getDestOperandsMutable().append(none);
          leave.getDestOperandsMutable().append(clauseErrors);
          clauseErrors = readable;
        }
        unit.setCurrent(done);
      }
      if (clauseErrors)
        requireSafeRead(clauseErrors);
    }
  }
  // The planes below have no x or z.
  Value read = result;
  if (!preserveArithmeticSource) {
    auto selected = arithmetic->realExpression(expression);
    if (failed(selected))
      return failure();
    if (*selected) {
      auto value = safeConstraintValue(*selected);
      if (failed(value))
        return failure();
      result = value->value;
      valid = guardAnd(valid, value->valid);
      errors = guardAnd(errors, value->errors);
      random = value->random;
      guardInputs = value->inputs;
      guardArguments = value->arguments;
      dynamicInputs = true;
    }
  }
  bool hasPlanes = !preserveArithmeticSource && candidate &&
                   !sim::has<sim::metadata::RandomNativeFunction>(expression) &&
                   !isa<semantic::SVDistExpressionOp>(expression) &&
                   !isa<sim::UnpackedArrayType>(*resultType) &&
                   arithmetic->needed(expression);
  if (hasPlanes) {
    auto planes = arithmetic->get(expression);
    if (failed(planes))
      return failure();
    auto value = safeConstraintValue(planes->value);
    if (failed(value))
      return failure();
    auto converted =
        unit.convert(value->value, *resultType,
                     UnitLowering::isSignedNode(expression), location);
    if (failed(converted))
      return failure();
    result = *converted;
    errors = guardAnd(errors, value->errors);
    if (value->dynamicInputs) {
      random = value->random;
      guardInputs = value->inputs;
      guardArguments = value->arguments;
      dynamicInputs = true;
    }
  }
  // An X/Z value is an evaluation error while forming constraints (18.3). An
  // active random input is a relation to be solved; its current stored X bits
  // do not participate in creation. Frozen random fields follow state
  // semantics (18.8).
  bool untested = false;
  // Whether the result has no x or z that is there for every choice.
  auto resultKnown = [&]() -> FailureOr<Value> {
    auto known = arithmetic->resultKnown(expression);
    if (failed(known))
      return failure();
    if (!*known)
      return guardConstant(true);
    auto value = safeConstraintValue(*known);
    auto predicate = succeeded(value) ? unit.truthValue(value->value, location)
                                      : FailureOr<Value>(failure());
    if (failed(predicate))
      return failure();
    return guardOr(value->random, *predicate);
  };
  if (isRead(expression) && hasFourStateBits(read.getType()) &&
      !isStateTested(expression)) {
    // Most reads of an array only select an element.
    untested = read == result && !isa<sim::LogicType>(read.getType());
    if (!untested) {
      // The values of the operands have no x or z if they have planes.
      bool usesPlanes = hasPlanes && consumes;
      FailureOr<Value> known = usesPlanes ? resultKnown() : isKnown(read);
      if (failed(known))
        return failure();
      valid = guardAnd(valid, usesPlanes ? *known : guardOr(random, *known));
    }
  }
  // An infinite real number and a NaN have no integral value.
  if (isa<semantic::SVConversionExpressionOp>(expression) && !graphNode &&
      isa_and_nonnull<sim::LogicType>(sim::getPackedScalarType(*resultType))) {
    auto inputType = queryNormalizedSemanticType(inputs.front());
    if (succeeded(inputType) && isa<FloatType>(*inputType)) {
      FailureOr<Value> finite = resultKnown();
      if (failed(finite))
        return failure();
      valid = guardAnd(valid, *finite);
    }
  }
  SafeConstraintValue safe{result,         valid,  random,       guardInputs,
                           guardArguments, errors, dynamicInputs};
  safe.reader = expression;
  if (defined != errors)
    safe.defined = defined;
  safe.untested = untested;
  if (stateKey && freezeSafeStateValues)
    stateValues[stateKey] = safe;
  if (stateKey && freezeSafeStateValues &&
      sim::has<sim::metadata::RandomNativeFunction>(expression)) {
    // Native returns retain their ordinary symbols in either evaluation
    // mode. Reuse one call per source occurrence and stage across value,
    // unknown and high-impedance projections.
    safeStateValues[stateKey] = safe;
    safeRawStateValues[stateKey] = safe;
  }
  if (graphNode)
    graphValues[expression] = safe;
  return safe;
}

FailureOr<RandomizeLowering::RandomObjectPosition>
RandomizeLowering::randomObjectPosition(Operation *expression) {
  auto objects = sim::get<sim::metadata::RandomObjectIndex>(expression);
  Operation *source = getChildren(expression).front();
  bool state = !dependsOnCandidate(source);
  std::pair<Operation *, Attribute> key{arithmetic->canonical(source), objects};
  if (state)
    if (auto known = randomObjectPositions.find(key);
        known != randomObjectPositions.end())
      return known->second;
  FailureOr<SafeConstraintValue> handle = safeConstraintValue(source);
  if (failed(handle))
    return failure();
  auto constant = [&](int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location,
                                     builder.getI32IntegerAttr(value));
  };
  Value identity = sim::SimClassIdOp::create(builder, location, handle->value);
  Value position = constant(0);
  Value found = guardConstant(false);
  for (auto [index, attributes] : llvm::enumerate(objects)) {
    OwningOpRef<Operation *> &object = randomObjectExpressions[attributes];
    if (!object) {
      OperationState state(
          location, semantic::SVNamedValueExpressionOp::getOperationName());
      state.addAttributes(cast<DictionaryAttr>(attributes).getValue());
      state.addRegion()->push_back(new Block());
      object = Operation::create(state);
    }
    FailureOr<SafeConstraintValue> value = safeConstraintValue(object.get());
    if (failed(value))
      return failure();
    Value same = guardAnd(
        value->valid,
        arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, identity,
            sim::SimClassIdOp::create(builder, location, value->value)));
    found = guardOr(found, same);
    if (index != 0)
      position = arith::SelectOp::create(builder, location, same,
                                         constant(index), position);
  }
  // An absent object is null, but a null handle names no object.
  found = guardAnd(found,
                   guardNot(sim::SimManagedIsNullOp::create(
                       builder, location, builder.getI1Type(), handle->value)));
  RandomObjectPosition result{position, found, *handle};
  if (state && freezeSafeStateValues)
    randomObjectPositions[key] = result;
  return result;
}

FailureOr<std::optional<RandomizeLowering::SafeConstraintValue>>
RandomizeLowering::readRandomObject(Operation *expression, Type resultType) {
  std::optional<SafeConstraintValue> none;
  auto bits =
      dyn_cast_or_null<IntegerType>(sim::getPackedScalarType(resultType));
  if (!bits || !candidateAssignment ||
      !sourceFunctionArguments(expression).isZero())
    return none;
  // The arms for increasing positions, from the last one.
  SmallVector<Operation *> arms, pending{expression};
  Operation *condition = nullptr;
  while (!pending.empty()) {
    Operation *node = pending.pop_back_val();
    SmallVector<Operation *> children = getChildren(node);
    if (!isa<semantic::SVConditionalExpressionOp>(node) ||
        !sim::has<sim::metadata::RandomObjectIndexBit>(children.front())) {
      arms.push_back(node);
      continue;
    }
    condition = children.front();
    pending.push_back(children[2]);
    pending.push_back(children[1]);
  }
  if (!condition || dependsOnCandidate(condition))
    return none;
  unsigned width = bits.getWidth();
  SmallVector<uint64_t> offsets;
  for (Operation *arm : llvm::reverse(arms)) {
    auto offset = arithmeticBinding(arm);
    if (failed(offset))
      return failure();
    FailureOr<Type> type = getNormalizedSemanticType(arm);
    if (failed(type))
      return failure();
    if (!*offset || *type != resultType)
      return none;
    offsets.push_back(**offset);
  }
  auto object = randomObjectPosition(condition);
  if (failed(object))
    return failure();
  auto constant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location,
                                     builder.getI32IntegerAttr(value));
  };
  Value position = constant(offsets[0]);
  uint64_t stride = offsets[1] - offsets[0];
  bool regular = offsets[1] > offsets[0];
  for (size_t index = 1; index != offsets.size(); ++index)
    regular &= offsets[index] == offsets[index - 1] + stride;
  if (regular)
    position = arith::AddIOp::create(builder, location, position,
                                     arith::MulIOp::create(builder, location,
                                                           object->position,
                                                           constant(stride)));
  else
    for (size_t index = 1; index != offsets.size(); ++index) {
      Value named =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                object->position, constant(index));
      position = arith::SelectOp::create(builder, location, named,
                                         constant(offsets[index]), position);
    }
  FailureOr<Value> converted =
      unit.convert(position, assignmentType, false, location);
  if (failed(converted))
    return failure();
  Value offset = *converted;
  FailureOr<Value> payload = unit.convert(
      arith::ShRUIOp::create(builder, location, candidateAssignment, offset)
          .getResult(),
      bits, false, location);
  FailureOr<Value> value =
      succeeded(payload) ? unit.convert(*payload, resultType, false, location)
                         : payload;
  if (failed(value))
    return failure();
  Value inputs = arith::ShLIOp::create(
      builder, location,
      constantAssignment(APInt::getLowBitsSet(assignmentWidth, width)), offset);
  Value active = arith::AndIOp::create(
      builder, location, nativeRemaining ? nativeRemaining : activeGuardBits,
      inputs);
  Value random =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne, active,
                            constantAssignment64(0));
  const SafeConstraintValue &handle = object->handle;
  SafeConstraintValue result{*value,
                             handle.valid,
                             guardAnd(handle.valid, random),
                             inputs,
                             constantAssignment64(0),
                             handle.errors,
                             /*dynamicInputs=*/true};
  result.defined = handle.defined;
  return std::optional<SafeConstraintValue>(result);
}

/// The containers that the handle of `member` must not name an element of.
static SmallVector<sim::RandomClassElementPlanAttr>
excludedContainers(Operation *member) {
  SmallVector<sim::RandomClassElementPlanAttr> result;
  if (auto containers =
          sim::get<sim::metadata::RandomExcludedContainers>(member))
    llvm::append_range(
        result, containers.getAsRange<sim::RandomClassElementPlanAttr>());
  return result;
}

LogicalResult RandomizeLowering::collectContainerObjects(
    sim::RandomClassElementPlanAttr container) {
  if (containerObjects.contains(container))
    return success();
  Type i64 = builder.getI64Type();
  Type present = builder.getI1Type();
  Type type = container.getContainerType();
  Value empty =
      createDefaultValue(builder, location,
                         sim::AssocArrayType::get(function.getContext(), i64,
                                                  present, false, false));
  if (!empty)
    return failure();
  FailureOr<Value> objects = unit.ensureAssocArray(empty, location);
  if (failed(objects))
    return failure();
  Value field = sim::SimClassFieldRefOp::create(
      builder, location,
      sim::ManagedRefType::get(function.getContext(), type,
                               objectType.getClassName()),
      receiver, container.getContainerField());
  Value elements =
      sim::SimManagedLoadOp::create(builder, location, type, field);
  Value initial = guardConstant(false);
  if (failed(unit.foldSingularValues(
          elements, initial, location,
          [&](Value none, Value element) -> FailureOr<Value> {
            Value identity =
                sim::SimClassIdOp::create(builder, location, element);
            Value present = guardConstant(true);
            writeRuntimeElement(*objects, identity, present);
            return none;
          })))
    return failure();
  containerObjects[container] = *objects;
  return success();
}

FailureOr<Value> RandomizeLowering::namesContainerObject(Operation *member) {
  FailureOr<SafeConstraintValue> handle =
      safeConstraintValue(getChildren(member).front());
  if (failed(handle))
    return failure();
  Value named = guardConstant(false);
  FlatSymbolRefAttr modeField =
      classModeField(cast<sim::ClassHandleType>(handle->value.getType()));
  if (!modeField)
    return emitError(location) << "class element has no rand_mode field";
  Type i64 = builder.getI64Type();
  Value identity = sim::SimClassIdOp::create(builder, location, handle->value);
  // Neither a null handle nor a null element names an object.
  Value usable =
      guardAnd(handle->valid,
               guardNot(sim::SimManagedIsNullOp::create(
                   builder, location, builder.getI1Type(), handle->value)));
  bool everyProperty = sim::has<sim::metadata::RandomizeExplicitProperties>(op);
  auto enabled = [&](Value modes, unsigned index) -> Value {
    Value mode = arith::AndIOp::create(builder, location, modes,
                                       constant64(uint64_t{1} << index));
    Value zero = constant64(0);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                 mode, zero);
  };
  for (sim::RandomClassElementPlanAttr container : excludedContainers(member)) {
    Value candidate =
        guardAnd(usable, sim::SimAssocExistsOp::create(
                             builder, location, builder.getI1Type(),
                             containerObjects.lookup(container), identity));
    if (!everyProperty)
      candidate =
          guardAnd(candidate, enabled(mode, container.getContainerModeIndex()));
    // The variable keeps its value if its own rand_mode() is off.
    Block *element = unit.addBlock();
    Block *next = unit.addBlock();
    Value random = next->addArgument(builder.getI1Type(), location);
    cf::CondBranchOp::create(builder, location, candidate, element,
                             ValueRange{}, next, ValueRange{candidate});
    unit.setCurrent(element);
    Value modes = unit.loadRandomizationMode(
        elementFieldReference(handle->value, i64, modeField), location);
    cf::BranchOp::create(
        builder, location, next,
        ValueRange{enabled(modes, container.getElementModeIndex())});
    unit.setCurrent(next);
    named = guardOr(named, random);
  }
  return named;
}

FailureOr<Value> RandomizeLowering::activeConstraintRead(
    Operation *constraint, function_ref<bool(Operation *)> matches,
    function_ref<FailureOr<Value>(Operation *)> check) {
  Value found = guardConstant(false);
  if (!constraint
           ->walk([&](Operation *member) {
             return matches(member) ? WalkResult::interrupt()
                                    : WalkResult::advance();
           })
           .wasInterrupted())
    return found;
  auto visit = [&](Operation *nested, Value inactive) -> LogicalResult {
    FailureOr<Value> next = activeConstraintRead(nested, matches, check);
    if (succeeded(next))
      found = guardOr(found, guardAnd(guardNot(inactive), *next));
    return success(succeeded(next));
  };
  // Whether the state decides that `guard` is `value`.
  auto decided = [&](Operation *guard, bool value) -> FailureOr<Value> {
    FailureOr<SafeConstraintValue> safe = safeConstraintValue(guard);
    return succeeded(safe) ? stateGuard(*safe, value)
                           : FailureOr<Value>(failure());
  };
  SmallVector<Operation *> nested = getChildren(constraint);
  auto conditional = dyn_cast<semantic::SVConditionalExpressionOp>(constraint);
  bool selects = conditional && conditional.getConditionCount() == 1 &&
                 conditional.getConditionPatternFlags().size() == 1 &&
                 conditional.getConditionPatternFlags().front() == 0 &&
                 !sim::has<sim::metadata::RandomObjectIndexBit>(nested.front());
  if (selects || isa<semantic::SVImplicationConstraintOp,
                     semantic::SVConditionalConstraintOp>(constraint)) {
    if (nested.size() < 2 || nested.size() > 3)
      return failure();
    FailureOr<Value> falseGuard = decided(nested.front(), false);
    FailureOr<Value> trueGuard = decided(nested.front(), true);
    if (failed(falseGuard) || failed(trueGuard) ||
        failed(visit(nested[0], guardConstant(false))) ||
        failed(visit(nested[1], *falseGuard)) ||
        (nested.size() == 3 && failed(visit(nested[2], *trueGuard))))
      return failure();
    return found;
  }
  // An operand that decides the result makes the other one irrelevant, also
  // where that one is random (IEEE 1800-2023 18.5.12).
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(constraint);
  std::optional<std::pair<bool, bool>> deciding;
  if (binary)
    switch (binary.getOperatorKind()) {
    case semantic::SVBinaryOperator::LogicalAnd:
      deciding = {false, false};
      break;
    case semantic::SVBinaryOperator::LogicalOr:
      deciding = {true, true};
      break;
    case semantic::SVBinaryOperator::LogicalImplication:
      deciding = {false, true};
      break;
    default:
      break;
    }
  if (deciding) {
    if (nested.size() != 2)
      return failure();
    FailureOr<Value> left = decided(nested[0], deciding->first);
    FailureOr<Value> right = decided(nested[1], deciding->second);
    if (failed(left) || failed(right) || failed(visit(nested[0], *right)) ||
        failed(visit(nested[1], *left)))
      return failure();
    return found;
  }
  if (auto loop = dyn_cast<semantic::SVForeachConstraintOp>(constraint)) {
    if (nested.size() != 2)
      return failure();
    FailureOr<SafeConstraintValue> array = safeConstraintValue(nested.front());
    if (failed(array) || failed(visit(nested.front(), guardConstant(false))))
      return failure();
    auto results = unit.lowerElementLoop(
        array->value, found, location,
        [&](Value index, ValueRange carried) -> FailureOr<SmallVector<Value>> {
          SafeValueScope scope(*this);
          FailureOr<Value> body = failure();
          if (failed(withIterator(loop, array->value, index, [&] {
                body = activeConstraintRead(nested.back(), matches, check);
                return success(succeeded(body));
              })))
            return failure();
          return SmallVector<Value>{guardOr(carried.front(), *body)};
        });
    return succeeded(results) ? FailureOr<Value>(results->front())
                              : FailureOr<Value>(failure());
  }
  for (Operation *item : nested)
    if (failed(visit(item, guardConstant(false))))
      return failure();
  if (matches(constraint)) {
    FailureOr<Value> named = check(constraint);
    if (failed(named))
      return failure();
    found = guardOr(found, *named);
  }
  return found;
}

LogicalResult RandomizeLowering::rejectInvalidReads(Operation *constraint,
                                                    uint32_t block) {
  auto reject = [&](FailureOr<Value> found,
                    StringRef message) -> LogicalResult {
    if (failed(found))
      return failure();
    Value rejected = *found;
    Value enabled = isBlockEnabled(block);
    rejected = guardAnd(rejected, enabled);
    Block *fatal = unit.addBlock();
    Block *proceed = unit.addBlock();
    cf::CondBranchOp::create(builder, location, rejected, fatal, ValueRange{},
                             proceed, ValueRange{});
    unit.setCurrent(fatal);
    if (failed(unit.emitRuntimeFatal(getSemanticLocation(constraint), message)))
      return failure();
    unit.setCurrent(proceed);
    return success();
  };
  // A null literal with an evaluation error is the missing instance arm
  // of an interface dispatch. A live access is fatal (25.9), even if the
  // solver could otherwise report an unsatisfiable constraint.
  auto invalidInterface = [](Operation *op) {
    return isa<semantic::SVNullLiteralOp>(op) &&
           sim::has<sim::metadata::RandomEvaluationError>(op);
  };
  bool hasInvalidInterface = false;
  SmallVector<sim::RandomClassElementPlanAttr> containers;
  constraint->walk([&](Operation *member) {
    hasInvalidInterface |= invalidInterface(member);
    llvm::append_range(containers, excludedContainers(member));
  });
  if (hasInvalidInterface) {
    auto found = activeConstraintRead(
        constraint, invalidInterface,
        [&](Operation *) -> FailureOr<Value> { return guardConstant(true); });
    if (failed(reject(
            found,
            "virtual interface member access used a null or invalid handle.")))
      return failure();
  }
  if (checkerOnly || containers.empty())
    return success();
  for (sim::RandomClassElementPlanAttr container : containers)
    if (failed(collectContainerObjects(container)))
      return failure();
  auto found = activeConstraintRead(
      constraint,
      [](Operation *op) {
        return sim::has<sim::metadata::RandomExcludedContainers>(op);
      },
      [&](Operation *op) { return namesContainerObject(op); });
  return reject(
      found,
      "a constraint reads a random variable of an object in a random "
      "dynamic array, queue or associative array through another handle, "
      "and no value that is known before the call rules the read out");
}

FailureOr<Value>
RandomizeLowering::constraintCreationValid(Operation *constraint) {
  SmallVector<Operation *> nested = getChildren(constraint);
  if (isa<semantic::SVSolveBeforeConstraintOp,
          semantic::SVDisableSoftConstraintOp>(constraint))
    return guardConstant(true);
  if (isa<semantic::SVForeachConstraintOp>(constraint))
    return foreachCreationValid(
        cast<semantic::SVForeachConstraintOp>(constraint));
  auto check = [&](Operation *input) -> FailureOr<Value> {
    auto value = safeConstraintValue(input);
    auto valid =
        succeeded(value) ? operandValid(*value) : FailureOr<Value>(failure());
    if (failed(valid))
      return failure();
    Value defined = value->isDefined();
    if (*valid != defined && !matchPattern(defined, m_Zero()) &&
        !matchPattern(*valid, m_One()))
      symbolErrors.push_back({getSemanticLocation(constraint), creationBlock,
                              creationGuards, defined, *valid});
    return valid;
  };
  if (auto expression =
          dyn_cast<semantic::SVExpressionConstraintOp>(constraint)) {
    if (nested.size() != 1)
      return failure();
    if (isa<semantic::SVDistExpressionOp>(nested.front())) {
      Value valid = guardConstant(true);
      for (Operation *item : getChildren(nested.front())) {
        auto inputs = isa<semantic::SVValueRangeExpressionOp>(item)
                          ? getChildren(item)
                          : SmallVector<Operation *>{item};
        for (Operation *input : inputs) {
          FailureOr<Value> next = check(input);
          if (failed(next))
            return failure();
          valid = guardAnd(valid, *next);
        }
      }
      return valid;
    }
    return check(nested.front());
  }
  if (isa<semantic::SVImplicationConstraintOp,
          semantic::SVConditionalConstraintOp>(constraint)) {
    bool implication = isa<semantic::SVImplicationConstraintOp>(constraint);
    auto conditional =
        dyn_cast<semantic::SVConditionalConstraintOp>(constraint);
    if (nested.size() != (implication || !conditional.getHasElse() ? 2u : 3u))
      return failure();
    FailureOr<Value> guardValid = check(nested.front());
    FailureOr<SafeConstraintValue> guard = safeConstraintValue(nested.front());
    if (failed(guardValid) || failed(guard))
      return failure();
    Value valid = *guardValid;
    for (size_t index = 1; index != nested.size(); ++index) {
      bool positive = index == 1;
      creationGuards.push_back({*guard, positive});
      FailureOr<Value> body = constraintCreationValid(nested[index]);
      creationGuards.pop_back();
      FailureOr<Value> eliminated = stateGuard(*guard, !positive);
      if (failed(body) || failed(eliminated))
        return failure();
      valid = guardAnd(valid, guardOr(*eliminated, *body));
    }
    return valid;
  }
  Value valid = guardConstant(true);
  bool uniqueness = isa<semantic::SVUniquenessConstraintOp>(constraint);
  for (Operation *item : nested) {
    FailureOr<Value> next =
        uniqueness ? check(item) : constraintCreationValid(item);
    if (failed(next))
      return failure();
    valid = guardAnd(valid, *next);
  }
  return valid;
}

FailureOr<Value> RandomizeLowering::foreachCreationValid(
    semantic::SVForeachConstraintOp constraint) {
  SmallVector<Operation *> nested = getChildren(constraint);
  if (nested.size() != 2)
    return failure();
  // One with more loop variables is refused, unless every element is constant.
  if (!getRuntimeIterator(constraint))
    return guardConstant(true);
  // The array itself may not be readable, as through a null handle (IEEE
  // 1800-2023 18.5.12). It has no elements then.
  FailureOr<SafeConstraintValue> array = safeConstraintValue(nested.front());
  if (failed(array))
    return failure();
  Block *entry = current;
  Block *lastBlock = &function.getBody().back();
  Operation *before = guardConstant(true).getDefiningOp();
  // Values of the body do not dominate what follows the loop.
  auto savedState = safeStateValues;
  auto savedRawState = safeRawStateValues;
  auto savedPositions = randomObjectPositions;
  auto savedInputMasks = argumentInputMasks;
  auto savedGuards = std::move(creationGuards);
  size_t firstError = symbolErrors.size();
  creationGuards.clear();
  auto restore = llvm::scope_exit([&] {
    safeStateValues = std::move(savedState);
    safeRawStateValues = std::move(savedRawState);
    randomObjectPositions = std::move(savedPositions);
    argumentInputMasks = std::move(savedInputMasks);
    creationGuards = std::move(savedGuards);
  });
  // One cell for each place in the body that can read an x or z.
  llvm::MapVector<Location, Value> cells;
  bool alwaysValid = false;
  auto results = unit.lowerElementLoop(
      array->value, guardConstant(true), location,
      [&](Value index, ValueRange carried) -> FailureOr<SmallVector<Value>> {
        // The loop that takes the values of the body warns about a missing
        // array entry (7.8.6).
        llvm::SaveAndRestore quiet(quietReads, true);
        FailureOr<Value> body = failure();
        if (failed(withIterator(constraint, array->value, index, [&] {
              body = constraintCreationValid(nested.back());
              return success(succeeded(body));
            })))
          return failure();
        alwaysValid = matchPattern(*body, m_One());
        for (const SymbolError &error :
             ArrayRef(symbolErrors).drop_front(firstError)) {
          Value &cell = cells[error.source];
          if (!cell) {
            OpBuilder::InsertionGuard guard(builder);
            builder.setInsertionPointAfter(before);
            cell = sim::SimRefAllocOp::create(
                builder, location,
                sim::RefType::get(function.getContext(), builder.getI1Type()),
                guardConstant(true));
          }
          FailureOr<Value> failed = symbolFailure(error);
          if (mlir::failed(failed))
            return failure();
          Value earlier = sim::SimRefLoadOp::create(builder, location, cell);
          sim::SimRefStoreOp::create(
              builder, location, guardAnd(earlier, guardNot(*failed)), cell);
        }
        return SmallVector<Value>{guardAnd(carried.front(), *body)};
      });
  if (failed(results))
    return failure();
  symbolErrors.truncate(firstError);
  if (alwaysValid) {
    // Take the loop back. It would only read the elements.
    SmallVector<Block *> added;
    for (Block *block = lastBlock->getNextNode(); block;
         block = block->getNextNode())
      added.push_back(block);
    for (Block *block : added)
      block->dropAllReferences();
    while (&entry->back() != before)
      entry->back().erase();
    for (Block *block : added) {
      block->dropAllDefinedValueUses();
      block->erase();
    }
    unit.setCurrent(entry);
    return array->valid;
  }
  for (auto [source, cell] : cells) {
    Value valid = sim::SimRefLoadOp::create(builder, location, cell);
    symbolErrors.push_back(
        {source, creationBlock, savedGuards, guardConstant(true), valid});
  }
  return guardAnd(array->valid, results->front());
}

FailureOr<Value> RandomizeLowering::symbolFailure(const SymbolError &error) {
  Value failed = guardAnd(error.defined, guardNot(error.valid));
  // A guard with an error of its own reports that one only.
  for (const auto &[guard, positive] : error.guards) {
    FailureOr<Value> eliminated = stateGuard(guard, !positive);
    if (mlir::failed(eliminated))
      return failure();
    failed = guardAnd(failed, guardAnd(guard.valid, guardNot(*eliminated)));
  }
  return failed;
}

Value RandomizeLowering::isBlockEnabled(uint32_t block) {
  if (block == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1)
    return guardConstant(true);
  Value disabled =
      arith::AndIOp::create(builder, location, relevantConstraintMode,
                            constant64(uint64_t{1} << block));
  Value zero = constant64(0);
  return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                               disabled, zero);
}

LogicalResult RandomizeLowering::reportSymbolErrors(Value valid) {
  // One message for each source place, also where a foreach repeats it.
  llvm::MapVector<Location, SmallVector<const SymbolError *>> places;
  for (const SymbolError &error : symbolErrors)
    places[error.source].push_back(&error);
  if (places.empty())
    return success();
  // An x or z in a constraint is an error (IEEE 1800-2023 18.3). The call fails
  // each time, and the message comes once. Only a call that fails gets here.
  Block *report = unit.addBlock();
  Block *proceed = unit.addBlock();
  cf::CondBranchOp::create(builder, location, valid, proceed, report)
      .setBranchWeights(likelyWeights);
  unit.setCurrent(report);
  for (const auto &[source, errors] : places) {
    uint64_t site = unit.snapshot.constraintSites.lookup(source);
    if (!site)
      continue;
    Value failed = guardConstant(false);
    for (const SymbolError *error : errors) {
      FailureOr<Value> next = symbolFailure(*error);
      if (mlir::failed(next))
        return failure();
      Value enabled = isBlockEnabled(error->block);
      failed = guardOr(failed, guardAnd(enabled, *next));
    }
    Block *claim = unit.addBlock();
    Block *print = unit.addBlock();
    Block *next = unit.addBlock();
    cf::CondBranchOp::create(builder, source, failed, claim, next);
    unit.setCurrent(claim);
    Value first = sim::SimStaticOnceOp::create(builder, source,
                                               builder.getI64IntegerAttr(site));
    cf::CondBranchOp::create(builder, source, first, print, next);
    unit.setCurrent(print);
    sim::SimErrorOp::create(builder, source,
                            function.getBody().front().getArgument(0));
    unit.emitRuntimeMessage(source, "error",
                            "constraint state contains X or Z");
    cf::BranchOp::create(builder, source, next);
    unit.setCurrent(next);
  }
  cf::BranchOp::create(builder, location, proceed);
  unit.setCurrent(proceed);
  return success();
}

APInt RandomizeLowering::sourceReferences(Operation *source) {
  if (auto found = referenceInventories.find(source);
      found != referenceInventories.end())
    return found->second;
  APInt inputs = APInt::getZero(assignmentWidth);
  bool descend = true;
  if (auto mask = sim::get<sim::metadata::RandomGuardInputs>(source))
    inputs = mask.getValue().zextOrTrunc(assignmentWidth);
  else if (sim::has<sim::metadata::RandomFunctionState>(source))
    descend = false;
  else {
    if (auto offset =
            sim::get<sim::metadata::RandomVariableBitOffset>(source)) {
      auto type = queryNormalizedSemanticType(source);
      auto width =
          succeeded(type) ? getRandomPropertyWidth(*type) : std::nullopt;
      if (width) {
        inputs |= APInt::getLowBitsSet(assignmentWidth, *width)
                      .shl(offset.getValue().getZExtValue());
        descend = false;
      }
    }
    if (descend)
      if (auto variable = sim::get<sim::metadata::RandomVariable>(source)) {
        uint64_t index = variable.getValue().getZExtValue();
        if (index < planned.size()) {
          inputs |= APInt::getLowBitsSet(assignmentWidth, planned[index].width)
                        .shl(propertyOffsets[index]);
          descend = false;
        }
      }
  }
  if (descend)
    for (Region &region : source->getRegions())
      for (Block &block : region)
        for (Operation &child : block)
          inputs |= sourceReferences(&child);
  referenceInventories[source] = inputs;
  return inputs;
}

APInt RandomizeLowering::sourceFunctionArguments(Operation *source) {
  if (auto found = argumentInventories.find(source);
      found != argumentInventories.end())
    return found->second;
  APInt inputs = APInt::getZero(assignmentWidth);
  if (auto mask = sim::get<sim::metadata::RandomGuardInputs>(source))
    inputs = mask.getValue().zextOrTrunc(assignmentWidth);
  else if (!sim::has<sim::metadata::RandomFunctionState>(source))
    for (Region &region : source->getRegions())
      for (Block &block : region)
        for (Operation &child : block)
          inputs |= sourceFunctionArguments(&child);
  argumentInventories[source] = inputs;
  return inputs;
}

APInt RandomizeLowering::priorityInputs(Operation *source) {
  if (auto inputs = sim::get<sim::metadata::RandomPriorityInputs>(source))
    return inputs.getValue().zextOrTrunc(assignmentWidth);
  return sourceReferences(source);
}

APInt RandomizeLowering::priorityArguments(Operation *source) {
  if (auto inputs = sim::get<sim::metadata::RandomPriorityArguments>(source))
    return inputs.getValue().zextOrTrunc(assignmentWidth);
  return APInt::getZero(assignmentWidth);
}

// IEEE 1800-2023 18.5.12 evaluates guards before forming the relation.
// An active rand reference is RANDOM even when a proposed value happens to
// make its predicate true. Only state TRUE/FALSE can absorb an ERROR.
Value RandomizeLowering::guardConstant(bool value) {
  return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                   builder.getBoolAttr(value));
}

Value RandomizeLowering::guardNot(Value value) {
  if (matchPattern(value, m_One()))
    return guardConstant(false);
  if (matchPattern(value, m_Zero()))
    return guardConstant(true);
  return arith::XOrIOp::create(builder, location, value, guardConstant(true));
}

Value RandomizeLowering::guardAnd(Value lhs, Value rhs) {
  if (matchPattern(lhs, m_Zero()) || matchPattern(rhs, m_Zero()))
    return guardConstant(false);
  if (matchPattern(lhs, m_One()))
    return rhs;
  if (matchPattern(rhs, m_One()))
    return lhs;
  return arith::AndIOp::create(builder, location, lhs, rhs);
}

Value RandomizeLowering::guardOr(Value lhs, Value rhs) {
  if (matchPattern(lhs, m_One()) || matchPattern(rhs, m_One()))
    return guardConstant(true);
  if (matchPattern(lhs, m_Zero()))
    return rhs;
  if (matchPattern(rhs, m_Zero()))
    return lhs;
  return arith::OrIOp::create(builder, location, lhs, rhs);
}

Value RandomizeLowering::unionGuardInputs(Value lhs, Value rhs) {
  if (matchPattern(lhs, m_Zero()))
    return rhs;
  if (matchPattern(rhs, m_Zero()))
    return lhs;
  APInt left, right;
  if (matchPattern(lhs, m_ConstantInt(&left)) &&
      matchPattern(rhs, m_ConstantInt(&right)))
    return constantAssignment(left | right);
  return arith::OrIOp::create(builder, location, lhs, rhs);
}

Value RandomizeLowering::selectGuardInputs(Value condition, Value inputs) {
  if (matchPattern(inputs, m_Zero()))
    return inputs;
  if (matchPattern(condition, m_One()))
    return inputs;
  if (matchPattern(condition, m_Zero()))
    return constantAssignment64(0);
  return arith::SelectOp::create(builder, location, condition, inputs,
                                 constantAssignment64(0));
}

FailureOr<Value> RandomizeLowering::stateGuard(const SafeConstraintValue &value,
                                               bool positive) {
  FailureOr<Value> predicate = unit.truthValue(value.value, location);
  if (failed(predicate))
    return failure();
  Value fixed = guardAnd(value.valid, guardNot(value.random));
  return guardAnd(fixed, positive ? *predicate : guardNot(*predicate));
}

FailureOr<size_t> RandomizeLowering::guardEntryPrefix(Operation *source) {
  if (source == op.getOperation() || !source->getParentOp())
    return size_t{0};
  if (auto found = guardEntryPrefixes.find(source);
      found != guardEntryPrefixes.end())
    return found->second;
  Operation *parent = source->getParentOp();
  auto inherited = guardChildPrefix(parent);
  if (failed(inherited))
    return failure();
  size_t prefix = *inherited;
  bool implication = isa<semantic::SVImplicationConstraintOp>(parent);
  auto conditional = dyn_cast<semantic::SVConditionalExpressionOp>(parent);
  bool expressionBranch = conditional && conditional.getConditionCount() == 1 &&
                          conditional.getConditionPatternFlags().size() == 1 &&
                          conditional.getConditionPatternFlags().front() == 0;
  if (implication || isa<semantic::SVConditionalConstraintOp>(parent) ||
      expressionBranch) {
    auto parts = getChildren(parent);
    if (!parts.empty() && source != parts.front()) {
      if (parts.size() < 2)
        return failure();
      guardPrefixes.push_back({prefix,
                               parent,
                               parts.front(),
                               implication || source == parts[1],
                               expressionBranch,
                               {}});
      prefix = guardPrefixes.size() - 1;
    }
  }
  guardEntryPrefixes[source] = prefix;
  return prefix;
}

FailureOr<size_t> RandomizeLowering::guardChildPrefix(Operation *source) {
  if (auto found = guardChildPrefixes.find(source);
      found != guardChildPrefixes.end())
    return found->second;
  auto entry = guardEntryPrefix(source);
  if (failed(entry))
    return failure();
  size_t prefix = *entry;
  if (auto block = sim::get<sim::metadata::RandomConstraintBlock>(source)) {
    if (block.getValue().isNegative() || block.getValue().getActiveBits() > 6)
      return failure();
    guardPrefixes.push_back({prefix, source, nullptr, true, false,
                             uint32_t(block.getValue().getZExtValue())});
    prefix = guardPrefixes.size() - 1;
  }
  guardChildPrefixes[source] = prefix;
  return prefix;
}

FailureOr<Value> RandomizeLowering::nativeGuardPrefixValue(size_t index) {
  if (!index)
    return guardConstant(true);
  if (auto found = nativeGuardValues.find(index);
      found != nativeGuardValues.end())
    return found->second;
  // Evaluating a predicate can discover more prefixes. Keep this record by
  // value so growing the persistent inventory cannot invalidate it.
  GuardPrefix prefix = guardPrefixes[index];
  auto previous = nativeGuardPrefixValue(prefix.previous);
  if (failed(previous))
    return failure();
  Value enabled = *previous;
  if (prefix.predicate) {
    auto guard = safeConstraintValue(prefix.predicate);
    if (failed(guard))
      return failure();
    auto eliminated = stateGuard(*guard, !prefix.positive);
    if (failed(eliminated))
      return failure();
    enabled = guardAnd(enabled, guardAnd(prefix.expressionBranch ? guard->errors
                                                                 : guard->valid,
                                         guardNot(*eliminated)));
  } else if (prefix.owner != op.getOperation()) {
    Value disabled =
        arith::AndIOp::create(builder, location, relevantConstraintMode,
                              constant64(uint64_t{1} << *prefix.block));
    enabled = guardAnd(enabled, arith::CmpIOp::create(builder, location,
                                                      arith::CmpIPredicate::eq,
                                                      disabled, constant64(0)));
  }
  // A guard evaluated while collecting a foreach row depends on that
  // iteration and does not dominate later checks of the same clause.
  if (freezeSafeStateValues && !activeRowLoop && !quietReads) {
    nativeGuardValues[index] = enabled;
    emittedNativeGuardPrefixes.push_back(index);
  }
  return enabled;
}

FailureOr<Value> RandomizeLowering::nativeGuardValue(Operation *source) {
  auto prefix = guardEntryPrefix(source);
  return failed(prefix) ? FailureOr<Value>(failure())
                        : nativeGuardPrefixValue(*prefix);
}

bool RandomizeLowering::selectedStorage(Operation *source) {
  if (!isa<semantic::SVElementSelectExpressionOp,
           semantic::SVMemberAccessExpressionOp,
           semantic::SVRangeSelectExpressionOp>(source) ||
      !dependsOnCandidate(source))
    return false;
  auto type = queryNormalizedSemanticType(source);
  if (failed(type) || !getRandomPropertyWidth(*type))
    return false;
  for (Operation *path = source;;) {
    if (sim::has<sim::metadata::RandomVariable>(path) ||
        sim::has<sim::metadata::RandomVariableBitOffset>(path))
      return true;
    auto parts = getChildren(path);
    if (!isa<semantic::SVElementSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp,
             semantic::SVRangeSelectExpressionOp>(path) ||
        parts.empty())
      return false;
    path = parts.front();
  }
}

FailureOr<Value> RandomizeLowering::selectedStorageInputs(Operation *source) {
  SmallVector<Operation *> paths;
  Operation *root = source;
  while (!sim::has<sim::metadata::RandomVariable>(root) &&
         !sim::has<sim::metadata::RandomVariableBitOffset>(root)) {
    paths.push_back(root);
    root = getChildren(root).front();
  }
  auto widthOf = [&](Operation *node) -> std::optional<unsigned> {
    auto type = queryNormalizedSemanticType(node);
    return succeeded(type) ? getRandomPropertyWidth(*type) : std::nullopt;
  };
  auto rootWidth = widthOf(root), resultWidth = widthOf(source);
  if (!rootWidth || !*rootWidth || !resultWidth || !*resultWidth)
    return failure();
  uint64_t rootOffset = 0;
  if (auto offset = sim::get<sim::metadata::RandomVariableBitOffset>(root)) {
    if (offset.getValue().isNegative() ||
        offset.getValue().getActiveBits() > 32)
      return failure();
    rootOffset = offset.getValue().getZExtValue();
  } else {
    auto variable = sim::get<sim::metadata::RandomVariable>(root).getValue();
    if (variable.isNegative() || variable.getActiveBits() > 32 ||
        variable.getZExtValue() >= propertyOffsets.size())
      return failure();
    rootOffset = propertyOffsets[variable.getZExtValue()];
  }
  if (rootOffset > totalWidth || *rootWidth > totalWidth - rootOffset)
    return failure();
  struct SelectionStep {
    SmallVector<std::pair<uint64_t, Value>> choices;
  };
  SmallVector<SelectionStep> steps;
  uint64_t readWidth = *resultWidth;
  for (Operation *path : llvm::reverse(paths)) {
    auto parts = getChildren(path);
    auto parentWidth = widthOf(parts.front()), childWidth = widthOf(path);
    if (!parentWidth || !*parentWidth || !childWidth || !*childWidth)
      return failure();
    SelectionStep step;
    auto window = getRandomSelectionWindow(path);
    if (sim::has<sim::metadata::RandomEvaluationError>(path) ||
        (window && window->first > window->last)) {
      steps.push_back(std::move(step));
      continue;
    }
    bool dynamicWindow = window && !getConstantSpelling(parts[1]);
    if (!isa<semantic::SVElementSelectExpressionOp>(path) && !dynamicWindow) {
      // Treat the immediate parent as a standalone variable to resolve a
      // member or constant range's relative offset without cloning data.
      uint64_t width = *parentWidth;
      auto relative = getRandomConstraintPath(
          path, {width}, [&](Operation *node) -> std::optional<unsigned> {
            return node == parts.front() ? std::optional<unsigned>(0)
                                         : std::nullopt;
          });
      if (failed(relative) || !*relative)
        return failure();
      if (sim::has<sim::metadata::RandomEvaluationError>(path)) {
        steps.push_back(std::move(step));
        continue;
      }
      if ((**relative).isPartial && path == source) {
        readWidth = (**relative).width;
      } else if (!(**relative).precise || (**relative).width != *childWidth) {
        emitError(getSemanticLocation(path))
            << "constraint function selection mask requires a constant "
               "range or a state-selected element";
        return failure();
      }
      step.choices.push_back({(**relative).offset, guardConstant(true)});
    } else {
      if (!window || window->width != *childWidth || *childWidth > *parentWidth)
        return failure();
      if (dependsOnCandidate(parts[1])) {
        emitError(getSemanticLocation(parts[1]))
            << "constraint function selected paths require state index "
               "expressions";
        return failure();
      }
      auto index = safeConstraintValue(parts[1]);
      Operation *written = peelImplicitIndexSource(parts[1]);
      auto address =
          succeeded(index)
              ? unit.normalizeIndexValue(
                    index->value, UnitLowering::isSignedNode(written),
                    /*fillsTarget=*/false, hasConstantInvalidIndex(parts[1]),
                    UnitLowering::IndexKind::Array, location)
              : FailureOr<UnitLowering::EvaluatedIndex>(failure());
      if (failed(address))
        return failure();
      Value addressBits = address->value;
      Value addressValid =
          address->isAlwaysInvalid()
              ? guardConstant(false)
              : (address->valid ? address->valid : guardConstant(true));
      if (isa<sim::LogicType>(addressBits.getType())) {
        auto [bits, isKnown] = unit.splitKnownBits(addressBits, location);
        addressBits = bits;
        addressValid = guardAnd(addressValid, isKnown);
      }
      auto type = cast<IntegerType>(addressBits.getType());
      Value known =
          guardAnd(guardAnd(index->valid, index->errors), addressValid);
      int64_t first = window->first, last = window->last;
      for (int64_t selected = first; first <= last; ++selected) {
        if (!remainingStorageMaskOperations) {
          emitError(getSemanticLocation(path))
              << "constraint function selection mask exceeds its "
                 "expansion budget";
          return failure();
        }
        --remainingStorageMaskOperations;
        auto offset = window->offset(selected);
        if (!offset || *offset > *parentWidth - *childWidth)
          return failure();
        Value expected = arith::ConstantOp::create(
            builder, location, type,
            builder.getIntegerAttr(
                type, APInt(type.getWidth(), uint64_t(selected), true)));
        Value equal = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, addressBits, expected);
        step.choices.push_back({*offset, guardAnd(known, equal)});
        if (selected == last)
          break;
      }
    }
    steps.push_back(std::move(step));
  }
  // Each leaf is a constant contiguous region. Select those masks rather
  // than shifting by an unchecked runtime address or decoding actual data.
  std::function<FailureOr<Value>(unsigned, uint64_t)> build =
      [&](unsigned depth, uint64_t offset) -> FailureOr<Value> {
    if (!remainingStorageMaskOperations) {
      emitError(getSemanticLocation(source))
          << "constraint function selection mask exceeds its expansion "
             "budget";
      return failure();
    }
    --remainingStorageMaskOperations;
    if (depth == steps.size()) {
      if (offset > totalWidth || readWidth > totalWidth - offset)
        return failure();
      return constantAssignment(
          APInt::getBitsSet(assignmentWidth, offset, offset + readWidth));
    }
    Value mask = constantAssignment64(0);
    for (auto [relative, enabled] : steps[depth].choices) {
      auto child = build(depth + 1, offset + relative);
      if (failed(child))
        return failure();
      mask = unionGuardInputs(mask, selectGuardInputs(enabled, *child));
    }
    return mask;
  };
  return build(0, rootOffset);
}

FailureOr<Value> RandomizeLowering::liveArgumentInputs(Operation *source) {
  if (auto found = argumentInputMasks.find(source);
      found != argumentInputMasks.end())
    return found->second;
  Value mask = constantAssignment64(0);
  if (sim::has<sim::metadata::RandomFunctionState>(source)) {
    argumentInputMasks[source] = mask;
    return mask;
  }
  auto parts = getChildren(source);
  if (auto conditional = dyn_cast<semantic::SVConditionalExpressionOp>(source);
      conditional && conditional.getConditionCount() == 1 &&
      conditional.getConditionPatternFlags().size() == 1 &&
      conditional.getConditionPatternFlags().front() == 0 &&
      parts.size() == 3) {
    auto condition = safeConstraintValue(parts.front());
    auto yes = liveArgumentInputs(parts[1]);
    auto no = liveArgumentInputs(parts[2]);
    if (failed(condition) || failed(yes) || failed(no))
      return failure();
    auto falseGuard = stateGuard(*condition, false);
    auto trueGuard = stateGuard(*condition, true);
    if (failed(falseGuard) || failed(trueGuard))
      return failure();
    Value whenTrue = selectGuardInputs(guardNot(*falseGuard), *yes);
    Value whenFalse = selectGuardInputs(guardNot(*trueGuard), *no);
    mask = unionGuardInputs(condition->inputs,
                            unionGuardInputs(whenTrue, whenFalse));
  } else if (sim::has<sim::metadata::RandomVariable>(source) ||
             sim::has<sim::metadata::RandomVariableBitOffset>(source)) {
    mask = constantAssignment(sourceReferences(source));
  } else if (selectedStorage(source)) {
    auto selected = selectedStorageInputs(source);
    if (failed(selected))
      return failure();
    mask = *selected;
  } else {
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(source);
        call && !call.getIsSystemCall()) {
      if (call.getArgumentCount() > parts.size())
        return failure();
      parts.erase(parts.begin(), parts.end() - call.getArgumentCount());
    }
    for (Operation *part : parts) {
      auto inputs = liveArgumentInputs(part);
      if (failed(inputs))
        return failure();
      mask = unionGuardInputs(mask, *inputs);
    }
  }
  argumentInputMasks[source] = mask;
  return mask;
}

LogicalResult RandomizeLowering::prepareGuards() {
  // IEEE 1800-2017 18.7: a name an inline constraint does not resolve in the
  // randomize() with object class resolves in the scope containing the call,
  // so that scope's object stays reachable alongside the receiver.
  if (!scopeRandomize) {
    enclosingThisObject = programSavedThis;
    thisObject = receiver;
  }
  if (hasNativeFunctionStages) {
    nativeCaptureEntry = unit.addBlock();
    nativeCandidate = nativeCaptureEntry->addArgument(assignmentType, location);
    nativeRemaining = nativeCaptureEntry->addArgument(assignmentType, location);
    nativeState = nativeCaptureEntry->addArgument(i64, location);
    // Fill the initial dispatch after encoding discovers every real operation.
    // Its CFG may consume an aggregate draw only for integral programs.
    nativeDispatch = current;
    nativeInitialState = state;
    unit.setCurrent(nativeCaptureEntry);
    state = nativeState;
    auto candidates = materializeCandidates(nativeCandidate, true);
    if (failed(candidates))
      return failure();
    randomizeCandidateValues = *candidates;
    candidateAssignment = nativeCandidate;
  } else {
    for (const Property &property : planned)
      randomizeCandidateValues.push_back(property.currentValue);
    candidateAssignment = currentAssignment;
  }
  uint64_t nextSoftPriority = 0;
  uint64_t nextDeclarationOrder = 0;
  auto assignSoftPriorities = [&](bool inlineConstraints) {
    for (auto [index, root] : llvm::enumerate(children)) {
      if (isReceiverChild(index) ||
          sim::has<sim::metadata::RandomConstraintBlock>(root) ==
              inlineConstraints)
        continue;
      SmallVector<Operation *> items = isa<semantic::SVConstraintListOp>(root)
                                           ? getChildren(root)
                                           : SmallVector<Operation *>{root};
      for (Operation *item : items)
        item->walk<WalkOrder::PreOrder>([&, &root = root](Operation *nested) {
          if (auto expression =
                  dyn_cast<semantic::SVExpressionConstraintOp>(nested)) {
            if (expression.getIsSoft()) {
              softPriorities[expression] = nextSoftPriority++;
              softDeclarationOrder.emplace_back(expression,
                                                nextDeclarationOrder++);
            }
          } else if (isa<semantic::SVDisableSoftConstraintOp>(nested)) {
            uint32_t block = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
            if (auto index =
                    sim::get<sim::metadata::RandomConstraintBlock>(root))
              block = static_cast<uint32_t>(index.getInt());
            SoftDisable disable{nested, nextDeclarationOrder++, block, {}};
            for (Operation *child = nested; child != root;) {
              Operation *parent = child->getParentOp();
              SmallVector<Operation *> branches = getChildren(parent);
              if (isa<semantic::SVImplicationConstraintOp>(parent)) {
                disable.guards.push_back({branches.front(), true});
              } else if (isa<semantic::SVConditionalConstraintOp>(parent)) {
                disable.guards.push_back(
                    {branches.front(), child == branches[1]});
              }
              child = parent;
            }
            softDisables.push_back(std::move(disable));
          }
        });
    }
  };
  // Later declarations have higher priority. Class constraints are frozen in
  // base-to-derived declaration order, and every inline constraint has higher
  // priority than the class constraints it augments.
  assignSoftPriorities(/*inlineConstraints=*/false);
  assignSoftPriorities(/*inlineConstraints=*/true);

  guardPrefixes = SmallVector<GuardPrefix>(1);
  for (Value object = receiver; object;) {
    nonNullReceivers.insert(object);
    auto cast = object.getDefiningOp<sim::SimClassCastOp>();
    object = cast ? cast.getObject() : Value{};
  }
  remainingStorageMaskOperations = uint64_t{1} << 20;
  return success();
}

} // namespace talos::simlowering
