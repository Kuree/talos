//===- LowerUnitContainers.cpp - Lower container methods ---------------===//

#include "LowerUnit.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "llvm/ADT/StringSwitch.h"

#include <initializer_list>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

namespace {

enum class ArrayMethod {
  Unknown,
  Size,
  Num,
  Exists,
  Delete,
  First,
  Last,
  Next,
  Prev,
  Insert,
  PopBack,
  PopFront,
  PushBack,
  PushFront,
  Reverse,
  Shuffle,
  Sort,
  RSort,
  Sum,
  Product,
  And,
  Or,
  Xor,
  Find,
  FindIndex,
  FindFirst,
  FindFirstIndex,
  FindLast,
  FindLastIndex,
  Map,
  Min,
  Max,
  Unique,
  UniqueIndex,
};

ArrayMethod classifyArrayMethod(StringRef name) {
  return llvm::StringSwitch<ArrayMethod>(name)
      .Case("size", ArrayMethod::Size)
      .Case("num", ArrayMethod::Num)
      .Case("exists", ArrayMethod::Exists)
      .Case("delete", ArrayMethod::Delete)
      .Case("first", ArrayMethod::First)
      .Case("last", ArrayMethod::Last)
      .Case("next", ArrayMethod::Next)
      .Case("prev", ArrayMethod::Prev)
      .Case("insert", ArrayMethod::Insert)
      .Case("pop_back", ArrayMethod::PopBack)
      .Case("pop_front", ArrayMethod::PopFront)
      .Case("push_back", ArrayMethod::PushBack)
      .Case("push_front", ArrayMethod::PushFront)
      .Case("reverse", ArrayMethod::Reverse)
      .Case("shuffle", ArrayMethod::Shuffle)
      .Case("sort", ArrayMethod::Sort)
      .Case("rsort", ArrayMethod::RSort)
      .Case("sum", ArrayMethod::Sum)
      .Case("product", ArrayMethod::Product)
      .Case("and", ArrayMethod::And)
      .Case("or", ArrayMethod::Or)
      .Case("xor", ArrayMethod::Xor)
      .Case("find", ArrayMethod::Find)
      .Case("find_index", ArrayMethod::FindIndex)
      .Case("find_first", ArrayMethod::FindFirst)
      .Case("find_first_index", ArrayMethod::FindFirstIndex)
      .Case("find_last", ArrayMethod::FindLast)
      .Case("find_last_index", ArrayMethod::FindLastIndex)
      .Case("map", ArrayMethod::Map)
      .Case("min", ArrayMethod::Min)
      .Case("max", ArrayMethod::Max)
      .Case("unique", ArrayMethod::Unique)
      .Case("unique_index", ArrayMethod::UniqueIndex)
      .Default(ArrayMethod::Unknown);
}

} // namespace

LogicalResult UnitLowering::sortSmallArray(Value receiver, Value keys,
                                           Value size, Type keyType,
                                           ArrayOrderPredicate precedes,
                                           Location location) {
  Value zero = arith::ConstantOp::create(
      builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  Block *nextKey = addBlock();
  nextKey->addArgument(builder.getI64Type(), location);
  Block *insertKey = addBlock();
  insertKey->addArgument(builder.getI64Type(), location);
  Block *compare = addBlock();
  Block *swap = addBlock();
  Block *advance = addBlock();
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, nextKey, ValueRange{one});

  setCurrent(nextKey);
  Value position = nextKey->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, position, size);
  cf::CondBranchOp::create(builder, location, more, insertKey,
                           ValueRange{position}, exit, ValueRange{});
  setCurrent(insertKey);
  Value current = insertKey->getArgument(0);
  Value hasPrevious = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, current, zero);
  cf::CondBranchOp::create(builder, location, hasPrevious, compare, advance);
  setCurrent(compare);
  Value previous = arith::SubIOp::create(builder, location, current, one);
  Value currentKey = sim::SimContainerReadOp::create(builder, location, keyType,
                                                     keys, current);
  Value previousKey = sim::SimContainerReadOp::create(builder, location,
                                                      keyType, keys, previous);
  FailureOr<Value> move = precedes(currentKey, previousKey);
  if (failed(move))
    return failure();
  cf::CondBranchOp::create(builder, location, *move, swap, advance);
  setCurrent(swap);
  sim::SimContainerSwapOp::create(builder, location, receiver, previous,
                                  current);
  if (receiver != keys)
    sim::SimContainerSwapOp::create(builder, location, keys, previous, current);
  cf::BranchOp::create(builder, location, insertKey, ValueRange{previous});

  setCurrent(advance);
  Value next = arith::AddIOp::create(builder, location, position, one);
  cf::BranchOp::create(builder, location, nextKey, ValueRange{next});
  setCurrent(exit);
  return success();
}

FailureOr<Value> UnitLowering::mergeArraySortOrder(Value keys, Value size,
                                                   Type keyType,
                                                   ArrayOrderPredicate precedes,
                                                   Location location) {
  Type indexType = builder.getI64Type();
  auto indexArrayType =
      sim::DynamicArrayType::get(function.getContext(), indexType);
  FailureOr<ContainerElementDescriptor> indexDescriptor =
      describeContainerElement(indexType, location);
  if (failed(indexDescriptor))
    return failure();
  auto createIndexArray = [&]() -> Value {
    return sim::SimContainerCreateOp::create(
        builder, location, indexArrayType, size, indexDescriptor->typeID,
        indexDescriptor->kind, indexDescriptor->flags,
        indexDescriptor->valueSize, indexDescriptor->alignment,
        indexDescriptor->bitWidth,
        builder.getDenseI64ArrayAttr(indexDescriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(indexDescriptor->traceKinds),
        sim::ContainerKind::DynamicArray, 0);
  };
  Value order = createIndexArray();
  Value scratch = createIndexArray();
  // Relational comparisons involving X/Z yield X (IEEE 1800-2023 11.4.4,
  // LRM lines 17885–17888). The previous adjacent comparisons also kept
  // unordered real keys in place. Assign each such key its own run so the
  // merge retains it and sorts the comparable runs on either side.
  Value segments;
  if (isa_and_nonnull<sim::LogicType>(sim::getPackedScalarType(keyType)) ||
      isa<FloatType>(keyType))
    segments = createIndexArray();
  Value zero = arith::ConstantOp::create(builder, location, indexType,
                                         builder.getI64IntegerAttr(0));
  Value one = arith::ConstantOp::create(builder, location, indexType,
                                        builder.getI64IntegerAttr(1));
  Block *initialize = addBlock();
  initialize->addArgument(indexType, location);
  SmallVector<Value> initial{zero};
  if (segments) {
    initialize->addArgument(indexType, location);
    initial.push_back(zero);
  }
  Block *initBody = addBlock();
  Block *initDone = addBlock();
  cf::BranchOp::create(builder, location, initialize, initial);
  setCurrent(initialize);
  Value index = initialize->getArgument(0);
  Value needsIndex = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, index, size);
  cf::CondBranchOp::create(builder, location, needsIndex, initBody, initDone);
  setCurrent(initBody);
  sim::SimContainerWriteOp::create(builder, location, order, index, index);
  SmallVector<Value> next{arith::AddIOp::create(builder, location, index, one)};
  if (segments) {
    Value key = sim::SimContainerReadOp::create(builder, location, keyType,
                                                keys, index);
    FailureOr<Value> comparable = conditionalEqual(key, key, keyType, location);
    if (failed(comparable))
      return failure();
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value barrier =
        arith::XOrIOp::create(builder, location, *comparable, trueValue);
    Value step = arith::ExtUIOp::create(builder, location, indexType, barrier);
    Value segment = arith::AddIOp::create(builder, location,
                                          initialize->getArgument(1), step);
    sim::SimContainerWriteOp::create(builder, location, segments, index,
                                     segment);
    next.push_back(arith::AddIOp::create(builder, location, segment, step));
  }
  cf::BranchOp::create(builder, location, initialize, next);
  setCurrent(initDone);

  auto sortBlock = [&](std::initializer_list<Type> types) {
    Block *block = addBlock();
    for (Type type : types)
      block->addArgument(type, location);
    return block;
  };
  auto before = [&](Value lhs, Value rhs) -> Value {
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                 lhs, rhs);
  };
  auto readIndex = [&](Value indices, Value index) -> Value {
    return sim::SimContainerReadOp::create(builder, location, indexType,
                                           indices, index);
  };
  auto add = [&](Value lhs, Value rhs) -> Value {
    return arith::AddIOp::create(builder, location, lhs, rhs);
  };
  auto minimum = [&](Value lhs, Value rhs) -> Value {
    return arith::MinUIOp::create(builder, location, lhs, rhs);
  };
  Block *pass = sortBlock({indexType, indexArrayType, indexArrayType});
  Block *run = sortBlock({indexType});
  Block *startMerge = addBlock();
  Block *merge = sortBlock({indexType, indexType, indexType});
  Block *leftReady = addBlock();
  Block *rightOnly = addBlock();
  Block *compare = addBlock();
  Block *takeLeft = addBlock();
  Block *takeRight = addBlock();
  Block *advancePass = addBlock();
  Block *permutation = sortBlock({indexArrayType});
  cf::BranchOp::create(builder, location, pass,
                       ValueRange{one, order, scratch});

  setCurrent(pass);
  Value runWidth = pass->getArgument(0);
  Value input = pass->getArgument(1);
  Value output = pass->getArgument(2);
  cf::CondBranchOp::create(builder, location, before(runWidth, size), run,
                           ValueRange{zero}, permutation, ValueRange{input});

  setCurrent(run);
  Value start = run->getArgument(0);
  cf::CondBranchOp::create(builder, location, before(start, size), startMerge,
                           advancePass);
  setCurrent(startMerge);
  Value middle = minimum(add(start, runWidth), size);
  Value end = minimum(add(middle, runWidth), size);
  cf::BranchOp::create(builder, location, merge,
                       ValueRange{start, middle, start});
  setCurrent(merge);
  Value left = merge->getArgument(0);
  Value right = merge->getArgument(1);
  Value position = merge->getArgument(2);
  cf::CondBranchOp::create(builder, location, before(left, middle), leftReady,
                           rightOnly);
  setCurrent(leftReady);
  cf::CondBranchOp::create(builder, location, before(right, end), compare,
                           takeLeft);
  setCurrent(rightOnly);
  cf::CondBranchOp::create(builder, location, before(right, end), takeRight,
                           ValueRange{}, run, ValueRange{end});
  setCurrent(compare);
  Value leftIndex = readIndex(input, left);
  Value rightIndex = readIndex(input, right);
  Value leftKey = sim::SimContainerReadOp::create(builder, location, keyType,
                                                  keys, leftIndex);
  Value rightKey = sim::SimContainerReadOp::create(builder, location, keyType,
                                                   keys, rightIndex);
  FailureOr<Value> rightFirst = precedes(rightKey, leftKey);
  if (failed(rightFirst))
    return failure();
  if (segments) {
    // The left run precedes the right run in original index order. Its
    // segment can only sort after the right key within the same segment.
    Value leftSegment = readIndex(segments, leftIndex);
    Value rightSegment = readIndex(segments, rightIndex);
    Value sameSegment = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, leftSegment, rightSegment);
    rightFirst = Value(
        arith::AndIOp::create(builder, location, *rightFirst, sameSegment));
  }
  cf::CondBranchOp::create(builder, location, *rightFirst, takeRight, takeLeft);
  setCurrent(takeLeft);
  sim::SimContainerWriteOp::create(builder, location, output, position,
                                   readIndex(input, left));
  cf::BranchOp::create(builder, location, merge,
                       ValueRange{add(left, one), right, add(position, one)});
  setCurrent(takeRight);
  sim::SimContainerWriteOp::create(builder, location, output, position,
                                   readIndex(input, right));
  cf::BranchOp::create(builder, location, merge,
                       ValueRange{left, add(right, one), add(position, one)});

  setCurrent(advancePass);
  Value nextWidth = minimum(add(runWidth, runWidth), size);
  cf::BranchOp::create(builder, location, pass,
                       ValueRange{nextWidth, output, input});

  setCurrent(permutation);
  return permutation->getArgument(0);
}

