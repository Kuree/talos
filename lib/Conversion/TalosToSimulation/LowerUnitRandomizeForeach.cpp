//===- LowerUnitRandomizeForeach.cpp - randomize() foreach constraints ----===//
//
// The foreach constraints of one randomize() call over dynamic arrays and
// queues that the call does not change: which ones the solver can take, the
// loops that write the state their bodies read into rows, and the encoding of
// their bodies into the constraint program.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "ContainerElementDescriptor.h"
#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"

#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"

using namespace mlir;

namespace talos::simlowering {

/// The loop variable of a foreach over one runtime dimension, or null.
static DictionaryAttr getRuntimeIterator(semantic::SVForeachConstraintOp loop) {
  ArrayAttr dimensions = loop.getLoopDimensions();
  auto dimension = dimensions.size() == 1
                       ? dyn_cast<DictionaryAttr>(dimensions[0])
                       : DictionaryAttr{};
  if (!dimension || !foreach_metadata::hasRuntimeDimension(dimensions) ||
      !dimension.getAs<StringAttr>(foreach_metadata::iteratorPath) ||
      !dimension.getAs<TypeAttr>(foreach_metadata::iteratorType))
    return {};
  return dimension;
}

/// Whether the call waits for the values of random arguments, which the solver
/// chooses in a stage of their own (IEEE 1800-2023 18.5.11).
static bool isStagedCall(Operation *op) {
  auto inputs = sim::get<sim::metadata::RandomGuardInputs>(op);
  return sim::has<sim::metadata::RandomNativeFunction>(op) && inputs &&
         !inputs.getValue().isZero();
}

/// A value that the generated code can compute for each element.
static bool isRowState(Operation *root) {
  return !root->walk([](Operation *op) {
                return isStagedCall(op) ? WalkResult::interrupt()
                                        : WalkResult::advance();
              })
              .wasInterrupted();
}

/// An operation on the candidate that is not the body of a function.
static bool isRowOperation(Operation *op) {
  auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
  return !sim::has<sim::metadata::RandomNativeFunction>(op) &&
         !sim::has<sim::metadata::RandomFunctionExpression>(op) &&
         !sim::has<sim::metadata::RandomFunctionState>(op) &&
         !sim::has<sim::metadata::RandomFunctionConditional>(op) &&
         !sim::has<sim::metadata::RandomFunctionCaseCondition>(op) &&
         !sim::has<sim::metadata::RandomEvaluationInputs>(op) &&
         (!call || (call.getIsSystemCall() &&
                    isIntegralRandomSystemFunction(call.getCalleeName())));
}

bool RandomizeLowering::canEncodeRowExpression(Operation *expression) {
  FailureOr<Type> type = getNormalizedSemanticType(expression);
  if (failed(type) || !sim::getPackedWidth(*type))
    return false;
  if (!dependsOnCandidate(expression))
    return isRowState(expression);
  if (sim::has<sim::metadata::RandomVariable>(expression))
    return !sim::has<sim::metadata::RandomFunctionState>(expression);
  if (!isRowOperation(expression))
    return false;
  SmallVector<Operation *> operands = getChildren(expression);
  auto encodable = [&](Operation *operand) {
    return canEncodeRowExpression(operand);
  };
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(expression)) {
    // The base is a random variable, possibly an array, or a selection of one.
    if (operands.empty() ||
        !llvm::all_of(ArrayRef(operands).drop_front(), encodable))
      return false;
    Operation *base = operands.front();
    while (!sim::has<sim::metadata::RandomVariable>(base)) {
      SmallVector<Operation *> selection = getChildren(base);
      if (!isa<semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp,
               semantic::SVMemberAccessExpressionOp>(base) ||
          selection.empty() || !isRowOperation(base) ||
          !llvm::all_of(ArrayRef(selection).drop_front(), encodable))
        return false;
      base = selection.front();
    }
    return !sim::has<sim::metadata::RandomFunctionState>(base);
  }
  if (auto conditional =
          dyn_cast<semantic::SVConditionalExpressionOp>(expression))
    return conditional.getConditionCount() == 1 &&
           llvm::all_of(conditional.getConditionPatternFlags(),
                        [](int64_t flag) { return flag == 0; }) &&
           llvm::all_of(operands, encodable);
  if (isa<semantic::SVInsideExpressionOp>(expression))
    return llvm::all_of(operands, [&](Operation *item) {
      auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item);
      if (!range)
        return encodable(item);
      return range.getRangeKind() == semantic::SVValueRangeKind::Simple &&
             llvm::all_of(getChildren(range), [&](Operation *endpoint) {
               return isUnboundedEndpoint(endpoint) || encodable(endpoint);
             });
    });
  return isa<semantic::SVCallExpressionOp, semantic::SVUnaryExpressionOp,
             semantic::SVBinaryExpressionOp, semantic::SVConversionExpressionOp,
             semantic::SVConcatenationExpressionOp,
             semantic::SVReplicationExpressionOp>(expression) &&
         llvm::all_of(operands, encodable);
}

