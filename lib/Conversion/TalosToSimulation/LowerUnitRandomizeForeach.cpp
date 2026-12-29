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
  FailureOr<Type> type = queryNormalizedSemanticType(expression);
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
        return encodable(item) ||
               (getStateSequenceElement(item) && !dependsOnCandidate(item) &&
                isRowState(item));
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
    return operands.size() == 1 && canEncodeRowExpression(operands.front());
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
    FailureOr<Type> type = queryNormalizedSemanticType(operands.front());
    return succeeded(type) &&
           isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
               *type) &&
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

static void appendRowWords(OpBuilder &builder, Location location, Value value,
                           unsigned width, SmallVectorImpl<Value> &words) {
  auto i64 = builder.getI64Type();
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
}

LogicalResult RandomizeLowering::captureRowValue(Value value, unsigned width,
                                                 bool isSigned,
                                                 uint32_t &word) {
  SmallVectorImpl<Value> &words = activeRowLoop->words;
  word = static_cast<uint32_t>(words.size());
  appendRowWords(builder, location, value, width, words);
  instruction(TALOS_RT_RANDOM_PUSH_ROW_V2, width, isSigned, word);
  return success();
}

FailureOr<Value> RandomizeLowering::createRowQueue() {
  auto descriptor = describeContainerElement(i64, location);
  if (failed(descriptor))
    return failure();
  return sim::SimContainerCreateOp::create(
             builder, location,
             sim::QueueType::get(builder.getContext(), i64, 0), constant64(0),
             descriptor->typeID, descriptor->kind, descriptor->flags,
             descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
             builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
             builder.getDenseI32ArrayAttr(descriptor->traceKinds),
             sim::ContainerKind::Queue, UINT64_MAX)
      .getResult();
}

void RandomizeLowering::pushRow(Value rows) {
  for (Value word : activeRowLoop->words)
    sim::SimQueuePushBackOp::create(builder, location, rows, word);
}