void UnitLowering::applyArraySortOrder(Value receiver, Value sorted, Value size,
                                       Location location) {
  Type indexType = builder.getI64Type();
  Value zero = arith::ConstantOp::create(builder, location, indexType,
                                         builder.getIntegerAttr(indexType, 0));
  Value one = arith::ConstantOp::create(builder, location, indexType,
                                        builder.getIntegerAttr(indexType, 1));
  auto sortBlock = [&](std::initializer_list<Type> types) {
    Block *block = addBlock();
    for (Type type : types)
      block->addArgument(type, location);
    return block;
  };
  auto before = [&](Value lhs, Value rhs) -> Value {
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                 lhs, rhs);
  };
  auto readIndex = [&](Value indices, Value index) -> Value {
    return sim::SimContainerReadOp::create(builder, location, indexType,
                                           indices, index);
  };
  auto add = [&](Value lhs, Value rhs) -> Value {
    return arith::AddIOp::create(builder, location, lhs, rhs);
  };
  // Apply each permutation cycle with element swaps so queue references
  // continue to identify the original elements.
  Block *anchorLoop = sortBlock({indexType});
  Block *cycle = sortBlock({indexType});
  Block *swap = addBlock();
  Block *cycleDone = addBlock();
  Block *exit = addBlock();
  cf::BranchOp::create(builder, location, anchorLoop, ValueRange{zero});

  setCurrent(anchorLoop);
  Value anchor = anchorLoop->getArgument(0);
  cf::CondBranchOp::create(builder, location, before(anchor, size), cycle,
                           ValueRange{anchor}, exit, ValueRange{});
  setCurrent(cycle);
  Value current = cycle->getArgument(0);
  Value next = readIndex(sorted, current);
  sim::SimContainerWriteOp::create(builder, location, sorted, current, current);
  Value closed = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::eq, next, anchor);
  cf::CondBranchOp::create(builder, location, closed, cycleDone, swap);
  setCurrent(swap);
  sim::SimContainerSwapOp::create(builder, location, receiver, current, next);
  cf::BranchOp::create(builder, location, cycle, ValueRange{next});
  setCurrent(cycleDone);
  cf::BranchOp::create(builder, location, anchorLoop,
                       ValueRange{add(anchor, one)});

  setCurrent(exit);
}

LogicalResult UnitLowering::lookupUniqueHashKey(Value seen, Value lookupKey,
                                                Value candidate,
                                                Value inputIndex, Block *append,
                                                Block *outerStep,
                                                Location location) {
  Value present = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value valueSet = seen;
  if (auto logicKey = dyn_cast<sim::LogicType>(lookupKey.getType())) {
    auto tableType = cast<sim::AssocArrayType>(seen.getType());
    auto valueSetType = cast<sim::AssocArrayType>(tableType.getElementType());
    auto bitsType = cast<IntegerType>(tableType.getKeyType());
    // The mask selects a value set. Its members preserve both known ones
    // and the positions of Z bits, which distinguishes XZ from ZX.
    auto ones = builder.getIntegerAttr(bitsType,
                                       APInt::getAllOnes(bitsType.getWidth()));
    Value bits =
        sim::SimLogicToBitsOp::create(builder, location, bitsType, lookupKey);
    Value known =
        sim::SimLogicFromBitsOp::create(builder, location, logicKey, bits);
    Value unknown = sim::SimLogicCaseDifferenceMaskOp::create(
        builder, location, bitsType, lookupKey, known);
    Value highImpedance = sim::SimLogicConstantOp::create(builder, location,
                                                          logicKey, ones, ones);
    Value differsFromZ = sim::SimLogicCaseDifferenceMaskOp::create(
        builder, location, bitsType, lookupKey, highImpedance);
    Value mask = arith::ConstantOp::create(builder, location, bitsType, ones);
    Value z = arith::XOrIOp::create(builder, location, differsFromZ, mask);
    lookupKey = arith::OrIOp::create(builder, location, bits, z);

    // The table belongs to this method, so that a missing set is no read of a
    // nonexistent entry of the source (7.8.6). One lookup finds the set or null.
    Value currentSet =
        sim::SimAssocReadOp::create(builder, location, valueSetType, seen,
                                    unknown, /*quiet=*/true);
    Value missing = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), currentSet);
    Block *createSet = addBlock();
    Block *setReady = addBlock();
    cf::CondBranchOp::create(builder, location, missing, createSet, setReady);
    setCurrent(createSet);
    FailureOr<Value> newSet = createAssocArray(valueSetType, location);
    if (failed(newSet))
      return failure();
    // The outer store copies the nested array. Insert the first entry
    // before storing it so the copy includes that representative.
    sim::SimAssocWriteOp::create(builder, location, *newSet, lookupKey,
                                 present);
    sim::SimAssocWriteOp::create(builder, location, seen, unknown, *newSet);
    cf::BranchOp::create(builder, location, append,
                         ValueRange{candidate, inputIndex});
    setCurrent(setReady);
    valueSet = currentSet;
  }

  Value existing = sim::SimAssocExistsOp::create(
      builder, location, builder.getI1Type(), valueSet, lookupKey);
  Block *insert = addBlock();
  cf::CondBranchOp::create(builder, location, existing, outerStep,
                           ValueRange{inputIndex}, insert, ValueRange{});
  setCurrent(insert);
  sim::SimAssocWriteOp::create(builder, location, valueSet, lookupKey, present);
  cf::BranchOp::create(builder, location, append,
                       ValueRange{candidate, inputIndex});
  return success();
}