bool RandomizeLowering::canEncodeRowConstraint(Operation *constraint) {
  SmallVector<Operation *> operands = getChildren(constraint);
  auto encodable = [&](Operation *nested) {
    return canEncodeRowConstraint(nested);
  };
  if (isa<semantic::SVConstraintListOp>(constraint))
    return llvm::all_of(operands, encodable);
  if (auto expression =
          dyn_cast<semantic::SVExpressionConstraintOp>(constraint))
    return !expression.getIsSoft() && operands.size() == 1 &&
           canEncodeRowExpression(operands.front());
  if (isa<semantic::SVImplicationConstraintOp,
          semantic::SVConditionalConstraintOp>(constraint))
    return !operands.empty() && canEncodeRowExpression(operands.front()) &&
           llvm::all_of(ArrayRef(operands).drop_front(), encodable);
  if (isa<semantic::SVUniquenessConstraintOp>(constraint))
    return llvm::all_of(operands, [&](Operation *member) {
      return canEncodeRowExpression(member);
    });
  if (auto loop = dyn_cast<semantic::SVForeachConstraintOp>(constraint)) {
    if (operands.size() != 2 || !getRuntimeIterator(loop) ||
        dependsOnCandidate(operands.front()))
      return false;
    FailureOr<Type> type = getNormalizedSemanticType(operands.front());
    return succeeded(type) &&
           isa<sim::DynamicArrayType, sim::QueueType>(*type) &&
           isRowState(operands.front()) && encodable(operands.back());
  }
  return false;
}