// Membership in an array compares with each element, whose X and Z bits match
// any bit (IEEE 1800-2023 11.4.13). `unknown` has the X and Z bits of the
// value, which match only those. With `possible` they match every bit, which
// tells whether the comparison with an element is true or X.
LogicalResult RandomizeLowering::emitSequenceMatch(Operation *value,
                                                   Operation *unknown,
                                                   Operation *sequence,
                                                   bool signExtend,
                                                   bool possible) {
  auto element = getStateSequenceElement(sequence);
  auto width = expressionWidth(value);
  if (!element || failed(width))
    return failure();
  unsigned precision = std::max(*width, element->width);
  // The value is the same for each element. Keep its bits for the body, and
  // leave a true constant on the stack in their place.
  auto store = [&](Operation *operand) -> FailureOr<uint32_t> {
    if (failed(emitProgramExpression(operand)))
      return failure();
    instruction(TALOS_RT_RANDOM_CAST_V1, precision,
                UnitLowering::isSignedNode(operand));
    uint32_t slot = static_cast<uint32_t>(programTemporaryCount++);
    instruction(TALOS_RT_RANDOM_STORE_VALUE_V1, precision, false, slot);
    instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1, precision, false, slot);
    instruction(TALOS_RT_RANDOM_EQ_V1, 1);
    return slot;
  };
  FailureOr<uint32_t> valueSlot = store(value);
  FailureOr<uint32_t> unknownSlot =
      unknown ? store(unknown) : FailureOr<uint32_t>(0);
  // One that cannot be read has no elements here (18.5.12).
  FailureOr<SafeConstraintValue> array = safeConstraintValue(sequence);
  if (failed(valueSlot) || failed(unknownSlot) || failed(array))
    return failure();

  FailureOr<Value> rows;
  Value start;
  if (activeRowLoop) {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointAfterValue(activeRowLoop->outermostRows);
    rows = createRowQueue();
  } else {
    rows = createRowQueue();
  }
  if (failed(rows))
    return failure();
  if (activeRowLoop)
    start = sim::SimContainerSizeOp::create(builder, location, i64, *rows);
  size_t begin = programInstructions.size();
  instruction(TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 1, false,
              static_cast<uint32_t>(programCaptures.size()));
  programCaptures.push_back(*rows);
  hasSequenceQueries = true;

  // Emit one row per singular element, even when a fixed dimension is
  // expanded inside a run-time loop. All rows share one solver predicate.
  unsigned planeWords = llvm::divideCeil(element->width, 64u);
  bool hasUnknown = false;
  auto results = unit.foldSingularValues(
      array->value, *rows, location,
      [&](Value queue, Value entry) -> FailureOr<Value> {
        auto planes = unit.elementPlanes(entry, location);
        if (failed(planes))
          return failure();
        SmallVector<Value> words;
        appendRowWords(builder, location, planes->first, element->width, words);
        hasUnknown = bool(planes->second);
        if (hasUnknown)
          appendRowWords(builder, location, planes->second, element->width,
                         words);
        for (Value word : words)
          sim::SimQueuePushBackOp::create(builder, location, queue, word);
        return queue;
      });
  if (failed(results))
    return failure();
  programInstructions[begin].width = planeWords * (hasUnknown ? 2 : 1);
  auto pushElement = [&](unsigned word) {
    instruction(TALOS_RT_RANDOM_PUSH_ROW_V2, element->width, signExtend, word);
    instruction(TALOS_RT_RANDOM_CAST_V1, precision, signExtend);
  };
  instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1, precision, false, *valueSlot);
  pushElement(0);
  instruction(TALOS_RT_RANDOM_BIT_XOR_V1, precision);
  if (unknown) {
    instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1, precision, false, *unknownSlot);
    if (possible)
      instruction(TALOS_RT_RANDOM_BIT_NOT_V1, precision);
    instruction(possible ? TALOS_RT_RANDOM_BIT_AND_V1
                         : TALOS_RT_RANDOM_BIT_OR_V1,
                precision);
  }
  if (hasUnknown) {
    pushElement(planeWords);
    instruction(TALOS_RT_RANDOM_BIT_NOT_V1, precision);
    instruction(TALOS_RT_RANDOM_BIT_AND_V1, precision);
  }
  instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, precision);
  instruction(TALOS_RT_RANDOM_EQ_V1, 1);
  instruction(TALOS_RT_RANDOM_FOREACH_END_V2, 1, false,
              static_cast<uint32_t>(begin), /*immediate=*/1);
  if (activeRowLoop) {
    // The row of the enclosing body holds its part of the queue.
    programInstructions[begin].immediate = activeRowLoop->words.size();
    activeRowLoop->words.push_back(start);
    activeRowLoop->words.push_back(
        sim::SimContainerSizeOp::create(builder, location, i64, *rows));
  }
  if (unknown)
    instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
  instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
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
  size_t begin = programInstructions.size();
  if (failed(emitForeachRows(root, target, [&] {
        return emitProgramConstraint(root, /*softTarget=*/nullptr);
      })))
    return failure();
  instruction(TALOS_RT_RANDOM_FOREACH_END_V2, 1, false,
              static_cast<uint32_t>(begin));
  return success();
}

// A soft constraint in a foreach is one of its own for each element, and those
// of later iterations have the higher priority (IEEE 1800-2023 18.5.13.1). So
// the place of one among the others is, for each foreach around it from the
// outermost, the place of the foreach itself and the iteration, and then its
// own place in the body.
LogicalResult RandomizeLowering::emitForeachSoftRows(
    Operation *root, semantic::SVExpressionConstraintOp soft, uint32_t block,
    function_ref<LogicalResult()> emitDisablers) {
  unsigned places = 1;
  Operation *target = nullptr;
  for (Operation *op = soft; op != root; op = op->getParentOp())
    if (isa<semantic::SVForeachConstraintOp>(op->getParentOp())) {
      places += 2;
      if (!target)
        target = op->getParentOp();
    }
  if (failed(emitForeachRows(root, target, [&]() -> LogicalResult {
        SmallVectorImpl<Value> &words = activeRowLoop->words;
        for (auto [loop, iteration] : activeRowLoop->iterations) {
          uint64_t first = UINT64_MAX;
          loop->walk([&](semantic::SVExpressionConstraintOp nested) {
            if (nested.getIsSoft())
              first = std::min(first, softPriorities.lookup(nested));
          });
          words.push_back(constant64(first));
          words.push_back(iteration);
        }
        words.push_back(constant64(softPriorities.lookup(soft)));
        return success(succeeded(emitProgramConstraint(root, soft)) &&
                       succeeded(emitDisablers()));
      })))
    return failure();
  instruction(TALOS_RT_RANDOM_END_SOFT_ROWS_V2, places, false, block,
              softPriorities.lookup(soft));
  return success();
}