FailureOr<Value> UnitLowering::lowerArrayMethod(semantic::SVCallExpressionOp op,
                                                Value receiverOverride,
                                                Value iteratorKeys) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  bool withClause = op.getHasIteratorExpression();
  if ((withClause && children.size() != 2u) ||
      (!withClause && children.empty())) {
    emitError(location) << "malformed array-method expression inventory";
    return failure();
  }
  Operation *receiverNode = withClause ? children.back() : children.front();
  Operation *clause = withClause ? children.front() : nullptr;
  StringRef methodName = op.getCalleeName();
  ArrayMethod method = classifyArrayMethod(methodName);
  bool mutatesReceiver = getMutatedReceiver(op) != nullptr;
  FailureOr<Type> semanticReceiverType =
      getNormalizedSemanticType(receiverNode);
  if (failed(semanticReceiverType))
    return failure();
  Type sourceElementType;
  if (auto sourceType =
          receiverNode->getAttrOfType<TypeAttr>("semantic_type")) {
    Type type = sourceType.getValue();
    if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
      sourceElementType = array.getElementType();
    else if (auto array = dyn_cast<semantic::UnpackedArrayType>(type))
      sourceElementType = array.getElementType();
    else if (auto array = dyn_cast<semantic::DynArrayType>(type))
      sourceElementType = array.getElementType();
    else if (auto array = dyn_cast<semantic::AssocArrayType>(type))
      sourceElementType = array.getElementType();
    else if (auto queue = dyn_cast<semantic::QueueType>(type))
      sourceElementType = queue.getElementType();
  }
  bool elementSigned =
      sourceElementType && isSignedSemanticType(sourceElementType);
  bool fixedReceiver = isa<sim::UnpackedArrayType>(*semanticReceiverType);
  if (fixedReceiver && mutatesReceiver && !receiverOverride) {
    auto fixed = cast<sim::UnpackedArrayType>(*semanticReceiverType);
    FailureOr<CapturedLValue> captured = captureLValue(receiverNode, location);
    FailureOr<Value> aggregate = succeeded(captured)
                                     ? loadCapturedLValue(*captured, location)
                                     : FailureOr<Value>(failure());
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(fixed.getElementType(), location);
    if (failed(captured) || failed(aggregate) || failed(descriptor))
      return failure();
    uint64_t count = sim::getAggregateNumElements(fixed);
    Value size =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(count));
    Type temporaryType = sim::DynamicArrayType::get(function.getContext(),
                                                    fixed.getElementType());
    Value temporary = sim::SimContainerCreateOp::create(
        builder, location, temporaryType, size, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::DynamicArray, 0);
    std::optional<uint64_t> elementSpan =
        sim::getArrayElementStorageStride(fixed);
    if (!elementSpan || *elementSpan == 0)
      return failure();
    sim::SimContainerImportFixedOp::create(builder, location, temporary,
                                           *aggregate, *elementSpan);
    Type keyType =
        sim::QueueType::get(function.getContext(), builder.getI64Type(), 0);
    FailureOr<ContainerElementDescriptor> keyDescriptor =
        describeContainerElement(builder.getI64Type(), location);
    if (failed(keyDescriptor))
      return failure();
    Value keys = sim::SimContainerCreateOp::create(
        builder, location, keyType, size, keyDescriptor->typeID,
        keyDescriptor->kind, keyDescriptor->flags, keyDescriptor->valueSize,
        keyDescriptor->alignment, keyDescriptor->bitWidth,
        builder.getDenseI64ArrayAttr(keyDescriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(keyDescriptor->traceKinds),
        sim::ContainerKind::Queue, UINT64_MAX);
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value left =
        arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                  builder.getI64IntegerAttr(fixed.getLeft()));
    auto sourceIndex = [&](Value ordinal) -> Value {
      return fixed.getLeft() <= fixed.getRight()
                 ? Value(
                       arith::AddIOp::create(builder, location, left, ordinal))
                 : Value(
                       arith::SubIOp::create(builder, location, left, ordinal));
    };
    Block *populateHeader = addBlock();
    populateHeader->addArgument(builder.getI64Type(), location);
    Block *populateBody = addBlock();
    Block *populated = addBlock();
    cf::BranchOp::create(builder, location, populateHeader, ValueRange{zero});
    setCurrent(populateHeader);
    Value ordinal = populateHeader->getArgument(0);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, ordinal, size);
    cf::CondBranchOp::create(builder, location, more, populateBody,
                             ValueRange{}, populated, ValueRange{});
    setCurrent(populateBody);
    Value fixedIndex = sourceIndex(ordinal);
    sim::SimContainerWriteOp::create(builder, location, keys, ordinal,
                                     fixedIndex);
    Value next = arith::AddIOp::create(builder, location, ordinal, one);
    cf::BranchOp::create(builder, location, populateHeader, ValueRange{next});
    setCurrent(populated);
    FailureOr<Value> result = lowerArrayMethod(op, temporary, keys);
    if (failed(result))
      return failure();
    Value updated = sim::SimContainerExportFixedOp::create(
        builder, location, fixed, temporary, *elementSpan);
    if (failed(writeCapturedLValue(*captured, updated, false, false, location,
                                   Value{}, StoredValue::Owned)))
      return failure();
    return *result;
  }
  FailureOr<Value> receiver;
  std::optional<CapturedLValue> capturedReceiver;
  Value commitCondition, existing, epoch, ownerReference, usesAssocDefault;
  if (receiverOverride) {
    receiver = receiverOverride;
  } else if (mutatesReceiver) {
    FailureOr<CapturedLValue> captured = captureLValue(receiverNode, location);
    FailureOr<Value> loaded = succeeded(captured)
                                  ? loadCapturedLValue(*captured, location)
                                  : FailureOr<Value>(failure());
    if (failed(captured) || failed(loaded))
      return failure();
    // Assignments already establish container value semantics by cloning at
    // the publication boundary. A mutating method must operate on the existing
    // container identity in place so surviving element references stay current
    // (IEEE 1800-2023 7.10.3, 13.5.2), cloning and publishing back only when
    // the target was unallocated or came from a missing associative default
    // (7.8.7, 7.9.11).
    Value wasNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *loaded);
    FailureOr<Value> usesDefault =
        containerLValueUsesAssocDefault(*captured, location);
    if (failed(usesDefault))
      return failure();
    usesAssocDefault = *usesDefault;
    Value updated = *loaded;
    if (usesAssocDefault) {
      Block *cloneBlock = addBlock();
      Block *ready = addBlock();
      ready->addArgument((*loaded).getType(), location);
      cf::CondBranchOp::create(builder, location, usesAssocDefault, cloneBlock,
                               ValueRange{}, ready, ValueRange{*loaded});
      setCurrent(cloneBlock);
      Value cloned = cloneSequentialValue(*loaded, location);
      cf::BranchOp::create(builder, location, ready, ValueRange{cloned});
      setCurrent(ready);
      updated = ready->getArgument(0);
    }
    commitCondition =
        usesAssocDefault
            ? Value(arith::OrIOp::create(builder, location, wasNull,
                                         usesAssocDefault))
            : wasNull;
    FailureOr<Value> allocated = ensureSequentialContainer(updated, location);
    if (failed(allocated))
      return failure();
    ownerReference = containerOwnerReference(*captured);
    if (ownerReference) {
      existing = *loaded;
      epoch = containerEpoch(ownerReference, existing, location);
    }
    capturedReceiver.emplace(std::move(*captured));
    receiver = *allocated;
  } else {
    receiver = lowerExpression(receiverNode);
  }
  if (failed(receiver))
    return failure();
  Type receiverType = (*receiver).getType();
  Type elementType;
  sim::UnpackedArrayType fixedArray;
  if (auto array = dyn_cast<sim::DynamicArrayType>(receiverType))
    elementType = array.getElementType();
  else if (auto queue = dyn_cast<sim::QueueType>(receiverType))
    elementType = queue.getElementType();
  else if ((fixedArray = dyn_cast<sim::UnpackedArrayType>(receiverType)))
    elementType = fixedArray.getElementType();
  else
    return emitError(location)
               << "array method '" << methodName
               << "' receiver did not lower to an array value",
           failure();

  // In-place mutations keep an existing container's identity so surviving
  // element references remain valid (IEEE 1800-2023 7.10.3, 13.5.2). When the
  // target was unallocated or came from a missing associative default, commit
  // the newly materialized container back through the captured lvalue.
  auto commitMutation = [&]() -> LogicalResult {
    if (!capturedReceiver)
      return success();
    if (!commitCondition)
      return writeCapturedLValue(*capturedReceiver, *receiver, false, false,
                                 location, Value{}, StoredValue::Owned);
    Block *publish = addBlock();
    Block *inPlace = epoch ? addBlock() : nullptr;
    Block *done = addBlock();
    cf::CondBranchOp::create(builder, location, commitCondition, publish,
                             ValueRange{}, inPlace ? inPlace : done,
                             ValueRange{});
    if (inPlace) {
      setCurrent(inPlace);
      // An existing container mutated in place notifies its owning variable or
      // class property when its epoch changed (IEEE 1800-2023 9.4.2, 9.4.2.2).
      sim::SimContainerNotifyOwnerOp::create(builder, location, ownerReference,
                                             existing, epoch);
      cf::BranchOp::create(builder, location, done);
    }
    setCurrent(publish);
    // Materializing an empty queue for an operation that leaves it empty
    // is not a change of the variable (9.4.2).
    if (epoch && !usesAssocDefault &&
        capturedReceiver->kind == CapturedLValue::Kind::Reference &&
        !methodName.starts_with("push_")) {
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), *receiver);
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      Value empty = arith::CmpIOp::create(builder, location,
                                          arith::CmpIPredicate::eq, size, zero);
      Block *store = addBlock();
      cf::CondBranchOp::create(builder, location, empty, done, ValueRange{},
                               store, ValueRange{});
      setCurrent(store);
    }
    if (failed(writeCapturedLValue(*capturedReceiver, *receiver, false, false,
                                   location, Value{}, StoredValue::Owned)))
      return failure();
    if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
      cf::BranchOp::create(builder, location, done);
    setCurrent(done);
    return success();
  };
  auto mutatedResult = [&](Value result) -> FailureOr<Value> {
    if (failed(commitMutation()))
      return failure();
    return result;
  };

  if (method == ArrayMethod::Size) {
    if (withClause || children.size() != 1)
      return emitError(location) << "size does not accept arguments or a "
                                    "with clause",
             failure();
    if (!fixedArray)
      recordContainerSizeRead(*receiver, location);
    Value size = fixedArray
                     ? Value(arith::ConstantOp::create(
                           builder, location, builder.getI64Type(),
                           builder.getI64IntegerAttr(
                               sim::getAggregateNumElements(fixedArray))))
                     : Value(sim::SimContainerSizeOp::create(
                           builder, location, builder.getI64Type(), *receiver));
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    return failed(resultType) ? FailureOr<Value>(failure())
                              : convert(size, *resultType, false, location);
  }
  if (method == ArrayMethod::PushBack) {
    if (withClause || children.size() != 2)
      return emitError(location)
                 << "push_back requires exactly one value argument",
             failure();
    auto queue = dyn_cast<sim::QueueType>(receiverType);
    if (!queue)
      return emitError(location) << "push_back requires a queue receiver",
             failure();
    FailureOr<Value> value = lowerExpression(children[1]);
    FailureOr<Value> converted =
        succeeded(value)
            ? convert(*value, elementType, isSignedNode(children[1]), location)
            : FailureOr<Value>(failure());
    if (failed(converted))
      return failure();
    if (!queue.getBound()) {
      // 1800-2023 7.10.2.7: the method appends the evaluated argument to
      // the tail. The tail index is internal to this mutation.
      sim::SimQueuePushBackOp::create(builder, location, *receiver, *converted);
      return mutatedResult(arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
    }
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), *receiver);
    Value capacity = arith::ConstantOp::create(
        builder, location, builder.getI64Type(),
        builder.getI64IntegerAttr(static_cast<uint64_t>(queue.getBound()) + 1));
    Value full = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::uge, size, capacity);
    Block *discard = addBlock();
    Block *write = addBlock();
    Block *resume = addBlock();
    cf::CondBranchOp::create(builder, location, full, discard, ValueRange{},
                             write, ValueRange{});
    setCurrent(discard);
    // IEEE 1800-2023 7.10.5 requires a warning whenever an operation on a
    // bounded queue discards an element beyond its bound. Keep formatting
    // and I/O entirely on that exceptional path.
    emitRuntimeWarning(location,
                       "bounded queue push_back discarded an element");
    cf::BranchOp::create(builder, location, resume);
    setCurrent(write);
    sim::SimContainerWriteOp::create(builder, location, *receiver, size,
                                     *converted);
    cf::BranchOp::create(builder, location, resume);
    setCurrent(resume);
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }
  if (method == ArrayMethod::PushFront) {
    if (withClause || children.size() != 2)
      return emitError(location)
                 << "push_front requires exactly one value argument",
             failure();
    auto queue = dyn_cast<sim::QueueType>(receiverType);
    if (!queue)
      return emitError(location) << "push_front requires a queue receiver",
             failure();
    FailureOr<Value> value = lowerExpression(children[1]);
    FailureOr<Value> converted =
        succeeded(value)
            ? convert(*value, elementType, isSignedNode(children[1]), location)
            : FailureOr<Value>(failure());
    if (failed(converted))
      return failure();
    if (queue.getBound()) {
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), *receiver);
      Value capacity = arith::ConstantOp::create(
          builder, location, builder.getI64Type(),
          builder.getI64IntegerAttr(static_cast<uint64_t>(queue.getBound()) +
                                    1));
      Value full = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::uge, size, capacity);
      Block *trim = addBlock();
      Block *insert = addBlock();
      cf::CondBranchOp::create(builder, location, full, trim, ValueRange{},
                               insert, ValueRange{});
      setCurrent(trim);
      emitRuntimeWarning(location,
                         "bounded queue push_front discarded its last "
                         "element");
      Value one =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(1));
      Value last = arith::SubIOp::create(builder, location, size, one);
      sim::SimQueueDeleteOp::create(builder, location, *receiver, last);
      cf::BranchOp::create(builder, location, insert);
      setCurrent(insert);
    }
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    sim::SimQueueInsertOp::create(builder, location, *receiver, zero,
                                  *converted);
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }
  if (method == ArrayMethod::PopFront || method == ArrayMethod::PopBack) {
    if (withClause || children.size() != 1)
      return emitError(location) << methodName << " does not accept arguments",
             failure();
    if (!isa<sim::QueueType>(receiverType))
      return emitError(location) << methodName << " requires a queue receiver",
             failure();
    Value index, size;
    if (method == ArrayMethod::PopFront) {
      index = arith::ConstantIntOp::create(builder, location, 0, 64);
    } else {
      size = sim::SimContainerSizeOp::create(builder, location,
                                             builder.getI64Type(), *receiver);
      Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
      index = arith::SubIOp::create(builder, location, size, one);
    }
    Value present;
    if (holdsContainerDefault(elementType)) {
      if (!size)
        size = sim::SimContainerSizeOp::create(builder, location,
                                               builder.getI64Type(), *receiver);
      present = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::ult, index, size);
    }
    Value value = sim::SimQueuePopOp::create(builder, location, elementType,
                                             *receiver, index);
    if (present) {
      value = chooseStoredContainers(
          value, [present]() { return present; }, /*testsContainer=*/false,
          elementType, {}, location);
      if (!value)
        return failure();
    }
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    FailureOr<Value> result =
        failed(resultType)
            ? FailureOr<Value>(failure())
            : convert(value, *resultType, isSignedNode(op), location);
    return failed(result) ? FailureOr<Value>(failure()) : mutatedResult(*result);
  }
  if (method == ArrayMethod::Insert) {
    if (withClause || children.size() != 3)
      return emitError(location)
                 << "insert requires exactly an index and a value",
             failure();
    auto queue = dyn_cast<sim::QueueType>(receiverType);
    if (!queue)
      return emitError(location) << "insert requires a queue receiver",
             failure();
    FailureOr<Value> convertedIndex = evaluateIndexOrSentinel(
        children[1], IndexKind::IntegerArg, getSemanticLocation(children[1]));
    FailureOr<Value> value = lowerExpression(children[2]);
    FailureOr<Value> convertedValue =
        succeeded(value)
            ? convert(*value, elementType, isSignedNode(children[2]), location)
            : FailureOr<Value>(failure());
    if (failed(convertedIndex) || failed(convertedValue))
      return failure();
    if (queue.getBound()) {
      Value size = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), *receiver);
      Value zero =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(0));
      Value one =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(1));
      Value bound = arith::ConstantOp::create(
          builder, location, builder.getI64Type(),
          builder.getI64IntegerAttr(queue.getBound()));
      Value capacity = arith::AddIOp::create(builder, location, bound, one);
      Value full = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::uge, size, capacity);
      Value nonnegative = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, *convertedIndex, zero);
      Value withinBound = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, *convertedIndex, bound);
      Value valid =
          arith::AndIOp::create(builder, location, nonnegative, withinBound);
      Value trimNeeded = arith::AndIOp::create(builder, location, full, valid);
      Block *warn = addBlock();
      Block *trim = addBlock();
      Block *insert = addBlock();
      cf::CondBranchOp::create(builder, location, full, warn, ValueRange{},
                               insert, ValueRange{});
      setCurrent(warn);
      emitRuntimeWarning(location,
                         "bounded queue insert discarded its last element");
      cf::CondBranchOp::create(builder, location, trimNeeded, trim,
                               ValueRange{}, insert, ValueRange{});
      setCurrent(trim);
      Value last = arith::SubIOp::create(builder, location, size, one);
      sim::SimQueueDeleteOp::create(builder, location, *receiver, last);
      cf::BranchOp::create(builder, location, insert);
      setCurrent(insert);
    }
    sim::SimQueueInsertOp::create(builder, location, *receiver, *convertedIndex,
                                  *convertedValue);
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }
  if (method == ArrayMethod::Delete) {
    if (withClause || children.size() > 2)
      return emitError(location)
                 << "delete accepts at most one index and no with clause",
             failure();
    if (children.size() == 1) {
      sim::SimContainerDeleteOp::create(builder, location, *receiver);
    } else {
      auto queue = dyn_cast<sim::QueueType>(receiverType);
      if (!queue)
        return emitError(location)
                   << "indexed delete requires a queue receiver",
               failure();
      FailureOr<Value> converted = evaluateIndexOrSentinel(
          children[1], IndexKind::IntegerArg, getSemanticLocation(children[1]));
      if (failed(converted))
        return failure();
      sim::SimQueueDeleteOp::create(builder, location, *receiver, *converted);
    }
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }

  auto iteratorPath = [&]() -> FailureOr<StringRef> {
    if (!withClause)
      return StringRef{};
    auto path = op->getAttrOfType<StringAttr>("iterator_variable_path");
    if (!path) {
      emitError(location)
          << "array method with clause has no iterator-variable path";
      return failure();
    }
    return path.getValue();
  };
  auto bindIterator = [&](StringRef path, Value element, Value index) {
    if (path.empty())
      return;
    values[path] = element;
    iteratorIndices[path] = index;
  };
  struct SavedIterator {
    std::string path;
    Value value;
    Value index;
    bool hadValue = false;
    bool hadIndex = false;
  };
  auto saveIterator = [&](StringRef path) {
    SavedIterator saved;
    saved.path = path.str();
    if (auto found = values.find(path); found != values.end()) {
      saved.value = found->second;
      saved.hadValue = true;
    }
    if (auto found = iteratorIndices.find(path);
        found != iteratorIndices.end()) {
      saved.index = found->second;
      saved.hadIndex = true;
    }
    return saved;
  };
  auto restoreIterator = [&](const SavedIterator &saved) {
    if (saved.path.empty())
      return;
    if (saved.hadValue)
      values[saved.path] = saved.value;
    else
      values.erase(saved.path);
    if (saved.hadIndex)
      iteratorIndices[saved.path] = saved.index;
    else
      iteratorIndices.erase(saved.path);
  };
  auto indexConstant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                     builder.getI64IntegerAttr(value));
  };
  auto inputSize = [&]() -> Value {
    if (fixedArray)
      return indexConstant(sim::getAggregateNumElements(fixedArray));
    return sim::SimContainerSizeOp::create(builder, location,
                                           builder.getI64Type(), *receiver);
  };
  auto fixedSourceIndex = [&](Value ordinal) -> Value {
    Value left = arith::ConstantOp::create(
        builder, location, builder.getI64Type(),
        builder.getI64IntegerAttr(fixedArray.getLeft()));
    return fixedArray.getLeft() <= fixedArray.getRight()
               ? Value(arith::AddIOp::create(builder, location, left, ordinal))
               : Value(arith::SubIOp::create(builder, location, left, ordinal));
  };
  auto sourceIndex = [&](Value ordinal) -> Value {
    if (iteratorKeys) {
      auto keys = cast<sim::QueueType>(iteratorKeys.getType());
      return sim::SimContainerReadOp::create(
          builder, location, keys.getElementType(), iteratorKeys, ordinal);
    }
    return fixedArray ? fixedSourceIndex(ordinal) : ordinal;
  };
  auto readInput = [&](Value ordinal) -> Value {
    if (fixedArray)
      return sim::SimArrayDynExtractOp::create(
          builder, location, elementType, *receiver, fixedSourceIndex(ordinal));
    return sim::SimContainerReadOp::create(builder, location, elementType,
                                           *receiver, ordinal);
  };
  auto keyIsSigned = [&]() {
    return clause ? isSignedNode(clause) : elementSigned;
  };
  auto evaluateClause = [&](StringRef path, Value element,
                            Value index) -> FailureOr<Value> {
    bindIterator(path, element, sourceIndex(index));
    return clause ? lowerWithClause(clause) : FailureOr<Value>(element);
  };

  if (method == ArrayMethod::Sum || method == ArrayMethod::Product ||
      method == ArrayMethod::And || method == ArrayMethod::Or ||
      method == ArrayMethod::Xor) {
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    FailureOr<StringRef> path = iteratorPath();
    if (failed(resultType) || failed(path))
      return failure();
    SavedIterator saved = saveIterator(*path);
    // IEEE 1800-2017 7.12.3: the result has the array's element type, or the
    // type of the with expression when one is given. Either can be a packed
    // array rather than a scalar, so the reduction runs in that type's scalar
    // spelling and hands the caller back a value of the declared type.
    Type reduceType = *resultType;
    if (Type scalar = sim::getPackedScalarType(*resultType))
      reduceType = scalar;
    Value initial;
    if (auto integer = dyn_cast<IntegerType>(reduceType)) {
      APInt identity(integer.getWidth(),
                     method == ArrayMethod::Product ? 1 : 0);
      if (method == ArrayMethod::And)
        identity.setAllBits();
      initial =
          arith::ConstantOp::create(builder, location, integer,
                                    builder.getIntegerAttr(integer, identity));
    } else if (auto logic = dyn_cast<sim::LogicType>(reduceType)) {
      APInt identity(logic.getWidth(), method == ArrayMethod::Product ? 1 : 0);
      if (method == ArrayMethod::And)
        identity.setAllBits();
      Type plane = builder.getIntegerType(logic.getWidth());
      initial = sim::SimLogicConstantOp::create(
          builder, location, logic, builder.getIntegerAttr(plane, identity),
          builder.getIntegerAttr(plane, 0));
    } else if (isa<FloatType>(reduceType) &&
               (method == ArrayMethod::Sum || method == ArrayMethod::Product)) {
      initial = arith::ConstantOp::create(
          builder, location, reduceType,
          builder.getFloatAttr(reduceType,
                               method == ArrayMethod::Product ? 1.0 : 0.0));
    } else {
      emitError(location) << "array reduction " << methodName
                          << " requires an arithmetic or packed result";
      return failure();
    }
    auto combine = [&](Value accumulator, Value term) -> Value {
      if (isa<IntegerType>(reduceType)) {
        if (method == ArrayMethod::Sum)
          return arith::AddIOp::create(builder, location, accumulator, term);
        if (method == ArrayMethod::Product)
          return arith::MulIOp::create(builder, location, accumulator, term);
        if (method == ArrayMethod::And)
          return arith::AndIOp::create(builder, location, accumulator, term);
        if (method == ArrayMethod::Or)
          return arith::OrIOp::create(builder, location, accumulator, term);
        return arith::XOrIOp::create(builder, location, accumulator, term);
      }
      if (isa<FloatType>(reduceType))
        return method == ArrayMethod::Sum
                   ? Value(arith::AddFOp::create(builder, location, accumulator,
                                                 term))
                   : Value(arith::MulFOp::create(builder, location, accumulator,
                                                 term));
      sim::BinaryKind kind = method == ArrayMethod::Sum ? sim::BinaryKind::Add
                             : method == ArrayMethod::Product
                                 ? sim::BinaryKind::Mul
                             : method == ArrayMethod::And ? sim::BinaryKind::And
                             : method == ArrayMethod::Or ? sim::BinaryKind::Or
                                                         : sim::BinaryKind::Xor;
      return sim::SimLogicBinaryOp::create(builder, location, reduceType, kind,
                                           accumulator, term);
    };

    // Fixed arrays have a statically known extent.  Express their reduction
    // as ordinary aggregate extracts and SSA operations so the canonicalizer
    // can fold a constant aggregate without teaching lowering about constant
    // payloads.
    if (fixedArray) {
      Value accumulator = initial;
      unsigned count = sim::getAggregateNumElements(fixedArray);
      for (unsigned ordinal = 0; ordinal < count; ++ordinal) {
        Value element = sim::SimAggregateExtractOp::create(
            builder, location, elementType, *receiver, ordinal);
        Value index = indexConstant(ordinal);
        FailureOr<Value> term = evaluateClause(*path, element, index);
        FailureOr<Value> converted =
            succeeded(term)
                ? convert(*term, reduceType, keyIsSigned(), location)
                : FailureOr<Value>(failure());
        if (failed(converted))
          return failure();
        accumulator = combine(accumulator, *converted);
      }
      restoreIterator(saved);
      return convert(accumulator, *resultType, false, location);
    }
    Value size = inputSize();
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    header->addArgument(reduceType, location);
    Block *body = addBlock();
    Block *exit = addBlock();
    exit->addArgument(reduceType, location);
    cf::BranchOp::create(builder, location, header,
                         ValueRange{indexConstant(0), initial});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value accumulator = header->getArgument(1);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{accumulator});
    setCurrent(body);
    Value element = readInput(index);
    FailureOr<Value> term = evaluateClause(*path, element, index);
    if (failed(term))
      return failure();
    FailureOr<Value> converted =
        convert(*term, reduceType, keyIsSigned(), location);
    if (failed(converted))
      return failure();
    Value nextAccumulator = combine(accumulator, *converted);
    Value next =
        arith::AddIOp::create(builder, location, index, indexConstant(1));
    cf::BranchOp::create(builder, location, header,
                         ValueRange{next, nextAccumulator});
    restoreIterator(saved);
    setCurrent(exit);
    return convert(exit->getArgument(0), *resultType, false, location);
  }

  if (method == ArrayMethod::Reverse) {
    if (withClause)
      return emitError(location) << "reverse does not accept a with clause",
             failure();
    Value size = inputSize();
    Value two = indexConstant(2);
    Value half = arith::DivUIOp::create(builder, location, size, two);
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{indexConstant(0)});
    setCurrent(header);
    Value leftIndex = header->getArgument(0);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, leftIndex, half);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(body);
    Value last =
        arith::SubIOp::create(builder, location, size, indexConstant(1));
    Value rightIndex =
        arith::SubIOp::create(builder, location, last, leftIndex);
    sim::SimContainerSwapOp::create(builder, location, *receiver, leftIndex,
                                    rightIndex);
    Value next =
        arith::AddIOp::create(builder, location, leftIndex, indexConstant(1));
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    setCurrent(exit);
    // A method invocation is a container mutation even when an extent of zero
    // or one requires no value swap. A self-swap publishes the container watch
    // without changing element identity.
    sim::SimContainerSwapOp::create(builder, location, *receiver,
                                    indexConstant(0), indexConstant(0));
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }

  if (method == ArrayMethod::Shuffle) {
    if (withClause)
      return emitError(location) << "shuffle does not accept a with clause",
             failure();
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), *receiver);
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header, ValueRange{size});
    setCurrent(header);
    Value count = header->getArgument(0);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ugt, count, indexConstant(1));
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(body);
    Value last =
        arith::SubIOp::create(builder, location, count, indexConstant(1));
    Value context = function.getBody().front().getArgument(0);
    Value random = sim::SimRandomBoundedOp::create(
        builder, location, builder.getI64Type(), context, count);
    sim::SimContainerSwapOp::create(builder, location, *receiver, last, random);
    cf::BranchOp::create(builder, location, header, ValueRange{last});
    setCurrent(exit);
    sim::SimContainerSwapOp::create(builder, location, *receiver,
                                    indexConstant(0), indexConstant(0));
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }

  bool locator =
      method == ArrayMethod::Find || method == ArrayMethod::FindIndex ||
      method == ArrayMethod::FindFirst ||
      method == ArrayMethod::FindFirstIndex ||
      method == ArrayMethod::FindLast || method == ArrayMethod::FindLastIndex;
  if (locator) {
    if (!withClause)
      return emitError(location) << methodName << " requires a with clause",
             failure();
    FailureOr<Type> resultType = queryNormalizedSemanticType(op);
    auto queue = succeeded(resultType) ? dyn_cast<sim::QueueType>(*resultType)
                                       : sim::QueueType{};
    FailureOr<StringRef> path = iteratorPath();
    if (!queue || failed(path))
      return failure();
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(queue.getElementType(), location);
    if (failed(descriptor))
      return failure();
    uint64_t bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, indexConstant(0), descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::Queue, bound);
    SavedIterator saved = saveIterator(*path);
    Value size = inputSize();
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *append = addBlock();
    Block *step = addBlock();
    step->addArgument(builder.getI64Type(), location);
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{indexConstant(0)});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(body);
    Value element = readInput(index);
    FailureOr<Value> predicate = evaluateClause(*path, element, index);
    FailureOr<Value> truth = succeeded(predicate)
                                 ? truthValue(*predicate, location)
                                 : FailureOr<Value>(failure());
    if (failed(truth))
      return failure();
    cf::CondBranchOp::create(builder, location, *truth, append, ValueRange{},
                             step, ValueRange{index});
    setCurrent(append);
    bool indexResult = method == ArrayMethod::FindIndex ||
                       method == ArrayMethod::FindFirstIndex ||
                       method == ArrayMethod::FindLastIndex;
    Value appended = element;
    if (indexResult) {
      FailureOr<Value> converted = convert(
          sourceIndex(index), queue.getElementType(), true, location, true);
      if (failed(converted))
        return failure();
      appended = *converted;
    }
    if (method == ArrayMethod::FindLast || method == ArrayMethod::FindLastIndex)
      sim::SimContainerDeleteOp::create(builder, location, result);
    Value outputIndex = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), result);
    sim::SimContainerWriteOp::create(builder, location, result, outputIndex,
                                     appended);
    if (method == ArrayMethod::FindFirst ||
        method == ArrayMethod::FindFirstIndex)
      cf::BranchOp::create(builder, location, exit);
    else
      cf::BranchOp::create(builder, location, step, ValueRange{index});
    setCurrent(step);
    Value next = arith::AddIOp::create(builder, location, step->getArgument(0),
                                       indexConstant(1));
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    restoreIterator(saved);
    setCurrent(exit);
    return result;
  }

  auto orderedCompare = [&](Value left, Value right, Type type, bool less,
                            bool isSigned) -> FailureOr<Value> {
    if (Type scalarType = sim::getPackedScalarType(type);
        scalarType && scalarType != type) {
      FailureOr<Value> leftScalar = toPackedScalar(left, location);
      FailureOr<Value> rightScalar = toPackedScalar(right, location);
      if (failed(leftScalar) || failed(rightScalar))
        return failure();
      if (isa<IntegerType>(scalarType))
        return arith::CmpIOp::create(
                   builder, location,
                   less ? (isSigned ? arith::CmpIPredicate::slt
                                    : arith::CmpIPredicate::ult)
                        : (isSigned ? arith::CmpIPredicate::sgt
                                    : arith::CmpIPredicate::ugt),
                   *leftScalar, *rightScalar)
            .getResult();
      Value compared = sim::SimLogicCompareOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          less ? (isSigned ? sim::CompareKind::SLT : sim::CompareKind::ULT)
               : (isSigned ? sim::CompareKind::SGT : sim::CompareKind::UGT),
          *leftScalar, *rightScalar);
      return sim::SimLogicIsTrueOp::create(builder, location,
                                           builder.getI1Type(), compared)
          .getResult();
    }
    if (isa<IntegerType>(type))
      return arith::CmpIOp::create(builder, location,
                                   less
                                       ? (isSigned ? arith::CmpIPredicate::slt
                                                   : arith::CmpIPredicate::ult)
                                       : (isSigned ? arith::CmpIPredicate::sgt
                                                   : arith::CmpIPredicate::ugt),
                                   left, right)
          .getResult();
    if (isa<FloatType>(type))
      return arith::CmpFOp::create(builder, location,
                                   less ? arith::CmpFPredicate::OLT
                                        : arith::CmpFPredicate::OGT,
                                   left, right)
          .getResult();
    if (isa<sim::LogicType>(type)) {
      Value compared = sim::SimLogicCompareOp::create(
          builder, location, sim::LogicType::get(function.getContext(), 1),
          less ? (isSigned ? sim::CompareKind::SLT : sim::CompareKind::ULT)
               : (isSigned ? sim::CompareKind::SGT : sim::CompareKind::UGT),
          left, right);
      return sim::SimLogicIsTrueOp::create(builder, location,
                                           builder.getI1Type(), compared)
          .getResult();
    }
    if (isa<sim::StringType>(type)) {
      Value compared = sim::SimStringCompareOp::create(
          builder, location, builder.getI32Type(), left, right,
          builder.getBoolAttr(false));
      Value zero =
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(0));
      return arith::CmpIOp::create(builder, location,
                                   less ? arith::CmpIPredicate::slt
                                        : arith::CmpIPredicate::sgt,
                                   compared, zero)
          .getResult();
    }
    emitError(location) << "array ordering key is not orderable: " << type;
    return failure();
  };

  if (method == ArrayMethod::Sort || method == ArrayMethod::RSort) {
    // IEEE 1800-2023 7.12.2 (LRM lines 10969–10976): order by the
    // evaluated key and retain the source order across equal keys.
    FailureOr<StringRef> path = iteratorPath();
    FailureOr<Type> keyType = clause ? getNormalizedSemanticType(clause)
                                     : FailureOr<Type>(elementType);
    if (failed(path) || failed(keyType))
      return failure();
    Value size = inputSize();
    auto evaluateKeys = [&]() -> FailureOr<Value> {
      if (!clause)
        return *receiver;
      FailureOr<ContainerElementDescriptor> keyDescriptor =
          describeContainerElement(*keyType, location);
      if (failed(keyDescriptor))
        return failure();
      Type keyContainerType =
          sim::DynamicArrayType::get(function.getContext(), *keyType);
      Value keys = sim::SimContainerCreateOp::create(
          builder, location, keyContainerType, size, keyDescriptor->typeID,
          keyDescriptor->kind, keyDescriptor->flags, keyDescriptor->valueSize,
          keyDescriptor->alignment, keyDescriptor->bitWidth,
          builder.getDenseI64ArrayAttr(keyDescriptor->traceOffsets),
          builder.getDenseI32ArrayAttr(keyDescriptor->traceKinds),
          sim::ContainerKind::DynamicArray, 0);
      SavedIterator saved = saveIterator(*path);
      Block *header = addBlock();
      header->addArgument(builder.getI64Type(), location);
      Block *body = addBlock();
      Block *exit = addBlock();
      cf::BranchOp::create(builder, location, header,
                           ValueRange{indexConstant(0)});
      setCurrent(header);
      Value index = header->getArgument(0);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, index, size);
      cf::CondBranchOp::create(builder, location, more, body, exit);
      setCurrent(body);
      Value element = sim::SimContainerReadOp::create(
          builder, location, elementType, *receiver, index);
      FailureOr<Value> key = evaluateClause(*path, element, index);
      if (failed(key))
        return failure();
      FailureOr<Value> converted =
          convert(*key, *keyType, keyIsSigned(), location);
      if (failed(converted))
        return failure();
      sim::SimContainerWriteOp::create(builder, location, keys, index,
                                       *converted);
      Value next =
          arith::AddIOp::create(builder, location, index, indexConstant(1));
      cf::BranchOp::create(builder, location, header, ValueRange{next});
      restoreIterator(saved);
      setCurrent(exit);
      return keys;
    };
    FailureOr<Value> keys = evaluateKeys();
    if (failed(keys))
      return failure();
    auto precedes = [&](Value left, Value right) {
      return orderedCompare(left, right, *keyType, method == ArrayMethod::Sort,
                            keyIsSigned());
    };
    // Short arrays use stable insertion sort without the merge index buffers.
    constexpr uint64_t smallSortLimit = 16;
    Block *small = addBlock();
    Block *large = addBlock();
    Block *done = addBlock();
    Value shortArray =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                              size, indexConstant(smallSortLimit));
    cf::CondBranchOp::create(builder, location, shortArray, small, large);
    setCurrent(small);
    if (failed(sortSmallArray(*receiver, *keys, size, *keyType, precedes,
                              location)))
      return failure();
    cf::BranchOp::create(builder, location, done);
    setCurrent(large);
    FailureOr<Value> order =
        mergeArraySortOrder(*keys, size, *keyType, precedes, location);
    if (failed(order))
      return failure();
    applyArraySortOrder(*receiver, *order, size, location);
    cf::BranchOp::create(builder, location, done);
    setCurrent(done);
    sim::SimContainerSwapOp::create(builder, location, *receiver,
                                    indexConstant(0), indexConstant(0));
    return mutatedResult(arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false)));
  }

  if (method == ArrayMethod::Map) {
    if (!withClause)
      return emitError(location) << "map requires a with clause", failure();
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    FailureOr<StringRef> path = iteratorPath();
    if (failed(resultType) || failed(path))
      return failure();
    // IEEE 1800-2023 7.12.5: the result has the source's range, so a fixed
    // array maps to a fixed array of its declared range, built element by
    // element.
    if (auto fixedResult = dyn_cast<sim::UnpackedArrayType>(*resultType)) {
      if (!fixedArray || sim::getAggregateNumElements(fixedResult) !=
                             sim::getAggregateNumElements(fixedArray))
        return emitError(location)
                   << "map result range does not match its source: "
                   << *resultType,
               failure();
      Value resultLeft = arith::ConstantOp::create(
          builder, location, builder.getI64Type(),
          builder.getI64IntegerAttr(fixedResult.getLeft()));
      SavedIterator saved = saveIterator(*path);
      Block *header = addBlock();
      header->addArgument(builder.getI64Type(), location);
      header->addArgument(fixedResult, location);
      Block *body = addBlock();
      Block *exit = addBlock();
      exit->addArgument(fixedResult, location);
      cf::BranchOp::create(
          builder, location, header,
          ValueRange{indexConstant(0),
                     createDefaultValue(builder, location, fixedResult)});
      setCurrent(header);
      Value index = header->getArgument(0);
      Value mappedArray = header->getArgument(1);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, index, inputSize());
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               exit, ValueRange{mappedArray});
      setCurrent(body);
      FailureOr<Value> mapped = evaluateClause(*path, readInput(index), index);
      if (failed(mapped))
        return failure();
      FailureOr<Value> converted =
          convert(*mapped, fixedResult.getElementType(), isSignedNode(clause),
                  location);
      if (failed(converted))
        return failure();
      Value resultIndex = fixedResult.getLeft() <= fixedResult.getRight()
                              ? Value(arith::AddIOp::create(builder, location,
                                                            resultLeft, index))
                              : Value(arith::SubIOp::create(builder, location,
                                                            resultLeft, index));
      Value updated = sim::SimArrayDynInsertOp::create(
          builder, location, fixedResult, mappedArray, *converted, resultIndex);
      Value next =
          arith::AddIOp::create(builder, location, index, indexConstant(1));
      cf::BranchOp::create(builder, location, header,
                           ValueRange{next, updated});
      restoreIterator(saved);
      setCurrent(exit);
      return exit->getArgument(0);
    }
    Type resultElement;
    sim::ContainerKind resultKind = sim::ContainerKind::DynamicArray;
    uint64_t bound = 0;
    if (auto array = dyn_cast<sim::DynamicArrayType>(*resultType)) {
      resultElement = array.getElementType();
      resultKind = sim::ContainerKind::DynamicArray;
    } else if (auto queue = dyn_cast<sim::QueueType>(*resultType)) {
      resultElement = queue.getElementType();
      resultKind = sim::ContainerKind::Queue;
      bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    } else {
      return emitError(location)
                 << "map result type is not an unpacked array: " << *resultType,
             failure();
    }
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(resultElement, location);
    if (failed(descriptor))
      return failure();
    Value size = inputSize();
    Value allocationSize = resultKind == sim::ContainerKind::DynamicArray
                               ? size
                               : indexConstant(0);
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, allocationSize, descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds), resultKind,
        bound);
    SavedIterator saved = saveIterator(*path);
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{indexConstant(0)});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                             ValueRange{});
    setCurrent(body);
    Value element = readInput(index);
    FailureOr<Value> mapped = evaluateClause(*path, element, index);
    if (failed(mapped))
      return failure();
    FailureOr<Value> converted =
        convert(*mapped, resultElement, isSignedNode(clause), location);
    if (failed(converted))
      return failure();
    sim::SimContainerWriteOp::create(builder, location, result, index,
                                     *converted);
    Value next =
        arith::AddIOp::create(builder, location, index, indexConstant(1));
    cf::BranchOp::create(builder, location, header, ValueRange{next});
    restoreIterator(saved);
    setCurrent(exit);
    return result;
  }

  if (method == ArrayMethod::Min || method == ArrayMethod::Max) {
    FailureOr<Type> resultType = queryNormalizedSemanticType(op);
    auto queue = succeeded(resultType) ? dyn_cast<sim::QueueType>(*resultType)
                                       : sim::QueueType{};
    FailureOr<StringRef> path = iteratorPath();
    if (!queue || failed(path))
      return failure();
    FailureOr<Type> keyType = clause ? getNormalizedSemanticType(clause)
                                     : FailureOr<Type>(elementType);
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(queue.getElementType(), location);
    if (failed(keyType) || failed(descriptor))
      return failure();
    uint64_t bound = queue.getBound() ? queue.getBound() : UINT64_MAX;
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, indexConstant(0), descriptor->typeID,
        descriptor->kind, descriptor->flags, descriptor->valueSize,
        descriptor->alignment, descriptor->bitWidth,
        builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(descriptor->traceKinds),
        sim::ContainerKind::Queue, bound);
    SavedIterator saved = saveIterator(*path);

    // Keep fixed-array selection in SSA form.  Static aggregate extracts are
    // canonicalized through aggregate.construct, after which the normal arith
    // folders reduce comparisons and selects for constant arrays.
    if (fixedArray) {
      unsigned count = sim::getAggregateNumElements(fixedArray);
      assert(count && "a fixed unpacked array cannot be empty");
      Value first = sim::SimAggregateExtractOp::create(
          builder, location, elementType, *receiver, 0);
      FailureOr<Value> firstKey =
          evaluateClause(*path, first, indexConstant(0));
      FailureOr<Value> convertedFirst =
          succeeded(firstKey)
              ? convert(*firstKey, *keyType, keyIsSigned(), location)
              : FailureOr<Value>(failure());
      if (failed(convertedFirst))
        return failure();
      Value best = first;
      Value bestKey = *convertedFirst;
      for (unsigned ordinal = 1; ordinal < count; ++ordinal) {
        Value candidate = sim::SimAggregateExtractOp::create(
            builder, location, elementType, *receiver, ordinal);
        FailureOr<Value> candidateKey =
            evaluateClause(*path, candidate, indexConstant(ordinal));
        FailureOr<Value> convertedKey =
            succeeded(candidateKey)
                ? convert(*candidateKey, *keyType, keyIsSigned(), location)
                : FailureOr<Value>(failure());
        if (failed(convertedKey))
          return failure();
        FailureOr<Value> preferred =
            orderedCompare(*convertedKey, bestKey, *keyType,
                           method == ArrayMethod::Min, keyIsSigned());
        if (failed(preferred))
          return failure();
        best = arith::SelectOp::create(builder, location, *preferred, candidate,
                                       best);
        bestKey = arith::SelectOp::create(builder, location, *preferred,
                                          *convertedKey, bestKey);
      }
      sim::SimContainerWriteOp::create(builder, location, result,
                                       indexConstant(0), best);
      restoreIterator(saved);
      return result;
    }
    Value size = inputSize();
    Value nonempty = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, size, indexConstant(0));
    Block *initialize = addBlock();
    Block *header = addBlock();
    header->addArgument(builder.getI64Type(), location);
    header->addArgument(elementType, location);
    header->addArgument(*keyType, location);
    Block *body = addBlock();
    Block *finish = addBlock();
    finish->addArgument(elementType, location);
    Block *exit = addBlock();
    cf::CondBranchOp::create(builder, location, nonempty, initialize,
                             ValueRange{}, exit, ValueRange{});
    setCurrent(initialize);
    Value first = readInput(indexConstant(0));
    FailureOr<Value> firstKey = evaluateClause(*path, first, indexConstant(0));
    if (failed(firstKey))
      return failure();
    FailureOr<Value> convertedFirst =
        convert(*firstKey, *keyType, keyIsSigned(), location);
    if (failed(convertedFirst))
      return failure();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{indexConstant(1), first, *convertedFirst});
    setCurrent(header);
    Value index = header->getArgument(0);
    Value best = header->getArgument(1);
    Value bestKey = header->getArgument(2);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                             finish, ValueRange{best});
    setCurrent(body);
    Value candidate = readInput(index);
    FailureOr<Value> candidateKey = evaluateClause(*path, candidate, index);
    if (failed(candidateKey))
      return failure();
    FailureOr<Value> convertedKey =
        convert(*candidateKey, *keyType, keyIsSigned(), location);
    if (failed(convertedKey))
      return failure();
    FailureOr<Value> preferred =
        orderedCompare(*convertedKey, bestKey, *keyType,
                       method == ArrayMethod::Min, keyIsSigned());
    if (failed(preferred))
      return failure();
    Value nextBest =
        arith::SelectOp::create(builder, location, *preferred, candidate, best);
    Value nextKey = arith::SelectOp::create(builder, location, *preferred,
                                            *convertedKey, bestKey);
    Value next =
        arith::AddIOp::create(builder, location, index, indexConstant(1));
    cf::BranchOp::create(builder, location, header,
                         ValueRange{next, nextBest, nextKey});
    setCurrent(finish);
    sim::SimContainerWriteOp::create(builder, location, result,
                                     indexConstant(0), finish->getArgument(0));
    cf::BranchOp::create(builder, location, exit);
    restoreIterator(saved);
    setCurrent(exit);
    return result;
  }

  if (method == ArrayMethod::Unique || method == ArrayMethod::UniqueIndex) {
    FailureOr<Type> resultType = queryNormalizedSemanticType(op);
    auto resultQueue = succeeded(resultType)
                           ? dyn_cast<sim::QueueType>(*resultType)
                           : sim::QueueType{};
    FailureOr<StringRef> path = iteratorPath();
    FailureOr<Type> keyType = clause ? getNormalizedSemanticType(clause)
                                     : FailureOr<Type>(elementType);
    if (!resultQueue || failed(path) || failed(keyType))
      return failure();
    FailureOr<ContainerElementDescriptor> resultDescriptor =
        describeContainerElement(resultQueue.getElementType(), location);
    if (failed(resultDescriptor))
      return failure();
    uint64_t resultBound =
        resultQueue.getBound() ? resultQueue.getBound() : UINT64_MAX;
    Value result = sim::SimContainerCreateOp::create(
        builder, location, *resultType, indexConstant(0),
        resultDescriptor->typeID, resultDescriptor->kind,
        resultDescriptor->flags, resultDescriptor->valueSize,
        resultDescriptor->alignment, resultDescriptor->bitWidth,
        builder.getDenseI64ArrayAttr(resultDescriptor->traceOffsets),
        builder.getDenseI32ArrayAttr(resultDescriptor->traceKinds),
        sim::ContainerKind::Queue, resultBound);
    // Each expression value contributes one representative (7.12.1, LRM
    // lines 10903–10909). X and Z are values in their own right (6.3.1, lines
    // 5092–5099), so both membership paths compare their full bit patterns.
    Type scalarKey = sim::getPackedScalarType(*keyType);
    auto logicKey = dyn_cast_or_null<sim::LogicType>(scalarKey);
    bool canonicalizeKey = sim::getArrayUniqueKeyPlan(*keyType).has_value();
    Type hashKeyType;
    if (canonicalizeKey || isa<sim::StringType>(*keyType))
      hashKeyType = sim::StringType::get(function.getContext());
    else if (isa_and_nonnull<IntegerType>(scalarKey))
      hashKeyType = scalarKey;
    else if (logicKey)
      hashKeyType = builder.getIntegerType(logicKey.getWidth());

    auto keyQueueType = sim::QueueType::get(function.getContext(), *keyType, 0);
    auto createKeyQueue = [&]() -> FailureOr<Value> {
      FailureOr<ContainerElementDescriptor> descriptor =
          describeContainerElement(*keyType, location);
      if (failed(descriptor))
        return failure();
      return sim::SimContainerCreateOp::create(
                 builder, location, keyQueueType, indexConstant(0),
                 descriptor->typeID, descriptor->kind, descriptor->flags,
                 descriptor->valueSize, descriptor->alignment,
                 descriptor->bitWidth,
                 builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
                 builder.getDenseI32ArrayAttr(descriptor->traceKinds),
                 sim::ContainerKind::Queue, UINT64_MAX)
          .getResult();
    };

    Value size = inputSize();
    Value keys;
    Value seen;
    Value useHash;
    if (hashKeyType) {
      auto valueSetType =
          sim::AssocArrayType::get(function.getContext(), hashKeyType,
                                   builder.getI1Type(), false, false);
      auto tableType =
          logicKey
              ? sim::AssocArrayType::get(function.getContext(), hashKeyType,
                                         valueSetType, false, false)
              : valueSetType;
      // A short scan avoids allocating a hash table for a handful of values.
      constexpr uint64_t smallUniqueLimit = 8;
      useHash =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ugt,
                                size, indexConstant(smallUniqueLimit));
      Block *hashSetup = addBlock();
      Block *scanSetup = addBlock();
      Block *ready = addBlock();
      ready->addArgument(tableType, location);
      ready->addArgument(keyQueueType, location);
      cf::CondBranchOp::create(builder, location, useHash, hashSetup,
                               scanSetup);

      setCurrent(hashSetup);
      FailureOr<Value> table = createAssocArray(tableType, location);
      if (failed(table))
        return failure();
      Value noQueue =
          sim::SimManagedNullOp::create(builder, location, keyQueueType);
      cf::BranchOp::create(builder, location, ready,
                           ValueRange{*table, noQueue});

      setCurrent(scanSetup);
      FailureOr<Value> queue = createKeyQueue();
      if (failed(queue))
        return failure();
      Value noTable =
          sim::SimManagedNullOp::create(builder, location, tableType);
      cf::BranchOp::create(builder, location, ready,
                           ValueRange{noTable, *queue});
      setCurrent(ready);
      seen = ready->getArgument(0);
      keys = ready->getArgument(1);
    } else {
      FailureOr<Value> queue = createKeyQueue();
      if (failed(queue))
        return failure();
      keys = *queue;
    }

    SavedIterator saved = saveIterator(*path);
    Block *outerHeader = addBlock();
    outerHeader->addArgument(builder.getI64Type(), location);
    Block *outerBody = addBlock();
    Block *scan = addBlock();
    scan->addArgument(builder.getI64Type(), location);
    Block *compare = addBlock();
    Block *continueScan = addBlock();
    Block *remember = addBlock();
    Block *append = addBlock();
    append->addArgument(elementType, location);
    append->addArgument(builder.getI64Type(), location);
    Block *outerStep = addBlock();
    outerStep->addArgument(builder.getI64Type(), location);
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, outerHeader,
                         ValueRange{indexConstant(0)});
    setCurrent(outerHeader);
    Value inputIndex = outerHeader->getArgument(0);
    Value more = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, inputIndex, size);
    cf::CondBranchOp::create(builder, location, more, outerBody, exit);
    setCurrent(outerBody);
    Value candidate = readInput(inputIndex);
    FailureOr<Value> candidateKey =
        evaluateClause(*path, candidate, inputIndex);
    if (failed(candidateKey))
      return failure();
    FailureOr<Value> convertedKey =
        convert(*candidateKey, *keyType, keyIsSigned(), location);
    if (failed(convertedKey))
      return failure();
    if (useHash) {
      Block *hashLookup = addBlock();
      Block *scanLookup = addBlock();
      cf::CondBranchOp::create(builder, location, useHash, hashLookup,
                               scanLookup);
      setCurrent(hashLookup);
      Value key = *convertedKey;
      if (canonicalizeKey) {
        // IEEE 1800-2023 7.12.1 (lrm-2023.txt:10903-10909). Aggregate
        // equality compares fields, so the key omits padding and preserves
        // both logic planes. Numeric real equality merges signed zeros and
        // never merges an expression containing an unordered real value.
        auto canonical = sim::SimArrayUniqueKeyOp::create(
            builder, location, cast<sim::StringType>(hashKeyType),
            builder.getI1Type(), key);
        Block *matchable = addBlock();
        cf::CondBranchOp::create(
            builder, location, canonical.getMatchable(), matchable,
            ValueRange{}, append, ValueRange{candidate, inputIndex});
        setCurrent(matchable);
        key = canonical.getKey();
      } else if (scalarKey) {
        FailureOr<Value> scalar = toPackedScalar(key, location);
        if (failed(scalar))
          return failure();
        key = *scalar;
      }
      if (failed(lookupUniqueHashKey(seen, key, candidate, inputIndex, append,
                                     outerStep, location)))
        return failure();
      setCurrent(scanLookup);
    }

    Value knownCount = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), keys);
    cf::BranchOp::create(builder, location, scan, ValueRange{indexConstant(0)});
    setCurrent(scan);
    Value keyIndex = scan->getArgument(0);
    Value search = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, keyIndex, knownCount);
    cf::CondBranchOp::create(builder, location, search, compare, remember);
    setCurrent(compare);
    Value existingKey = sim::SimContainerReadOp::create(
        builder, location, *keyType, keys, keyIndex);
    // The case comparison recurses through aggregate fields. Real fields use
    // numeric equality: signed zeros are equal, and NaNs are unordered.
    FailureOr<Value> equal = conditionalEqual(
        existingKey, *convertedKey, *keyType, location, /*caseEquality=*/true);
    if (failed(equal))
      return failure();
    cf::CondBranchOp::create(builder, location, *equal, outerStep,
                             ValueRange{inputIndex}, continueScan,
                             ValueRange{});
    setCurrent(continueScan);
    Value nextKeyIndex =
        arith::AddIOp::create(builder, location, keyIndex, indexConstant(1));
    cf::BranchOp::create(builder, location, scan, ValueRange{nextKeyIndex});
    setCurrent(remember);
    sim::SimContainerWriteOp::create(builder, location, keys, knownCount,
                                     *convertedKey);
    cf::BranchOp::create(builder, location, append,
                         ValueRange{candidate, inputIndex});

    setCurrent(append);
    Value resultValue = append->getArgument(0);
    Value resultIndex = append->getArgument(1);
    if (method == ArrayMethod::UniqueIndex) {
      FailureOr<Value> convertedIndex =
          convert(sourceIndex(resultIndex), resultQueue.getElementType(), true,
                  location, true);
      if (failed(convertedIndex))
        return failure();
      resultValue = *convertedIndex;
    }
    Value appendIndex = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), result);
    sim::SimContainerWriteOp::create(builder, location, result, appendIndex,
                                     resultValue);
    cf::BranchOp::create(builder, location, outerStep, ValueRange{resultIndex});
    setCurrent(outerStep);
    Value nextInput = arith::AddIOp::create(
        builder, location, outerStep->getArgument(0), indexConstant(1));
    cf::BranchOp::create(builder, location, outerHeader, ValueRange{nextInput});
    restoreIterator(saved);
    setCurrent(exit);
    return result;
  }

  return emitError(location)
             << "unsupported dynamic-array method " << methodName,
         failure();
}