bool RandomizeLowering::readsSoftSize(Operation *expression) {
  return hasSoftConstraint &&
         expression
             ->walk([&](Operation *nested) {
               auto variable = sim::get<sim::metadata::RandomVariable>(nested);
               uint64_t index = variable ? variable.getValue().getLimitedValue()
                                         : UINT64_MAX;
               return index < planned.size() && planned[index].isContainerSize
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted();
}

bool RandomizeLowering::canEncodeForeachRows() {
#ifdef TALOS_ENABLE_Z3
  // A cyclic plan and one with priority stages cannot read containers yet, and
  // a check of the present values solves nothing.
  if (checkerOnly || hasRandC || hasFunctionPriority)
    return false;
  for (auto [index, root] : llvm::enumerate(children)) {
    if (isReceiverChild(index))
      continue;
    WalkResult result = root->walk<WalkOrder::PreOrder>([&](Operation *nested) {
      if (isStagedCall(nested))
        return WalkResult::interrupt();
      if (!isa<semantic::SVForeachConstraintOp>(nested))
        return WalkResult::advance();
      // Whether a soft size constraint applies depends on the guards of
      // each constraint that reads the size, taken outside of any loop.
      if (!canEncodeRowConstraint(nested) || readsSoftSize(nested))
        return WalkResult::interrupt();
      for (Operation *op = nested; op != root; op = op->getParentOp())
        if (isa<semantic::SVImplicationConstraintOp,
                semantic::SVConditionalConstraintOp>(op->getParentOp()) &&
            readsSoftSize(getChildren(op->getParentOp()).front()))
          return WalkResult::interrupt();
      return WalkResult::skip();
    });
    if (result.wasInterrupted())
      return false;
  }
  return true;
#else
  return false;
#endif
}

LogicalResult RandomizeLowering::captureRowValue(Value value, unsigned width,
                                                 bool isSigned,
                                                 uint32_t &word) {
  SmallVectorImpl<Value> &words = activeRowLoop->words;
  word = static_cast<uint32_t>(words.size());
  for (unsigned offset = 0; offset < width; offset += 64) {
    Value part = value;
    if (offset)
      part = arith::ShRUIOp::create(
          builder, location, part,
          arith::ConstantOp::create(
              builder, location, part.getType(),
              builder.getIntegerAttr(part.getType(), offset)));
    unsigned valueWidth = cast<IntegerType>(part.getType()).getWidth();
    if (valueWidth > 64)
      part = arith::TruncIOp::create(builder, location, i64, part);
    else if (valueWidth < 64)
      part = arith::ExtUIOp::create(builder, location, i64, part);
    words.push_back(part);
  }
  instruction(TALOS_RT_RANDOM_PUSH_ROW_V2, width, isSigned, word);
  return success();
}

// A foreach constraint is the conjunction of its body over the elements
// (IEEE 1800-2023 18.5.7.1). A nested one is too, so each foreach in `root`
// becomes a loop of its own over the combinations of elements that reach it,
// with the guards on the way to it in front of its body.
LogicalResult RandomizeLowering::emitForeachRows(Operation *root) {
  SmallVector<Operation *> loops;
  root->walk<WalkOrder::PreOrder>(
      [&](semantic::SVForeachConstraintOp loop) { loops.push_back(loop); });
  for (auto [index, loop] : llvm::enumerate(loops)) {
    if (failed(emitForeachRows(root, loop)))
      return failure();
    if (index)
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
  }
  return success();
}

LogicalResult RandomizeLowering::emitForeachRows(Operation *root,
                                                 Operation *target) {
  SmallVector<semantic::SVForeachConstraintOp> path;
  for (Operation *op = target;; op = op->getParentOp()) {
    if (auto loop = dyn_cast<semantic::SVForeachConstraintOp>(op))
      path.push_back(loop);
    if (op == root)
      break;
  }
  std::reverse(path.begin(), path.end());

  // Values the body computes do not dominate what follows the loop.
  auto savedArithmetic = emittedArithmeticValues;
  auto savedState = safeStateValues;
  auto savedRawState = safeRawStateValues;
  auto savedInputMasks = argumentInputMasks;
  auto restore = llvm::scope_exit([&] {
    emittedArithmeticValues = std::move(savedArithmetic);
    safeStateValues = std::move(savedState);
    safeRawStateValues = std::move(savedRawState);
    argumentInputMasks = std::move(savedInputMasks);
    activeRowLoop.reset();
  });

  auto descriptor = describeContainerElement(i64, location);
  if (failed(descriptor))
    return failure();
  Value rows = sim::SimContainerCreateOp::create(
      builder, location, sim::QueueType::get(builder.getContext(), i64, 0),
      constant64(0), descriptor->typeID, descriptor->kind, descriptor->flags,
      descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
      builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
      builder.getDenseI32ArrayAttr(descriptor->traceKinds),
      sim::ContainerKind::Queue, UINT64_MAX);
  size_t begin = programInstructions.size();
  instruction(TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 1, false,
              static_cast<uint32_t>(programCaptures.size()));
  programCaptures.push_back(rows);
  hasSequenceQueries = true;

  struct OpenLoop {
    Block *header, *exit;
    Value ordinal;
    StringRef path;
    Value previous;
  };
  SmallVector<OpenLoop> open;
  for (semantic::SVForeachConstraintOp loop : path) {
    DictionaryAttr iterator = getRuntimeIterator(loop);
    FailureOr<Type> type = normalizeSemanticType(
        iterator.getAs<TypeAttr>(foreach_metadata::iteratorType).getValue(),
        getSemanticLocation(loop), function);
    // One that cannot be read has no elements here, and makes the constraint
    // around it invalid where a guard selects it (18.5.12).
    FailureOr<SafeConstraintValue> array =
        safeConstraintValue(getChildren(loop).front());
    if (failed(type) || failed(array))
      return failure();
    Value count =
        sim::SimContainerSizeOp::create(builder, location, i64, array->value);
    Block *header = unit.addBlock();
    Value ordinal = header->addArgument(i64, location);
    Block *body = unit.addBlock();
    Block *exit = unit.addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{constant64(0)});
    unit.setCurrent(header);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, ordinal, count);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    unit.setCurrent(body);
    FailureOr<Value> index =
        unit.convert(ordinal, *type, true, location, /*isSigned=*/true);
    if (failed(index))
      return failure();
    StringRef name =
        iterator.getAs<StringAttr>(foreach_metadata::iteratorPath).getValue();
    open.push_back({header, exit, ordinal, name, values.lookup(name)});
    values[name] = *index;
  }

  activeRowLoop.emplace();
  activeRowLoop->target = target;
  LogicalResult emitted = emitProgramConstraint(root, /*softTarget=*/nullptr);
  for (const OpenLoop &loop : llvm::reverse(open))
    if (loop.previous)
      values[loop.path] = loop.previous;
    else
      values.erase(loop.path);
  if (failed(emitted))
    return failure();
  programInstructions[begin].width =
      static_cast<uint32_t>(activeRowLoop->words.size());
  instruction(TALOS_RT_RANDOM_FOREACH_END_V2, 1, false,
              static_cast<uint32_t>(begin));

  for (Value word : activeRowLoop->words)
    sim::SimQueuePushBackOp::create(builder, location, rows, word);
  for (const OpenLoop &loop : llvm::reverse(open)) {
    Value next =
        arith::AddIOp::create(builder, location, loop.ordinal, constant64(1));
    cf::BranchOp::create(builder, location, loop.header, ValueRange{next});
    unit.setCurrent(loop.exit);
  }
  return success();
}

LogicalResult
RandomizeLowering::emitForeachConstraint(semantic::SVForeachConstraintOp loop,
                                         Operation *softTarget) {
  // A soft constraint inside one keeps the candidate checker, as does one the
  // solver cannot take, so the program holds for every candidate here.
  if (hasRuntimeForeachConstraint || softTarget ||
      (activeRowLoop && activeRowLoop->inBody)) {
    emitLiteral(true);
    return success();
  }
  if (!activeRowLoop)
    return emitForeachRows(loop);
  Operation *body = getChildren(loop).back();
  if (activeRowLoop->target != loop)
    return emitProgramConstraint(body, softTarget);
  activeRowLoop->inBody = true;
  FailureOr<Value> valid = constraintCreationValid(body);
  uint32_t word;
  if (failed(valid) || failed(captureRowValue(*valid, 1, false, word)) ||
      failed(emitProgramConstraint(body, softTarget)))
    return failure();
  instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
  activeRowLoop->inBody = false;
  return success();
}

} // namespace talos::simlowering