LogicalResult
RandomizeLowering::emitForeachRows(Operation *root, Operation *target,
                                   function_ref<LogicalResult()> emitBody) {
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
  auto savedPositions = randomObjectPositions;
  auto savedInputMasks = argumentInputMasks;
  auto restore = llvm::scope_exit([&] {
    emittedArithmeticValues = std::move(savedArithmetic);
    safeStateValues = std::move(savedState);
    safeRawStateValues = std::move(savedRawState);
    randomObjectPositions = std::move(savedPositions);
    argumentInputMasks = std::move(savedInputMasks);
    activeRowLoop.reset();
  });

  FailureOr<Value> rows = createRowQueue();
  if (failed(rows))
    return failure();
  size_t begin = programInstructions.size();
  instruction(TALOS_RT_RANDOM_FOREACH_BEGIN_V2, 1, false,
              static_cast<uint32_t>(programCaptures.size()));
  programCaptures.push_back(*rows);
  hasSequenceQueries = true;
  activeRowLoop.emplace();
  activeRowLoop->target = target;
  activeRowLoop->outermostRows = *rows;

  std::function<LogicalResult(ArrayRef<semantic::SVForeachConstraintOp>)>
      emitLoops = [&](ArrayRef<semantic::SVForeachConstraintOp> loops)
      -> LogicalResult {
    if (loops.empty()) {
      if (failed(emitBody()))
        return failure();
      pushRow(*rows);
      return success();
    }
    // One that cannot be read has no elements here, and makes the constraint
    // around it invalid where a guard selects it (18.5.12).
    FailureOr<SafeConstraintValue> array =
        safeConstraintValue(getChildren(loops.front()).front());
    if (failed(array))
      return failure();
    auto results = unit.lowerElementLoop(
        array->value, constant64(0), location,
        [&](Value index, ValueRange carried) -> FailureOr<SmallVector<Value>> {
          activeRowLoop->iterations.push_back({loops.front(), carried.front()});
          if (failed(withIterator(loops.front(), array->value, index, [&] {
                return emitLoops(loops.drop_front());
              })))
            return failure();
          activeRowLoop->iterations.pop_back();
          return SmallVector<Value>{arith::AddIOp::create(
              builder, location, carried.front(), constant64(1))};
        });
    return success(succeeded(results));
  };
  if (failed(emitLoops(path)))
    return failure();
  programInstructions[begin].width =
      static_cast<uint32_t>(activeRowLoop->words.size());
  return success();
}

LogicalResult
RandomizeLowering::withIterator(semantic::SVForeachConstraintOp loop,
                                Value collection, Value index,
                                function_ref<LogicalResult()> body) {
  DictionaryAttr iterator = getRuntimeIterator(loop);
  if (!iterator) {
    emitError(getSemanticLocation(loop))
        << "runtime foreach constraint metadata is malformed";
    return failure();
  }
  FailureOr<Type> type = normalizeSemanticType(
      iterator.getAs<TypeAttr>(foreach_metadata::iteratorType).getValue(),
      getSemanticLocation(loop), function);
  if (failed(type))
    return failure();
  auto associative = dyn_cast<sim::AssocArrayType>(collection.getType());
  FailureOr<Value> value =
      unit.convert(index, *type, !associative || associative.getSignedKey(),
                   location, /*targetSigned=*/true);
  if (failed(value))
    return failure();
  StringRef name =
      iterator.getAs<StringAttr>(foreach_metadata::iteratorPath).getValue();
  Value previous = values.lookup(name);
  values[name] = *value;
  LogicalResult result = body();
  if (previous)
    values[name] = previous;
  else
    values.erase(name);
  return result;
}

LogicalResult
RandomizeLowering::emitForeachConstraint(semantic::SVForeachConstraintOp loop,
                                         Operation *softTarget) {
  // One that the solver cannot take keeps the candidate checker, so the program
  // holds for every candidate here.
  if (hasRuntimeForeachConstraint || (softTarget && !activeRowLoop) ||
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
  if (softTarget) {
    // The hard constraint of the same item rejects an error in the body.
    LogicalResult emitted = emitProgramConstraint(body, softTarget);
    activeRowLoop->inBody = false;
    return emitted;
  }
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