FailureOr<Value>
UnitLowering::lowerAssociativeArrayMethod(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.empty()) {
    emitError(location)
        << "malformed associative-array method argument inventory";
    return failure();
  }
  bool withClause = op.getHasIteratorExpression();
  Operation *receiverNode = withClause ? children.back() : children.front();
  FailureOr<Type> semanticReceiverType =
      getNormalizedSemanticType(receiverNode);
  if (failed(semanticReceiverType))
    return failure();
  auto arrayType = dyn_cast<sim::AssocArrayType>(*semanticReceiverType);
  if (!arrayType)
    return failure();
  StringRef methodName = op.getCalleeName();
  ArrayMethod method = classifyArrayMethod(methodName);

  auto result = [&](Value value) -> FailureOr<Value> {
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType))
      return failure();
    return convert(value, *resultType, false, location);
  };

  if (method == ArrayMethod::Size || method == ArrayMethod::Num) {
    if (children.size() != 1)
      return emitError(location) << methodName << " takes no arguments",
             failure();
    FailureOr<Value> receiver = lowerExpression(children.front());
    if (failed(receiver))
      return failure();
    recordContainerSizeRead(*receiver, location);
    Value size = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), *receiver);
    return result(size);
  }
  if (method == ArrayMethod::Exists) {
    if (children.size() != 2)
      return emitError(location) << "exists takes one key argument", failure();
    FailureOr<Value> receiver = lowerExpression(children.front());
    Location keyLoc = getSemanticLocation(children[1]);
    FailureOr<EvaluatedIndex> key =
        evaluateIndex(children[1], IndexKind::AssocKey, keyLoc, arrayType);
    if (failed(receiver) || failed(key))
      return failure();
    recordContainerSizeRead(*receiver, location);
    Value absent = arith::ConstantIntOp::create(builder, location, 0, 1);
    if (key->isAlwaysInvalid()) {
      if (!readsSpeculatively)
        emitIgnoredAssocKeyWarning(keyLoc);
      return result(absent);
    }
    if (key->needsExternalAssocValidity()) {
      Block *validBlock = addBlock();
      Block *invalidBlock = addBlock();
      Block *present = addBlock();
      Block *resume = addBlock();
      resume->addArgument(builder.getI1Type(), location);
      cf::CondBranchOp::create(builder, location, key->valid, validBlock,
                               ValueRange{}, invalidBlock, ValueRange{});
      setCurrent(invalidBlock);
      if (!readsSpeculatively)
        emitIgnoredAssocKeyWarning(keyLoc);
      cf::BranchOp::create(builder, location, resume, ValueRange{absent});
      setCurrent(validBlock);
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *receiver);
      cf::CondBranchOp::create(builder, location, isNull, resume,
                               ValueRange{absent}, present, ValueRange{});
      setCurrent(present);
      Value exists = sim::SimAssocExistsOp::create(
          builder, location, builder.getI1Type(), *receiver, key->value);
      cf::BranchOp::create(builder, location, resume, ValueRange{exists});
      setCurrent(resume);
      return result(resume->getArgument(0));
    }
    // IEEE 1800-2023 7.8.4, 7.8.6, 7.9.3: probing an empty (null) associative
    // array allocates nothing; if the key can hold X or Z bits, warn only when
    // an unknown bit is actually present on the null path.
    Value isNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *receiver);
    bool keyMayHaveUnknown = isa<sim::LogicType>(key->value.getType()) ||
                             isa<sim::BoxType>(key->value.getType()) ||
                             sim::containsFourStateLeaf(key->value.getType());
    if (!keyMayHaveUnknown) {
      Block *present = addBlock();
      Block *resume = addBlock();
      resume->addArgument(builder.getI1Type(), location);
      cf::CondBranchOp::create(builder, location, isNull, resume,
                               ValueRange{absent}, present, ValueRange{});
      setCurrent(present);
      Value exists = sim::SimAssocExistsOp::create(
          builder, location, builder.getI1Type(), *receiver, key->value);
      cf::BranchOp::create(builder, location, resume, ValueRange{exists});
      setCurrent(resume);
      return result(resume->getArgument(0));
    }
    Block *nullBlock = addBlock();
    Block *present = addBlock();
    Block *resume = addBlock();
    resume->addArgument(builder.getI1Type(), location);
    cf::CondBranchOp::create(builder, location, isNull, nullBlock, ValueRange{},
                             present, ValueRange{});
    setCurrent(nullBlock);
    if (!readsSpeculatively) {
      Value checkSource =
          isa<sim::BoxType>(key->value.getType()) && key->written ? key->written
                                                                  : key->value;
      FailureOr<Value> known = valueHasNoUnknown(checkSource, keyLoc);
      if (failed(known))
        return failure();
      if (!matchPattern(*known, m_One())) {
        Block *warnBlock = addBlock();
        cf::CondBranchOp::create(builder, keyLoc, *known, resume,
                                 ValueRange{absent}, warnBlock, ValueRange{});
        setCurrent(warnBlock);
        emitIgnoredAssocKeyWarning(keyLoc);
      }
    }
    cf::BranchOp::create(builder, location, resume, ValueRange{absent});
    setCurrent(present);
    Value exists = sim::SimAssocExistsOp::create(
        builder, location, builder.getI1Type(), *receiver, key->value);
    cf::BranchOp::create(builder, location, resume, ValueRange{exists});
    setCurrent(resume);
    return result(resume->getArgument(0));
  }
  if (method == ArrayMethod::Delete) {
    if (children.size() > 2)
      return emitError(location) << "delete takes at most one key argument",
             failure();
    FailureOr<CapturedLValue> captured =
        captureLValue(children.front(), location);
    FailureOr<Value> loaded = succeeded(captured)
                                  ? loadCapturedLValue(*captured, location)
                                  : FailureOr<Value>(failure());
    if (failed(captured) || failed(loaded))
      return failure();
    Value falseResult = arith::ConstantIntOp::create(builder, location, 0, 1);
    std::optional<EvaluatedIndex> deleteKey;
    Location keyLoc = location;
    if (children.size() == 2) {
      keyLoc = getSemanticLocation(children[1]);
      FailureOr<EvaluatedIndex> key =
          evaluateIndex(children[1], IndexKind::AssocKey, keyLoc, arrayType);
      if (failed(key))
        return failure();
      deleteKey = *key;
      if (deleteKey->needsExternalAssocValidity() &&
          deleteKey->isAlwaysInvalid()) {
        emitIgnoredAssocKeyWarning(keyLoc);
        return falseResult;
      }
    }
    Block *finishDelete = nullptr;
    if (deleteKey && deleteKey->needsExternalAssocValidity()) {
      Block *validBlock = addBlock();
      Block *invalidBlock = addBlock();
      finishDelete = addBlock();
      cf::CondBranchOp::create(builder, location, deleteKey->valid, validBlock,
                               ValueRange{}, invalidBlock, ValueRange{});
      setCurrent(invalidBlock);
      emitIgnoredAssocKeyWarning(keyLoc);
      cf::BranchOp::create(builder, location, finishDelete);
      setCurrent(validBlock);
    }
    bool directStorage =
        captured->kind == CapturedLValue::Kind::Reference &&
        isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType>(
            captured->reference.getType());
    Value wasNull = sim::SimManagedIsNullOp::create(
        builder, location, builder.getI1Type(), *loaded);
    FailureOr<Value> usesDefault =
        containerLValueUsesAssocDefault(*captured, location);
    if (failed(usesDefault))
      return failure();
    Value updated = *loaded;
    if (*usesDefault) {
      Block *cloneBlock = addBlock();
      Block *ready = addBlock();
      ready->addArgument((*loaded).getType(), location);
      cf::CondBranchOp::create(builder, location, *usesDefault, cloneBlock,
                               ValueRange{}, ready, ValueRange{*loaded});
      setCurrent(cloneBlock);
      Value cloned = cloneSequentialValue(*loaded, location);
      cf::BranchOp::create(builder, location, ready, ValueRange{cloned});
      setCurrent(ready);
      updated = ready->getArgument(0);
    }
    Value commitCondition =
        directStorage
            ? Value{}
            : (*usesDefault
                   ? Value(arith::OrIOp::create(builder, location, wasNull,
                                                *usesDefault))
                   : wasNull);
    Value ownerReference = containerOwnerReference(*captured);
    Value existing = *loaded;
    Value epoch = ownerReference
                      ? containerEpoch(ownerReference, existing, location)
                      : Value{};
    FailureOr<Value> allocated = ensureAssocArray(updated, location);
    if (failed(allocated))
      return failure();
    updated = *allocated;
    if (!deleteKey) {
      sim::SimContainerDeleteOp::create(builder, location, updated);
    } else {
      sim::SimAssocDeleteOp::create(builder, location, updated,
                                    deleteKey->value);
    }
    if (!commitCondition) {
      // Deleting from an empty map need not publish its temporary storage.
      if (epoch)
        sim::SimContainerNotifyOwnerOp::create(
            builder, location, ownerReference, existing, epoch);
    } else {
      Block *publish = addBlock();
      Block *inPlace = epoch ? addBlock() : nullptr;
      Block *done = addBlock();
      cf::CondBranchOp::create(builder, location, commitCondition, publish,
                               ValueRange{}, inPlace ? inPlace : done,
                               ValueRange{});
      if (inPlace) {
        setCurrent(inPlace);
        sim::SimContainerNotifyOwnerOp::create(
            builder, location, ownerReference, existing, epoch);
        cf::BranchOp::create(builder, location, done);
      }
      setCurrent(publish);
      if (failed(writeCapturedLValue(*captured, updated, false, false, location,
                                     Value{}, StoredValue::Owned)))
        return failure();
      if (current->empty() ||
          !current->back().hasTrait<OpTrait::IsTerminator>())
        cf::BranchOp::create(builder, location, done);
      setCurrent(done);
    }
    if (finishDelete) {
      cf::BranchOp::create(builder, location, finishDelete);
      setCurrent(finishDelete);
    }
    return falseResult;
  }
  bool traversalMethod =
      method == ArrayMethod::First || method == ArrayMethod::Last ||
      method == ArrayMethod::Next || method == ArrayMethod::Prev;
  if (traversalMethod) {
    if (children.size() != 2)
      return emitError(location)
                 << methodName << " takes one key output argument",
             failure();
    // traverseAssoc finds nothing in a null array and allocates nothing.
    bool endpoint = method == ArrayMethod::First || method == ArrayMethod::Last;
    FailureOr<Value> receiver = lowerExpression(children.front());
    // next() and prev() read the key they replace (7.9.6, 7.9.7). Under `@*`,
    // all four traversal methods add their key argument (9.4.2.2).
    FailureOr<Value> destination = [&] {
      if (endpoint)
        return lowerWriteTarget(children[1]);
      return lowerExpression(children[1], true);
    }();
    if (failed(receiver) || failed(destination))
      return failure();
    EvaluatedIndex inputKey;
    if (endpoint) {
      inputKey.value =
          createDefaultValue(builder, location, arrayType.getKeyType());
    } else {
      FailureOr<Value> currentKey = loadReference(*destination, location);
      if (failed(currentKey))
        return failure();
      FailureOr<EvaluatedIndex> normalized = normalizeIndexValue(
          *currentKey, isSignedNode(children[1]), /*fillsTarget=*/false,
          /*constantInvalid=*/false, IndexKind::AssocKey, location, arrayType);
      if (failed(normalized))
        return failure();
      inputKey = *normalized;
    }
    int32_t direction =
        method == ArrayMethod::First || method == ArrayMethod::Next ? 1 : -1;
    Block *done = addBlock();
    done->addArgument(builder.getI1Type(), location);
    Value traverseKey = inputKey.value;
    if (inputKey.needsExternalAssocValidity()) {
      Block *validBlock = addBlock();
      Block *invalidBlock = addBlock();
      cf::CondBranchOp::create(builder, location, inputKey.valid, validBlock,
                               ValueRange{}, invalidBlock, ValueRange{});
      setCurrent(invalidBlock);
      emitIgnoredAssocKeyWarning(location);
      Value falseVal = arith::ConstantIntOp::create(builder, location, 0, 1);
      cf::BranchOp::create(builder, location, done, ValueRange{falseVal});
      setCurrent(validBlock);
    } else if (traverseKey.getType() != arrayType.getKeyType() &&
               isa<sim::LogicType>(traverseKey.getType())) {
      auto [bits, known] = splitKnownBits(traverseKey, location);
      Block *validBlock = addBlock();
      Block *invalidBlock = addBlock();
      cf::CondBranchOp::create(builder, location, known, validBlock,
                               ValueRange{}, invalidBlock, ValueRange{});
      setCurrent(invalidBlock);
      emitIgnoredAssocKeyWarning(location);
      Value falseVal = arith::ConstantIntOp::create(builder, location, 0, 1);
      cf::BranchOp::create(builder, location, done, ValueRange{falseVal});
      setCurrent(validBlock);
      FailureOr<Value> convertedKey =
          convert(bits, arrayType.getKeyType(), isSignedNode(children[1]),
                  location, arrayType.getSignedKey());
      if (failed(convertedKey))
        return failure();
      traverseKey = *convertedKey;
    }
    FailureOr<std::pair<Value, Value>> traversed =
        traverseAssoc(*receiver, traverseKey, direction, endpoint, location);
    if (failed(traversed))
      return failure();
    Block *store = addBlock();
    cf::CondBranchOp::create(builder, location, traversed->second, store,
                             ValueRange{}, done, ValueRange{traversed->second});
    setCurrent(store);
    FailureOr<Type> destinationType = getNormalizedSemanticType(children[1]);
    if (failed(destinationType))
      return failure();
    FailureOr<Value> converted =
        convert(traversed->first, *destinationType, arrayType.getSignedKey(),
                location, isSignedNode(children[1]));
    if (failed(converted) ||
        failed(storeReference(*destination, *converted, location)))
      return failure();
    cf::BranchOp::create(builder, location, done,
                         ValueRange{traversed->second});
    setCurrent(done);
    return result(done->getArgument(0));
  }

  bool expressionMethod =
      method == ArrayMethod::Sum || method == ArrayMethod::Product ||
      method == ArrayMethod::And || method == ArrayMethod::Or ||
      method == ArrayMethod::Xor || method == ArrayMethod::Find ||
      method == ArrayMethod::FindIndex || method == ArrayMethod::FindFirst ||
      method == ArrayMethod::FindFirstIndex ||
      method == ArrayMethod::FindLast || method == ArrayMethod::FindLastIndex ||
      method == ArrayMethod::Min || method == ArrayMethod::Max ||
      method == ArrayMethod::Unique || method == ArrayMethod::UniqueIndex ||
      method == ArrayMethod::Map;
  if (expressionMethod) {
    if (children.size() != (withClause ? 2u : 1u)) {
      emitError(location)
          << "malformed associative-array expression-method inventory";
      return failure();
    }
    FailureOr<Value> receiver = lowerExpression(receiverNode);
    if (failed(receiver))
      return failure();
    receiver = ensureAssocArray(*receiver, location);
    if (failed(receiver))
      return failure();
    Type valueQueueType = sim::QueueType::get(function.getContext(),
                                              arrayType.getElementType(), 0);
    Type keyQueueType =
        sim::QueueType::get(function.getContext(), arrayType.getKeyType(), 0);
    FailureOr<ContainerElementDescriptor> valueDescriptor =
        describeContainerElement(arrayType.getElementType(), location);
    FailureOr<ContainerElementDescriptor> keyDescriptor =
        describeContainerElement(arrayType.getKeyType(), location);
    if (failed(valueDescriptor) || failed(keyDescriptor))
      return failure();
    Value zero = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(0));
    auto createQueue = [&](Type type,
                           const ContainerElementDescriptor &descriptor) {
      return sim::SimContainerCreateOp::create(
          builder, location, type, zero, descriptor.typeID,
          static_cast<sim::ElementKind>(descriptor.kind),
          static_cast<sim::ElementFlags>(descriptor.flags),
          descriptor.valueSize, descriptor.alignment, descriptor.bitWidth,
          builder.getDenseI64ArrayAttr(descriptor.traceOffsets),
          builder.getDenseI32ArrayAttr(descriptor.traceKinds),
          sim::ContainerKind::Queue, UINT64_MAX);
    };
    Value orderedValues = createQueue(valueQueueType, *valueDescriptor);
    Value orderedKeys = createQueue(keyQueueType, *keyDescriptor);
    Value defaultKey =
        createDefaultValue(builder, location, arrayType.getKeyType());
    FailureOr<std::pair<Value, Value>> first =
        traverseAssoc(*receiver, defaultKey, 1, true, location);
    if (failed(first))
      return failure();
    Block *header = addBlock();
    header->addArgument(arrayType.getKeyType(), location);
    header->addArgument(builder.getI1Type(), location);
    Block *body = addBlock();
    Block *exit = addBlock();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{first->first, first->second});
    setCurrent(header);
    Value key = header->getArgument(0);
    cf::CondBranchOp::create(builder, location, header->getArgument(1), body,
                             ValueRange{}, exit, ValueRange{});
    setCurrent(body);
    Value value = sim::SimAssocReadOp::create(
        builder, location, arrayType.getElementType(), *receiver, key);
    Value ordinal = sim::SimContainerSizeOp::create(
        builder, location, builder.getI64Type(), orderedValues);
    sim::SimContainerWriteOp::create(builder, location, orderedValues, ordinal,
                                     value);
    sim::SimContainerWriteOp::create(builder, location, orderedKeys, ordinal,
                                     key);
    FailureOr<std::pair<Value, Value>> next =
        traverseAssoc(*receiver, key, 1, false, location);
    if (failed(next))
      return failure();
    cf::BranchOp::create(builder, location, header,
                         ValueRange{next->first, next->second});
    setCurrent(exit);

    if (method == ArrayMethod::Map) {
      if (!withClause)
        return emitError(location) << "map requires a with clause", failure();
      FailureOr<Type> resultType = queryNormalizedSemanticType(op);
      auto resultArray = succeeded(resultType)
                             ? dyn_cast<sim::AssocArrayType>(*resultType)
                             : sim::AssocArrayType{};
      if (!resultArray || resultArray.getKeyType() != arrayType.getKeyType())
        return failure();
      FailureOr<Value> mappedArray = createAssocArray(resultArray, location);
      if (failed(mappedArray))
        return failure();
      auto iteratorPath =
          op->getAttrOfType<StringAttr>("iterator_variable_path");
      if (!iteratorPath)
        return emitError(location)
                   << "map with clause has no iterator-variable path",
               failure();
      StringRef path = iteratorPath.getValue();
      Value savedValue = values.lookup(path);
      Value savedIndex = iteratorIndices.lookup(path);
      Value count = sim::SimContainerSizeOp::create(
          builder, location, builder.getI64Type(), orderedValues);
      Block *mapHeader = addBlock();
      mapHeader->addArgument(builder.getI64Type(), location);
      Block *mapBody = addBlock();
      Block *mapExit = addBlock();
      cf::BranchOp::create(builder, location, mapHeader, ValueRange{zero});
      setCurrent(mapHeader);
      Value index = mapHeader->getArgument(0);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, index, count);
      cf::CondBranchOp::create(builder, location, more, mapBody, ValueRange{},
                               mapExit, ValueRange{});
      setCurrent(mapBody);
      Value item = sim::SimContainerReadOp::create(
          builder, location, arrayType.getElementType(), orderedValues, index);
      Value itemKey = sim::SimContainerReadOp::create(
          builder, location, arrayType.getKeyType(), orderedKeys, index);
      values[path] = item;
      iteratorIndices[path] = itemKey;
      FailureOr<Value> mapped = lowerWithClause(children.front());
      if (failed(mapped))
        return failure();
      FailureOr<Value> converted =
          convert(*mapped, resultArray.getElementType(),
                  isSignedNode(children.front()), location);
      if (failed(converted))
        return failure();
      sim::SimAssocWriteOp::create(builder, location, *mappedArray, itemKey,
                                   *converted);
      Value one =
          arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                    builder.getI64IntegerAttr(1));
      Value following = arith::AddIOp::create(builder, location, index, one);
      cf::BranchOp::create(builder, location, mapHeader, ValueRange{following});
      if (savedValue)
        values[path] = savedValue;
      else
        values.erase(path);
      if (savedIndex)
        iteratorIndices[path] = savedIndex;
      else
        iteratorIndices.erase(path);
      setCurrent(mapExit);
      return *mappedArray;
    }
    return lowerArrayMethod(op, orderedValues, orderedKeys);
  }

  return emitError(location)
             << "unsupported associative-array method " << methodName,
         failure();
}

} // namespace talos::simlowering
