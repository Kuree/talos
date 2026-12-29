//===- LowerUnitFileSystemCalls.cpp - Lower file I/O semantics ----------===//

#include "LowerUnit.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include <limits>

using namespace mlir;

namespace talos::simlowering {

FailureOr<Value>
UnitLowering::lowerFileSystemCall(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  Value context = function.getBody().front().getArgument(0);
  auto i32 = builder.getI32Type();
  auto i64 = builder.getI64Type();

  auto constant = [&](IntegerType type, int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, value));
  };
  auto lowerInteger = [&](Operation *child,
                          IntegerType type) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    return convert(*value, type, isSignedNode(child), location);
  };
  auto getStringLiteral = [&](Operation *child) {
    Operation *spelling = child;
    while (isa<semantic::SVConversionExpressionOp>(spelling)) {
      SmallVector<Operation *> convertedChildren = getChildren(spelling);
      if (convertedChildren.size() != 1)
        break;
      spelling = convertedChildren.front();
    }
    return dyn_cast<semantic::SVStringLiteralOp>(spelling);
  };
  auto lowerBytes = [&](Operation *child) -> FailureOr<Value> {
    auto literal = getStringLiteral(child);
    if (!literal) {
      emitError(getSemanticLocation(child))
          << "only literal strings are supported by this system call";
      return failure();
    }
    return sim::SimBytesConstantOp::create(builder,
                                           getSemanticLocation(literal),
                                           literal.getConstantValue())
        .getResult();
  };
  auto convertResult = [&](Value value) -> FailureOr<Value> {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    return convert(value, *type, true, location);
  };
  auto dummyTaskResult = [&]() -> Value {
    return constant(builder.getI1Type(), 0);
  };

  if (name == "$system") {
    if (children.size() > 1) {
      emitError(location) << "$system accepts at most one command argument";
      return failure();
    }
    Type stringType = sim::StringType::get(function.getContext());
    Value command;
    if (children.empty()) {
      command =
          sim::SimStringLiteralOp::create(builder, location, stringType, "");
    } else {
      FailureOr<Value> lowered = lowerExpression(children.front());
      if (failed(lowered))
        return failure();
      FailureOr<Value> converted = convert(
          *lowered, stringType, isSignedNode(children.front()), location);
      if (failed(converted))
        return failure();
      command = *converted;
    }
    Value result =
        sim::SimSystemOp::create(builder, location, i32, context, command);
    return convertResult(result);
  }

  if (name == "$writememb" || name == "$writememh") {
    if (children.size() < 2 || children.size() > 4) {
      emitError(location) << name << " requires two to four arguments";
      return failure();
    }

    Operation *actual = children[1];
    FailureOr<Type> memoryType = queryNormalizedSemanticType(actual);
    auto array = succeeded(memoryType)
                     ? dyn_cast<sim::UnpackedArrayType>(*memoryType)
                     : sim::UnpackedArrayType{};
    auto dynamicArray = succeeded(memoryType)
                            ? dyn_cast<sim::DynamicArrayType>(*memoryType)
                            : sim::DynamicArrayType{};
    auto queue = succeeded(memoryType) ? dyn_cast<sim::QueueType>(*memoryType)
                                       : sim::QueueType{};
    auto associative = succeeded(memoryType)
                           ? dyn_cast<sim::AssocArrayType>(*memoryType)
                           : sim::AssocArrayType{};
    if (!array && !dynamicArray && !queue && !associative) {
      emitError(getSemanticLocation(actual))
          << name << " requires an unpacked array";
      return failure();
    }
    if (associative && (!sim::getPackedWidth(associative.getKeyType()) ||
                        associative.getWildcardIndex())) {
      emitError(getSemanticLocation(actual))
          << name << " associative array indices must be integral";
      return failure();
    }

    SmallVector<sim::UnpackedArrayType> dimensions;
    Type elementType;
    if (array) {
      elementType = array;
      while (auto dimension = dyn_cast<sim::UnpackedArrayType>(elementType)) {
        dimensions.push_back(dimension);
        elementType = dimension.getElementType();
      }
    } else {
      elementType = dynamicArray ? dynamicArray.getElementType()
                    : queue      ? queue.getElementType()
                                 : associative.getElementType();
    }
    std::optional<unsigned> elementWidth = sim::getPackedWidth(elementType);
    if (!elementWidth || *elementWidth == 0) {
      emitError(getSemanticLocation(actual))
          << name << " memory elements must be packed values";
      return failure();
    }

    auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
    StringAttr lexicalScope = getSystemScopeDisplayPath(op);
    if (!lexicalScope)
      lexicalScope = getUnitDisplayScope();
    if (!timeMultiplier || !lexicalScope) {
      op.emitError("memory write has no elaborated lexical timing scope");
      return failure();
    }
    auto openForWrite = [&]() -> FailureOr<Value> {
      if (getStringLiteral(children[0])) {
        FailureOr<Value> path = lowerBytes(children[0]);
        if (failed(path))
          return failure();
        Value mode = sim::SimBytesConstantOp::create(builder, location, "w");
        return sim::SimFileOpenOp::create(builder, location, i32, context,
                                          *path, mode)
            .getDescriptor();
      }
      FailureOr<Value> pathValue = lowerExpression(children[0]);
      Type stringType = sim::StringType::get(function.getContext());
      FailureOr<Value> path = succeeded(pathValue)
                                  ? convert(*pathValue, stringType,
                                            isSignedNode(children[0]), location)
                                  : FailureOr<Value>(failure());
      if (failed(path))
        return failure();
      Value modeBits =
          arith::ConstantOp::create(builder, location, builder.getI8Type(),
                                    builder.getI8IntegerAttr('w'));
      Value mode = sim::SimStringFromPackedOp::create(builder, location,
                                                      stringType, modeBits);
      return sim::SimFileOpenStringOp::create(builder, location, i32, context,
                                              *path, mode)
          .getDescriptor();
    };
    auto emitMessage = [&](StringRef severity, StringRef detail) {
      Value standardError = constant(i32, static_cast<int32_t>(0x80000002u));
      Value item = sim::SimBytesConstantOp::create(
          builder, location,
          (Twine(severity) + ": " + name + ": " + detail).str());
      sim::SimDisplayOp::create(builder, location, context, standardError,
                                ValueRange{item}, true, sim::Radix::Decimal,
                                builder.getDenseI32ArrayAttr({0}), lexicalScope,
                                StringAttr{}, timeMultiplier, IntegerAttr{});
    };
    auto emitWord = [&](Value descriptor, Value word) {
      sim::SimDisplayOp::create(
          builder, location, context, descriptor, ValueRange{word}, true,
          static_cast<sim::Radix>(name == "$writememb" ? 2 : 16),
          ArrayRef<int32_t>{0}, lexicalScope, op.getSystemLibraryCellAttr(),
          timeMultiplier, designTimePrecisionExponent());
    };

    Operation *memorySource = actual;
    Type storageType = *memoryType;
    auto range = dyn_cast<semantic::SVRangeSelectExpressionOp>(actual);
    SmallVector<Operation *> selection;
    if (range && array) {
      selection = getChildren(range);
      if (selection.size() != 3)
        return range.emitError("malformed memory slice"), failure();
      memorySource = selection.front();
      FailureOr<Type> sourceType = getNormalizedSemanticType(memorySource);
      if (failed(sourceType))
        return failure();
      auto sourceArray = dyn_cast<sim::UnpackedArrayType>(*sourceType);
      if (!sourceArray ||
          sourceArray.getElementType() != array.getElementType())
        return range.emitError("memory slice requires a fixed unpacked array"),
               failure();
      storageType = sourceArray;
    }

    FailureOr<Value> memory =
        lowerExpression(memorySource, static_cast<bool>(array));
    if (failed(memory))
      return failure();
    if (array) {
      auto reference = dyn_cast<sim::RefType>((*memory).getType());
      if (!reference || reference.getElementType() != storageType) {
        emitError(getSemanticLocation(actual))
            << name << " fixed memory must be a readable unpacked array";
        return failure();
      }
    }

    Value sliceLow, sliceHigh, sliceInMemory;
    if (!selection.empty()) {
      // IEEE 1800-2023 21.4–21.5 (LRM 44535–44545, 44755–44763):
      // explicit addresses refer to the selected slice's source indices.
      // Evaluate the slice once and index its backing memory in the same
      // loop that writes an unsliced array.
      // Allow a sign bit for an unsigned 64-bit base and a carry or borrow
      // when computing the other endpoint before narrowing the addresses.
      auto boundType = builder.getIntegerType(i64.getWidth() + 2);
      FailureOr<Value> first = lowerInteger(selection[1], boundType);
      if (failed(first))
        return failure();
      Value low, high;
      switch (range.getSelectionKind()) {
      case semantic::SVRangeSelectionKind::Simple: {
        FailureOr<Value> last = lowerInteger(selection[2], boundType);
        if (failed(last))
          return failure();
        Value ascending = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, *first, *last);
        low = arith::SelectOp::create(builder, location, ascending, *first,
                                      *last);
        high = arith::SelectOp::create(builder, location, ascending, *last,
                                       *first);
        break;
      }
      case semantic::SVRangeSelectionKind::IndexedUp: {
        low = *first;
        Value span =
            constant(boundType, sim::getAggregateNumElements(array) - 1);
        high = arith::AddIOp::create(builder, location, low, span);
        break;
      }
      case semantic::SVRangeSelectionKind::IndexedDown: {
        high = *first;
        Value span =
            constant(boundType, sim::getAggregateNumElements(array) - 1);
        low = arith::SubIOp::create(builder, location, high, span);
        break;
      }
      }
      auto source = cast<sim::UnpackedArrayType>(storageType);
      auto extendAddress = [&](int64_t index) -> Value {
        Value address = constant(i64, index);
        return arith::ExtSIOp::create(builder, location, boundType, address);
      };
      Value minAddress =
          extendAddress(std::min(source.getLeft(), source.getRight()));
      Value maxAddress =
          extendAddress(std::max(source.getLeft(), source.getRight()));
      // The selected memory slice supplies the addresses for the file
      // (IEEE 1800-2023 21.4, LRM 44535–44545). Validate its bounds before
      // opening the file or deriving any element references.
      Value lowInSource = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, low, minAddress);
      Value highInSource = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sle, high, maxAddress);
      sliceInMemory =
          arith::AndIOp::create(builder, location, lowInSource, highInSource);
      sliceLow = arith::TruncIOp::create(builder, location, i64, low);
      sliceHigh = arith::TruncIOp::create(builder, location, i64, high);
    }

    if (associative) {
      Type keyType = associative.getKeyType();
      auto compareKeys =
          [&](Value lhs, Value rhs, arith::CmpIPredicate integerPredicate,
              sim::CompareKind logicPredicate) -> FailureOr<Value> {
        if (!isa<sim::LogicType>(keyType))
          return arith::CmpIOp::create(builder, location, integerPredicate, lhs,
                                       rhs)
              .getResult();
        Value compared = sim::SimLogicCompareOp::create(
            builder, location, sim::LogicType::get(function.getContext(), 1),
            logicPredicate, lhs, rhs);
        return truthValue(compared, location);
      };
      auto lowerKeyBound = [&](size_t index) -> FailureOr<Value> {
        FailureOr<Value> value = lowerExpression(children[index]);
        if (failed(value))
          return failure();
        return convert(*value, keyType, isSignedNode(children[index]), location,
                       associative.getSignedKey());
      };
      FailureOr<Value> start;
      FailureOr<Value> finish;
      bool hasStart = children.size() >= 3 &&
                      !isa<semantic::SVEmptyArgumentExpressionOp>(children[2]);
      bool hasFinish = children.size() >= 4 &&
                       !isa<semantic::SVEmptyArgumentExpressionOp>(children[3]);
      if (hasStart)
        start = lowerKeyBound(2);
      if (hasFinish)
        finish = lowerKeyBound(3);
      if ((hasStart && failed(start)) || (hasFinish && failed(finish)))
        return failure();
      auto greaterPredicate = associative.getSignedKey()
                                  ? arith::CmpIPredicate::sgt
                                  : arith::CmpIPredicate::ugt;
      auto greaterLogicPredicate = associative.getSignedKey()
                                       ? sim::CompareKind::SGT
                                       : sim::CompareKind::UGT;
      Value descending = constant(builder.getI1Type(), 0);
      if (hasStart && hasFinish) {
        FailureOr<Value> compared = compareKeys(
            *start, *finish, greaterPredicate, greaterLogicPredicate);
        if (failed(compared))
          return failure();
        descending = *compared;
      }

      Block *opened = addBlock();
      Block *header = addBlock();
      header->addArgument(keyType, location);
      header->addArgument(builder.getI1Type(), location);
      Block *body = addBlock();
      Block *write = addBlock();
      Block *step = addBlock();
      step->addArgument(keyType, location);
      Block *closeFile = addBlock();
      Block *openError = addBlock();
      Block *done = addBlock();

      FailureOr<Value> openedDescriptor = openForWrite();
      if (failed(openedDescriptor))
        return failure();
      Value descriptor = *openedDescriptor;
      Value isOpen =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                descriptor, constant(i32, 0));
      cf::CondBranchOp::create(builder, location, isOpen, opened, ValueRange{},
                               openError, ValueRange{});

      setCurrent(opened);
      Value initialKey = createDefaultValue(builder, location, keyType);
      if (!initialKey)
        return failure();
      FailureOr<std::pair<Value, Value>> first =
          traverseAssoc(*memory, initialKey, 1, true, location);
      FailureOr<std::pair<Value, Value>> last =
          traverseAssoc(*memory, initialKey, -1, true, location);
      if (failed(first) || failed(last))
        return failure();
      Value endpointKey = arith::SelectOp::create(builder, location, descending,
                                                  last->first, first->first);
      Value endpointValid = arith::SelectOp::create(
          builder, location, descending, last->second, first->second);
      cf::BranchOp::create(builder, location, header,
                           ValueRange{endpointKey, endpointValid});

      setCurrent(header);
      Value key = header->getArgument(0);
      Value valid = header->getArgument(1);
      cf::CondBranchOp::create(builder, location, valid, body, ValueRange{},
                               closeFile, ValueRange{});

      setCurrent(body);
      auto lowerPredicate = associative.getSignedKey()
                                ? arith::CmpIPredicate::sge
                                : arith::CmpIPredicate::uge;
      auto lowerLogicPredicate = associative.getSignedKey()
                                     ? sim::CompareKind::SGE
                                     : sim::CompareKind::UGE;
      auto upperPredicate = associative.getSignedKey()
                                ? arith::CmpIPredicate::sle
                                : arith::CmpIPredicate::ule;
      auto upperLogicPredicate = associative.getSignedKey()
                                     ? sim::CompareKind::SLE
                                     : sim::CompareKind::ULE;
      Value selected = constant(builder.getI1Type(), 1);
      if (hasStart) {
        Value lower = hasFinish
                          ? Value(arith::SelectOp::create(
                                builder, location, descending, *finish, *start))
                          : *start;
        FailureOr<Value> compared =
            compareKeys(key, lower, lowerPredicate, lowerLogicPredicate);
        if (failed(compared))
          return failure();
        selected =
            arith::AndIOp::create(builder, location, selected, *compared);
      }
      if (hasFinish) {
        Value upper = hasStart
                          ? Value(arith::SelectOp::create(
                                builder, location, descending, *start, *finish))
                          : *finish;
        FailureOr<Value> compared =
            compareKeys(key, upper, upperPredicate, upperLogicPredicate);
        if (failed(compared))
          return failure();
        selected =
            arith::AndIOp::create(builder, location, selected, *compared);
      }
      cf::CondBranchOp::create(builder, location, selected, write, ValueRange{},
                               step, ValueRange{key});

      setCurrent(write);
      FailureOr<Value> keyScalar = toPackedScalar(key, location);
      Value element = sim::SimAssocReadOp::create(builder, location,
                                                  elementType, *memory, key);
      FailureOr<Value> scalar = toPackedScalar(element, location);
      if (failed(keyScalar) || failed(scalar))
        return failure();
      Value addressFormat =
          sim::SimBytesConstantOp::create(builder, location, "@%h");
      sim::SimDisplayOp::create(builder, location, context, descriptor,
                                ValueRange{addressFormat, *keyScalar}, true,
                                sim::Radix::Hex, ArrayRef<int32_t>{0, 0},
                                lexicalScope, op.getSystemLibraryCellAttr(),
                                timeMultiplier, designTimePrecisionExponent());
      emitWord(descriptor, *scalar);
      cf::BranchOp::create(builder, location, step, ValueRange{key});

      setCurrent(step);
      Value previousKey = step->getArgument(0);
      FailureOr<std::pair<Value, Value>> next =
          traverseAssoc(*memory, previousKey, 1, false, location);
      FailureOr<std::pair<Value, Value>> previous =
          traverseAssoc(*memory, previousKey, -1, false, location);
      if (failed(next) || failed(previous))
        return failure();
      Value followingKey = arith::SelectOp::create(
          builder, location, descending, previous->first, next->first);
      Value followingValid = arith::SelectOp::create(
          builder, location, descending, previous->second, next->second);
      cf::BranchOp::create(builder, location, header,
                           ValueRange{followingKey, followingValid});

      setCurrent(closeFile);
      sim::SimFileCloseOp::create(builder, location, context, descriptor);
      cf::BranchOp::create(builder, location, done);

      setCurrent(openError);
      emitMessage("ERROR", "cannot open the memory file");
      sim::SimErrorOp::create(builder, location, context);
      cf::BranchOp::create(builder, location, done);

      setCurrent(done);
      return dummyTaskResult();
    }

    auto indexConstant = [&](int64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, i64,
                                       builder.getI64IntegerAttr(value));
    };
    Value low = sliceLow;
    if (!low)
      low = indexConstant(array ? std::min(dimensions.front().getLeft(),
                                           dimensions.front().getRight())
                                : 0);
    Value high;
    Value emptyDefault = constant(builder.getI1Type(), 0);
    if (sliceHigh)
      high = sliceHigh;
    else if (array)
      high = indexConstant(std::max(dimensions.front().getLeft(),
                                    dimensions.front().getRight()));
    else {
      Value size =
          sim::SimContainerSizeOp::create(builder, location, i64, *memory);
      high = arith::SubIOp::create(builder, location, size, indexConstant(1));
      bool explicitStart =
          children.size() >= 3 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(children[2]);
      bool explicitFinish =
          children.size() >= 4 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(children[3]);
      if (!explicitStart && !explicitFinish)
        emptyDefault =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  size, indexConstant(0));
    }
    auto addressArgument = [&](size_t index,
                               Value fallback) -> FailureOr<Value> {
      if (index >= children.size() ||
          isa<semantic::SVEmptyArgumentExpressionOp>(children[index]))
        return fallback;
      return lowerInteger(children[index], i64);
    };
    FailureOr<Value> start = addressArgument(2, low);
    FailureOr<Value> finish = addressArgument(3, high);
    if (failed(start) || failed(finish))
      return failure();

    uint64_t rowSizeValue = 1;
    for (sim::UnpackedArrayType dimension :
         array ? ArrayRef<sim::UnpackedArrayType>(dimensions).drop_front()
               : ArrayRef<sim::UnpackedArrayType>{}) {
      uint64_t extent =
          static_cast<uint64_t>(
              std::max(dimension.getLeft(), dimension.getRight()) -
              std::min(dimension.getLeft(), dimension.getRight())) +
          1;
      if (extent != 0 &&
          rowSizeValue > static_cast<uint64_t>(INT64_MAX) / extent) {
        emitError(getSemanticLocation(actual))
            << name << " multidimensional row size exceeds 64 bits";
        return failure();
      }
      rowSizeValue *= extent;
    }
    Value rowSize = indexConstant(static_cast<int64_t>(rowSizeValue));
    Value descending = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::sgt, *start, *finish);
    auto withinMemory = [&](Value value) -> Value {
      Value withinLow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sge, value, low);
      Value withinHigh = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::sle, value, high);
      return arith::AndIOp::create(builder, location, withinLow, withinHigh);
    };
    Value startInMemory = withinMemory(*start);
    Value finishInMemory = withinMemory(*finish);
    Value validBounds =
        arith::AndIOp::create(builder, location, startInMemory, finishInMemory);
    if (sliceInMemory)
      validBounds =
          arith::AndIOp::create(builder, location, validBounds, sliceInMemory);
    validBounds =
        arith::OrIOp::create(builder, location, validBounds, emptyDefault);

    Block *openFile = addBlock();
    Block *beginFile = addBlock();
    Block *header = addBlock();
    header->addArgument(i64, location);
    header->addArgument(i64, location);
    Block *body = addBlock();
    Block *advance = addBlock();
    Block *closeFile = addBlock();
    Block *openError = addBlock();
    Block *boundsError = addBlock();
    Block *done = addBlock();
    cf::CondBranchOp::create(builder, location, validBounds, openFile,
                             ValueRange{}, boundsError, ValueRange{});

    setCurrent(openFile);
    FailureOr<Value> openedDescriptor = openForWrite();
    if (failed(openedDescriptor))
      return failure();
    Value descriptor = *openedDescriptor;
    Value opened =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              descriptor, constant(i32, 0));
    cf::CondBranchOp::create(builder, location, opened, beginFile, ValueRange{},
                             openError, ValueRange{});

    setCurrent(beginFile);
    cf::CondBranchOp::create(builder, location, emptyDefault, closeFile,
                             ValueRange{}, header,
                             ValueRange{*start, indexConstant(0)});

    setCurrent(header);
    Value address = header->getArgument(0);
    Value subword = header->getArgument(1);
    cf::BranchOp::create(builder, location, body);

    setCurrent(body);
    Value element;
    if (array) {
      Value elementReference = *memory;
      uint64_t stride = rowSizeValue;
      for (auto [position, dimension] : llvm::enumerate(dimensions)) {
        Value index = address;
        if (position != 0) {
          uint64_t extent =
              static_cast<uint64_t>(
                  std::max(dimension.getLeft(), dimension.getRight()) -
                  std::min(dimension.getLeft(), dimension.getRight())) +
              1;
          stride /= extent;
          Value ordinal = subword;
          if (stride != 1)
            ordinal = arith::DivUIOp::create(
                builder, location, ordinal,
                indexConstant(static_cast<int64_t>(stride)));
          ordinal = arith::RemUIOp::create(
              builder, location, ordinal,
              indexConstant(static_cast<int64_t>(extent)));
          index = arith::AddIOp::create(
              builder, location,
              indexConstant(
                  std::min(dimension.getLeft(), dimension.getRight())),
              ordinal);
        }
        elementReference = sim::SimRefArrayElementOp::create(
            builder, location,
            sim::RefType::get(function.getContext(),
                              dimension.getElementType()),
            elementReference, index);
      }
      FailureOr<Value> loaded = loadReference(elementReference, location);
      if (failed(loaded))
        return failure();
      element = *loaded;
    } else {
      element = sim::SimContainerReadOp::create(builder, location, elementType,
                                                *memory, address);
    }
    FailureOr<Value> scalar = toPackedScalar(element, location);
    if (failed(scalar))
      return failure();
    emitWord(descriptor, *scalar);
    cf::BranchOp::create(builder, location, advance);

    setCurrent(advance);
    Value incrementedSubword =
        arith::AddIOp::create(builder, location, subword, indexConstant(1));
    Value rowComplete =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              incrementedSubword, rowSize);
    Value atFinish = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, address, *finish);
    Value complete =
        arith::AndIOp::create(builder, location, rowComplete, atFinish);
    Value step = arith::SelectOp::create(builder, location, descending,
                                         indexConstant(-1), indexConstant(1));
    Value steppedAddress =
        arith::AddIOp::create(builder, location, address, step);
    Value nextAddress = arith::SelectOp::create(builder, location, rowComplete,
                                                steppedAddress, address);
    Value nextSubword = arith::SelectOp::create(
        builder, location, rowComplete, indexConstant(0), incrementedSubword);
    cf::CondBranchOp::create(builder, location, complete, closeFile,
                             ValueRange{}, header,
                             ValueRange{nextAddress, nextSubword});

    setCurrent(closeFile);
    sim::SimFileCloseOp::create(builder, location, context, descriptor);
    cf::BranchOp::create(builder, location, done);

    setCurrent(openError);
    emitMessage("ERROR", "cannot open the memory file");
    sim::SimErrorOp::create(builder, location, context);
    cf::BranchOp::create(builder, location, done);

    setCurrent(boundsError);
    emitMessage("ERROR", "address is outside the selected memory range");
    sim::SimErrorOp::create(builder, location, context);
    cf::BranchOp::create(builder, location, done);

    setCurrent(done);
    return dummyTaskResult();
  }

  if (name == "$readmemb" || name == "$readmemh" || name == "$sreadmemb" ||
      name == "$sreadmemh") {
    // IEEE 1800-2023 D.14: $sreadmem* take (mem_name, start_address,
    // finish_address, string {, string}) and load from the strings instead of
    // a file; every other rule is that of $readmem* (21.4).
    bool fromStrings = name.starts_with("$s");
    size_t memoryIndex = fromStrings ? 0 : 1;
    size_t startIndex = fromStrings ? 1 : 2;
    size_t finishIndex = fromStrings ? 2 : 3;
    if (fromStrings ? children.size() < 4
                    : (children.size() < 2 || children.size() > 4)) {
      emitError(location) << name
                          << (fromStrings ? " requires at least four arguments"
                                          : " requires two to four arguments");
      return failure();
    }

    Operation *actual = children[memoryIndex];
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(actual)) {
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() == 2 &&
          isa<semantic::SVEmptyArgumentExpressionOp>(outputChildren[1]))
        actual = outputChildren.front();
    }
    FailureOr<Type> memoryType = queryNormalizedSemanticType(actual);
    auto array = succeeded(memoryType)
                     ? dyn_cast<sim::UnpackedArrayType>(*memoryType)
                     : sim::UnpackedArrayType{};
    auto dynamicArray = succeeded(memoryType)
                            ? dyn_cast<sim::DynamicArrayType>(*memoryType)
                            : sim::DynamicArrayType{};
    auto queue = succeeded(memoryType) ? dyn_cast<sim::QueueType>(*memoryType)
                                       : sim::QueueType{};
    auto associative = succeeded(memoryType)
                           ? dyn_cast<sim::AssocArrayType>(*memoryType)
                           : sim::AssocArrayType{};
    if (!array && !dynamicArray && !queue && !associative) {
      emitError(getSemanticLocation(actual))
          << name << " requires an unpacked array";
      return failure();
    }
    if (associative && (!sim::getPackedWidth(associative.getKeyType()) ||
                        associative.getWildcardIndex())) {
      emitError(getSemanticLocation(actual))
          << name << " associative array indices must be integral";
      return failure();
    }
    ArrayAttr enumKeyValues =
        op->getAttrOfType<ArrayAttr>(readMemEnumKeyValuesAttrName);
    ArrayAttr enumElementValues =
        op->getAttrOfType<ArrayAttr>(readMemEnumElementValuesAttrName);
    SmallVector<sim::UnpackedArrayType> dimensions;
    Type elementType;
    if (array) {
      elementType = array;
      while (auto dimension = dyn_cast<sim::UnpackedArrayType>(elementType)) {
        dimensions.push_back(dimension);
        elementType = dimension.getElementType();
      }
    } else {
      elementType = dynamicArray ? dynamicArray.getElementType()
                    : queue      ? queue.getElementType()
                                 : associative.getElementType();
    }
    std::optional<unsigned> elementWidth = sim::getPackedWidth(elementType);
    if (!elementWidth || *elementWidth == 0) {
      emitError(getSemanticLocation(actual))
          << name << " memory elements must be packed values";
      return failure();
    }
    SmallVector<ParsedConstant> parsedElementEnums;
    if (enumElementValues) {
      for (Attribute attribute : enumElementValues) {
        auto spelling = dyn_cast<StringAttr>(attribute);
        FailureOr<ParsedConstant> parsed =
            spelling ? parseSVInteger(spelling.getValue(), *elementWidth,
                                      getSemanticLocation(actual))
                     : FailureOr<ParsedConstant>(failure());
        if (failed(parsed) || !parsed->unknown.isZero()) {
          emitError(getSemanticLocation(actual))
              << name << " has malformed enum element metadata";
          return failure();
        }
        parsedElementEnums.push_back(std::move(*parsed));
      }
      if (parsedElementEnums.empty()) {
        emitError(getSemanticLocation(actual))
            << name << " enum element type has no values";
        return failure();
      }
    }
    Value memory;
    SmallVector<Value> sliceReferences;
    if (isa<semantic::SVRangeSelectExpressionOp>(actual)) {
      FailureOr<CapturedLValue> slice = [&] {
        llvm::SaveAndRestore<bool> sensitiveCallTarget(
            sensitiveImplicitEventWriteTarget, observesImplicitEvent());
        return captureWriteTarget(actual, location);
      }();
      if (failed(slice) ||
          slice->kind != CapturedLValue::Kind::AggregateSlice ||
          slice->children.empty()) {
        emitError(getSemanticLocation(actual))
            << name << " memory slice must be writable";
        return failure();
      }
      for (const CapturedLValue &element : slice->children) {
        if (!isa<sim::RefType>(element.reference.getType())) {
          emitError(getSemanticLocation(actual))
              << name << " memory slice must contain writable elements";
          return failure();
        }
        sliceReferences.push_back(element.reference);
      }
    } else {
      FailureOr<Value> memoryReference = lowerWriteTarget(actual);
      if (failed(memoryReference) ||
          !isa<sim::RefType, sim::ManagedRefType, sim::ArgumentRefType>(
              (*memoryReference).getType())) {
        emitError(getSemanticLocation(actual))
            << name << " memory must be writable";
        return failure();
      }
      if (array) {
        auto reference = dyn_cast<sim::RefType>((*memoryReference).getType());
        if (!reference || reference.getElementType() != *memoryType) {
          emitError(getSemanticLocation(actual))
              << name << " fixed memory must be a writable unpacked array";
          return failure();
        }
        memory = *memoryReference;
      } else {
        FailureOr<Value> loaded = loadReference(*memoryReference, location);
        if (failed(loaded))
          return failure();
        memory = cloneSequentialValue(*loaded, location);
        if (associative) {
          FailureOr<Value> allocated = ensureAssocArray(memory, location);
          if (failed(allocated))
            return failure();
          memory = *allocated;
        }
        if (isa<sim::RefType>((*memoryReference).getType()))
          sim::SimRefStoreOp::create(builder, location, memory,
                                     *memoryReference);
        else if (isa<sim::ManagedRefType>((*memoryReference).getType()))
          sim::SimManagedStoreOp::create(builder, location, memory,
                                         *memoryReference);
        else
          sim::SimArgumentRefStoreOp::create(builder, location, memory,
                                             *memoryReference);
      }
    }

    Value descriptor;
    if (fromStrings) {
      // The strings have the format of $readmem input files; they are read as
      // one stream with a line break between them, so that white space ends
      // each string's last number and a // comment stops at the string's end.
      Type stringType = sim::StringType::get(function.getContext());
      SmallVector<Value> parts;
      for (Operation *child : llvm::drop_begin(children, 3)) {
        if (!parts.empty())
          parts.push_back(sim::SimStringLiteralOp::create(builder, location,
                                                          stringType, "\n"));
        FailureOr<Value> value = lowerExpression(child);
        FailureOr<Value> converted =
            succeeded(value) ? convert(*value, stringType, isSignedNode(child),
                                       location)
                             : FailureOr<Value>(failure());
        if (failed(converted))
          return failure();
        parts.push_back(*converted);
      }
      Value data = parts.size() == 1
                       ? parts.front()
                       : Value(sim::SimStringConcatOp::create(
                             builder, location, stringType, parts));
      // The runtime opens a string-backed stream for this mode, which no
      // user string can spell: SystemVerilog strings never hold NUL (6.16).
      Value mode = sim::SimStringLiteralOp::create(
          builder, location, stringType, StringRef("\0m", 2));
      descriptor = sim::SimFileOpenStringOp::create(builder, location, i32,
                                                    context, data, mode)
                       .getDescriptor();
    } else if (getStringLiteral(children[0])) {
      FailureOr<Value> path = lowerBytes(children[0]);
      if (failed(path))
        return failure();
      Value mode = sim::SimBytesConstantOp::create(builder, location, "r");
      descriptor = sim::SimFileOpenOp::create(builder, location, i32, context,
                                              *path, mode)
                       .getDescriptor();
    } else {
      FailureOr<Value> pathValue = lowerExpression(children[0]);
      Type stringType = sim::StringType::get(function.getContext());
      FailureOr<Value> path = succeeded(pathValue)
                                  ? convert(*pathValue, stringType,
                                            isSignedNode(children[0]), location)
                                  : FailureOr<Value>(failure());
      if (failed(path))
        return failure();
      Value modeBits =
          arith::ConstantOp::create(builder, location, builder.getI8Type(),
                                    builder.getI8IntegerAttr('r'));
      Value mode = sim::SimStringFromPackedOp::create(builder, location,
                                                      stringType, modeBits);
      descriptor = sim::SimFileOpenStringOp::create(builder, location, i32,
                                                    context, *path, mode)
                       .getDescriptor();
    }

    auto indexConstant = [&](int64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, i64,
                                       builder.getI64IntegerAttr(value));
    };
    int64_t associativeLow = 0;
    int64_t associativeHigh = 0;
    SmallVector<int64_t> parsedKeyEnums;
    if (associative) {
      unsigned keyWidth = *sim::getPackedWidth(associative.getKeyType());
      if (associative.getSignedKey()) {
        associativeLow =
            keyWidth >= 64 ? INT64_MIN : -(int64_t{1} << (keyWidth - 1));
        associativeHigh =
            keyWidth >= 64 ? INT64_MAX : (int64_t{1} << (keyWidth - 1)) - 1;
      } else {
        associativeHigh =
            keyWidth >= 64
                ? static_cast<int64_t>(UINT64_MAX)
                : static_cast<int64_t>((uint64_t{1} << keyWidth) - 1);
      }
      if (enumKeyValues) {
        for (Attribute attribute : enumKeyValues) {
          auto spelling = dyn_cast<StringAttr>(attribute);
          FailureOr<ParsedConstant> parsed =
              spelling ? parseSVInteger(spelling.getValue(), keyWidth,
                                        getSemanticLocation(actual))
                       : FailureOr<ParsedConstant>(failure());
          if (failed(parsed) || !parsed->unknown.isZero()) {
            emitError(getSemanticLocation(actual))
                << name << " has malformed enum index metadata";
            return failure();
          }
          int64_t value =
              associative.getSignedKey()
                  ? parsed->value.getSExtValue()
                  : static_cast<int64_t>(parsed->value.getZExtValue());
          if (!llvm::is_contained(parsedKeyEnums, value))
            parsedKeyEnums.push_back(value);
        }
        if (parsedKeyEnums.empty()) {
          emitError(getSemanticLocation(actual))
              << name << " enum index type has no values";
          return failure();
        }
        if (associative.getSignedKey()) {
          associativeLow = *llvm::min_element(parsedKeyEnums);
          associativeHigh = *llvm::max_element(parsedKeyEnums);
        } else {
          auto unsignedLess = [](int64_t lhs, int64_t rhs) {
            return static_cast<uint64_t>(lhs) < static_cast<uint64_t>(rhs);
          };
          associativeLow = *llvm::min_element(parsedKeyEnums, unsignedLess);
          associativeHigh = *llvm::max_element(parsedKeyEnums, unsignedLess);
        }
      }
    }
    Value low = indexConstant(array ? std::min(dimensions.front().getLeft(),
                                               dimensions.front().getRight())
                                    : associativeLow);
    Value high;
    bool hasExplicitStart =
        children.size() > startIndex &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(children[startIndex]);
    bool hasExplicitFinish =
        children.size() > finishIndex &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(children[finishIndex]);
    Value emptyDefault = constant(builder.getI1Type(), 0);
    if (array)
      high = indexConstant(std::max(dimensions.front().getLeft(),
                                    dimensions.front().getRight()));
    else if (!associative) {
      Value size =
          sim::SimContainerSizeOp::create(builder, location, i64, memory);
      high = arith::SubIOp::create(builder, location, size, indexConstant(1));
      if (!hasExplicitStart && !hasExplicitFinish)
        emptyDefault =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  size, indexConstant(0));
    } else
      high = indexConstant(associativeHigh);
    uint64_t rowSizeValue = 1;
    for (sim::UnpackedArrayType dimension :
         array ? ArrayRef<sim::UnpackedArrayType>(dimensions).drop_front()
               : ArrayRef<sim::UnpackedArrayType>{}) {
      uint64_t extent =
          static_cast<uint64_t>(
              std::max(dimension.getLeft(), dimension.getRight()) -
              std::min(dimension.getLeft(), dimension.getRight())) +
          1;
      if (extent != 0 &&
          rowSizeValue > static_cast<uint64_t>(INT64_MAX) / extent) {
        emitError(getSemanticLocation(actual))
            << name << " multidimensional row size exceeds 64 bits";
        return failure();
      }
      rowSizeValue *= extent;
    }
    Value rowSize = indexConstant(static_cast<int64_t>(rowSizeValue));
    auto addressArgument = [&](size_t index,
                               Value fallback) -> FailureOr<Value> {
      if (index >= children.size() ||
          isa<semantic::SVEmptyArgumentExpressionOp>(children[index]))
        return fallback;
      return lowerInteger(children[index], i64);
    };
    FailureOr<Value> start = addressArgument(startIndex, low);
    FailureOr<Value> finish = addressArgument(finishIndex, high);
    if (failed(start) || failed(finish))
      return failure();
    bool unsignedAddress = associative && !associative.getSignedKey();
    auto greaterThan =
        unsignedAddress ? arith::CmpIPredicate::ugt : arith::CmpIPredicate::sgt;
    auto lessEqual =
        unsignedAddress ? arith::CmpIPredicate::ule : arith::CmpIPredicate::sle;
    auto greaterEqual =
        unsignedAddress ? arith::CmpIPredicate::uge : arith::CmpIPredicate::sge;
    Value descending =
        arith::CmpIOp::create(builder, location, greaterThan, *start, *finish);
    auto emitMessage = [&](StringRef severity, StringRef detail) {
      Value standardError = constant(i32, static_cast<int32_t>(0x80000002u));
      Value item = sim::SimBytesConstantOp::create(
          builder, location,
          (Twine(severity) + ": " + name + ": " + detail).str());
      auto timeMultiplier = sim::get<sim::metadata::DelayScale>(function);
      StringAttr scope = getUnitDisplayScope();
      sim::SimDisplayOp::create(builder, location, context, standardError,
                                ValueRange{item}, true, sim::Radix::Decimal,
                                builder.getDenseI32ArrayAttr({0}), scope,
                                StringAttr{}, timeMultiplier, IntegerAttr{});
    };

    Block *header = addBlock();
    header->addArgument(i64, location);
    header->addArgument(builder.getI1Type(), location);
    header->addArgument(i64, location);
    header->addArgument(i64, location);
    header->addArgument(builder.getI1Type(), location);
    Block *classify = addBlock();
    Block *setAddress = addBlock();
    Block *acceptAddress = addBlock();
    Block *storeData = addBlock();
    Block *rejectData = addBlock();
    Block *extraData = addBlock();
    Block *acceptData = addBlock();
    Block *writeData = addBlock();
    Block *checkWordCount = addBlock();
    Block *warnWordCount = addBlock();
    Block *addressError = addBlock();
    Block *dataError = addBlock();
    Block *readFile = addBlock();
    Block *beginFile = !array && !associative ? addBlock() : nullptr;
    Block *openError = addBlock();
    Block *exit = addBlock();
    Block *done = addBlock();

    auto withinInclusiveRange = [&](Value value) -> Value {
      Value atOrBelowStart =
          arith::CmpIOp::create(builder, location, lessEqual, value, *start);
      Value atOrAboveStart =
          arith::CmpIOp::create(builder, location, greaterEqual, value, *start);
      Value atOrAboveFinish = arith::CmpIOp::create(
          builder, location, greaterEqual, value, *finish);
      Value atOrBelowFinish =
          arith::CmpIOp::create(builder, location, lessEqual, value, *finish);
      Value withinDescending = arith::AndIOp::create(
          builder, location, atOrBelowStart, atOrAboveFinish);
      Value withinAscending = arith::AndIOp::create(
          builder, location, atOrAboveStart, atOrBelowFinish);
      return arith::SelectOp::create(builder, location, descending,
                                     withinDescending, withinAscending);
    };
    auto withinMemory = [&](Value value) -> Value {
      Value withinLow =
          arith::CmpIOp::create(builder, location, greaterEqual, value, low);
      Value withinHigh =
          arith::CmpIOp::create(builder, location, lessEqual, value, high);
      return arith::AndIOp::create(builder, location, withinLow, withinHigh);
    };
    // IEEE 1800-2017 21.4 does not say what a failed open does. A zero
    // descriptor is what the open reports it with, and reading from one would
    // otherwise reach the runtime as a bare invalid-descriptor status that
    // names neither the file nor the task.
    Value opened =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              descriptor, constant(i32, 0));
    cf::CondBranchOp::create(builder, location, opened, readFile, ValueRange{},
                             openError, ValueRange{});
    setCurrent(readFile);
    // IEEE 1800-2023 4.7: the task has no time control and runs as one event,
    // so its word stores may publish their update events together. Every path
    // from here leaves through `exit`.
    sim::SimPublicationBatchBeginOp::create(builder, location, context);

    Value validBounds = arith::AndIOp::create(
        builder, location, withinMemory(*start), withinMemory(*finish));
    SmallVector<Value> initialState{*start, constant(builder.getI1Type(), 0),
                                    indexConstant(0), indexConstant(0),
                                    constant(builder.getI1Type(), 0)};
    if (!array && !associative) {
      validBounds =
          arith::OrIOp::create(builder, location, validBounds, emptyDefault);
      cf::CondBranchOp::create(builder, location, validBounds, beginFile,
                               ValueRange{}, addressError, ValueRange{});

      setCurrent(beginFile);
      cf::CondBranchOp::create(builder, location, emptyDefault, exit,
                               ValueRange{}, header, initialState);
    } else {
      cf::CondBranchOp::create(builder, location, validBounds, header,
                               initialState, addressError, ValueRange{});
    }

    setCurrent(header);
    Value address = header->getArgument(0);
    Value sawFileAddress = header->getArgument(1);
    Value wordCount = header->getArgument(2);
    Value subword = header->getArgument(3);
    Value rangeExhausted = header->getArgument(4);
    auto token = sim::SimFileReadMemTokenOp::create(
        builder, location,
        TypeRange{sim::LogicType::get(function.getContext(), *elementWidth),
                  i32, i64},
        context, descriptor,
        static_cast<sim::Radix>(name.ends_with("b") ? 2 : 16));
    Value eofKind = constant(i32, TALOS_RT_READMEM_EOF);
    Value isEof = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, token.getKind(), eofKind);
    cf::CondBranchOp::create(builder, location, isEof, checkWordCount,
                             ValueRange{}, classify, ValueRange{});

    setCurrent(classify);
    Value addressKind = constant(i32, TALOS_RT_READMEM_ADDRESS);
    Value isAddress =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              token.getKind(), addressKind);
    cf::CondBranchOp::create(builder, location, isAddress, setAddress,
                             ValueRange{}, storeData, ValueRange{});

    setCurrent(setAddress);
    Value fileAddress = token.getAddress();
    Value fileAddressFits = constant(builder.getI1Type(), 1);
    if (associative) {
      unsigned keyWidth = *sim::getPackedWidth(associative.getKeyType());
      if (keyWidth < 64) {
        Value keyMaximum =
            indexConstant(static_cast<int64_t>((uint64_t{1} << keyWidth) - 1));
        fileAddressFits =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                  fileAddress, keyMaximum);
        Type keyBits = IntegerType::get(function.getContext(), keyWidth);
        Value truncated =
            arith::TruncIOp::create(builder, location, keyBits, fileAddress);
        fileAddress = associative.getSignedKey()
                          ? Value(arith::ExtSIOp::create(builder, location, i64,
                                                         truncated))
                          : Value(arith::ExtUIOp::create(builder, location, i64,
                                                         truncated));
      }
    }
    Value validFileAddress = arith::AndIOp::create(
        builder, location, withinInclusiveRange(fileAddress),
        withinMemory(fileAddress));
    validFileAddress = arith::AndIOp::create(builder, location,
                                             validFileAddress, fileAddressFits);
    if (!parsedKeyEnums.empty()) {
      Value validEnumAddress = constant(builder.getI1Type(), 0);
      for (int64_t member : parsedKeyEnums) {
        Value equal =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  fileAddress, indexConstant(member));
        validEnumAddress =
            arith::OrIOp::create(builder, location, validEnumAddress, equal);
      }
      validFileAddress = arith::AndIOp::create(
          builder, location, validFileAddress, validEnumAddress);
    }
    cf::CondBranchOp::create(builder, location, validFileAddress, acceptAddress,
                             ValueRange{}, addressError, ValueRange{});

    setCurrent(acceptAddress);
    cf::BranchOp::create(
        builder, location, header,
        ValueRange{fileAddress, constant(builder.getI1Type(), 1), wordCount,
                   indexConstant(0), constant(builder.getI1Type(), 0)});

    setCurrent(storeData);
    Value validDataAddress =
        arith::AndIOp::create(builder, location, withinInclusiveRange(address),
                              withinMemory(address));
    Value hasCapacity = arith::XOrIOp::create(builder, location, rangeExhausted,
                                              constant(builder.getI1Type(), 1));
    validDataAddress =
        arith::AndIOp::create(builder, location, validDataAddress, hasCapacity);
    if (!parsedKeyEnums.empty()) {
      Value validEnumAddress = constant(builder.getI1Type(), 0);
      for (int64_t member : parsedKeyEnums) {
        Value equal =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  address, indexConstant(member));
        validEnumAddress =
            arith::OrIOp::create(builder, location, validEnumAddress, equal);
      }
      validDataAddress = arith::AndIOp::create(
          builder, location, validDataAddress, validEnumAddress);
    }
    cf::CondBranchOp::create(builder, location, validDataAddress, acceptData,
                             ValueRange{}, rejectData, ValueRange{});

    setCurrent(rejectData);
    cf::CondBranchOp::create(builder, location, rangeExhausted, extraData,
                             ValueRange{}, checkWordCount, ValueRange{});

    setCurrent(extraData);
    Value suppressExtraWarning = sawFileAddress;
    cf::CondBranchOp::create(builder, location, suppressExtraWarning, exit,
                             ValueRange{}, warnWordCount, ValueRange{});

    setCurrent(acceptData);
    Value validEnumData = constant(builder.getI1Type(), 1);
    if (!parsedElementEnums.empty()) {
      validEnumData = constant(builder.getI1Type(), 0);
      Type tokenType = token.getData().getType();
      Type planeType = IntegerType::get(function.getContext(), *elementWidth);
      for (const ParsedConstant &member : parsedElementEnums) {
        Value memberValue = sim::SimLogicConstantOp::create(
            builder, location, tokenType,
            builder.getIntegerAttr(planeType, member.value),
            builder.getIntegerAttr(planeType, member.unknown));
        FailureOr<Value> equal =
            conditionalEqual(token.getData(), memberValue, tokenType, location,
                             /*caseEquality=*/true);
        if (failed(equal))
          return failure();
        validEnumData =
            arith::OrIOp::create(builder, location, validEnumData, *equal);
      }
    }
    cf::CondBranchOp::create(builder, location, validEnumData, writeData,
                             ValueRange{}, dataError, ValueRange{});

    setCurrent(writeData);
    Type scalarType = sim::getPackedScalarType(elementType);
    FailureOr<Value> scalar =
        convert(token.getData(), scalarType, false, location);
    if (failed(scalar))
      return failure();
    Value element = *scalar;
    if (scalarType != elementType)
      element = sim::SimPackedUnflattenOp::create(builder, location,
                                                  elementType, element);
    if (array) {
      Value elementReference = memory;
      size_t firstDimension = 0;
      if (!sliceReferences.empty()) {
        elementReference = sliceReferences.front();
        int64_t sliceLeft = dimensions.front().getLeft();
        int64_t sliceStep = sliceLeft <= dimensions.front().getRight() ? 1 : -1;
        for (auto [ordinal, reference] : llvm::enumerate(sliceReferences)) {
          Value sliceIndex = indexConstant(
              sliceLeft + sliceStep * static_cast<int64_t>(ordinal));
          Value matches = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, address, sliceIndex);
          elementReference = arith::SelectOp::create(
              builder, location, matches, reference, elementReference);
        }
        firstDimension = 1;
      }
      uint64_t stride = rowSizeValue;
      for (auto [position, dimension] : llvm::enumerate(dimensions)) {
        if (position < firstDimension)
          continue;
        Value index = address;
        if (position != 0) {
          uint64_t extent =
              static_cast<uint64_t>(
                  std::max(dimension.getLeft(), dimension.getRight()) -
                  std::min(dimension.getLeft(), dimension.getRight())) +
              1;
          stride /= extent;
          Value ordinal = subword;
          if (stride != 1)
            ordinal = arith::DivUIOp::create(
                builder, location, ordinal,
                indexConstant(static_cast<int64_t>(stride)));
          ordinal = arith::RemUIOp::create(
              builder, location, ordinal,
              indexConstant(static_cast<int64_t>(extent)));
          index = arith::AddIOp::create(
              builder, location,
              indexConstant(
                  std::min(dimension.getLeft(), dimension.getRight())),
              ordinal);
        }
        Type selectedType = dimension.getElementType();
        elementReference = sim::SimRefArrayElementOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), selectedType),
            elementReference, index);
      }
      if (failed(storeReference(elementReference, element, location)))
        return failure();
    } else if (!associative) {
      sim::SimContainerWriteOp::create(builder, location, memory, address,
                                       element);
    } else {
      FailureOr<Value> key = convert(address, associative.getKeyType(), false,
                                     location, associative.getSignedKey());
      if (failed(key))
        return failure();
      sim::SimAssocWriteOp::create(builder, location, memory, *key, element);
    }
    Value step = arith::SelectOp::create(builder, location, descending,
                                         indexConstant(-1), indexConstant(1));
    Value incrementedSubword =
        arith::AddIOp::create(builder, location, subword, indexConstant(1));
    Value rowComplete =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              incrementedSubword, rowSize);
    Value steppedAddress =
        arith::AddIOp::create(builder, location, address, step);
    Value nextAddress = arith::SelectOp::create(builder, location, rowComplete,
                                                steppedAddress, address);
    Value nextSubword = arith::SelectOp::create(
        builder, location, rowComplete, indexConstant(0), incrementedSubword);
    Value atFinish = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, address, *finish);
    Value nextRangeExhausted =
        arith::AndIOp::create(builder, location, rowComplete, atFinish);
    Value nextWordCount =
        arith::AddIOp::create(builder, location, wordCount, indexConstant(1));
    cf::BranchOp::create(builder, location, header,
                         ValueRange{nextAddress, sawFileAddress, nextWordCount,
                                    nextSubword, nextRangeExhausted});

    setCurrent(checkWordCount);
    Value difference =
        arith::SubIOp::create(builder, location, *finish, *start);
    Value negativeDifference =
        arith::SubIOp::create(builder, location, indexConstant(0), difference);
    Value absoluteDifference = arith::SelectOp::create(
        builder, location, descending, negativeDifference, difference);
    Value expectedWords = arith::AddIOp::create(
        builder, location, absoluteDifference, indexConstant(1));
    expectedWords =
        arith::MulIOp::create(builder, location, expectedWords, rowSize);
    Value countMatches = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, wordCount, expectedWords);
    Value suppressWarning =
        arith::OrIOp::create(builder, location, sawFileAddress, countMatches);
    cf::CondBranchOp::create(builder, location, suppressWarning, exit,
                             ValueRange{}, warnWordCount, ValueRange{});

    setCurrent(warnWordCount);
    emitMessage("WARNING", "data word count does not match address range");
    cf::BranchOp::create(builder, location, exit);

    setCurrent(addressError);
    emitMessage("ERROR", "address is outside the selected memory range");
    cf::BranchOp::create(builder, location, exit);

    setCurrent(dataError);
    emitMessage("ERROR", "data value is outside the enumerated type");
    cf::BranchOp::create(builder, location, exit);

    setCurrent(openError);
    // The memory keeps the value it already had; only the report and the
    // unsuccessful final status mark that the read did not happen.
    std::string detail = "cannot open the memory file";
    if (auto literal = getStringLiteral(children[0])) {
      detail += " ";
      // emitMessage's text is read as a display format, so a path that spells
      // a percent has to carry it through as one.
      for (char character : literal.getConstantValue()) {
        detail.push_back(character);
        if (character == '%')
          detail.push_back('%');
      }
    }
    emitMessage("ERROR", detail);
    sim::SimErrorOp::create(builder, location, context);
    cf::BranchOp::create(builder, location, done);

    setCurrent(exit);
    sim::SimPublicationBatchEndOp::create(builder, location, context);
    sim::SimFileCloseOp::create(builder, location, context, descriptor);
    cf::BranchOp::create(builder, location, done);

    setCurrent(done);
    return dummyTaskResult();
  }

  if (name == "$fopen") {
    if (children.size() != 1 && children.size() != 2) {
      emitError(location) << "$fopen requires one or two arguments";
      return failure();
    }
    Value descriptor;
    bool literalPath = static_cast<bool>(getStringLiteral(children[0]));
    bool literalMode = children.size() == 2 &&
                       static_cast<bool>(getStringLiteral(children[1]));
    if (literalPath && (children.size() == 1 || literalMode)) {
      FailureOr<Value> path = lowerBytes(children[0]);
      if (failed(path))
        return failure();
      if (children.size() == 1)
        descriptor = sim::SimFileOpenMCDOp::create(builder, location, i32,
                                                   context, *path)
                         .getDescriptor();
      else {
        FailureOr<Value> mode = lowerBytes(children[1]);
        if (failed(mode))
          return failure();
        descriptor = sim::SimFileOpenOp::create(builder, location, i32, context,
                                                *path, *mode)
                         .getDescriptor();
      }
    } else {
      FailureOr<Value> pathValue = lowerExpression(children[0]);
      if (failed(pathValue))
        return failure();
      Type stringType = sim::StringType::get(function.getContext());
      FailureOr<Value> path =
          convert(*pathValue, stringType, isSignedNode(children[0]), location);
      if (failed(path))
        return failure();
      if (children.size() == 1)
        descriptor = sim::SimFileOpenStringMCDOp::create(builder, location, i32,
                                                         context, *path)
                         .getDescriptor();
      else {
        FailureOr<Value> modeValue = lowerExpression(children[1]);
        if (failed(modeValue))
          return failure();
        FailureOr<Value> mode = convert(*modeValue, stringType,
                                        isSignedNode(children[1]), location);
        if (failed(mode))
          return failure();
        descriptor = sim::SimFileOpenStringOp::create(builder, location, i32,
                                                      context, *path, *mode)
                         .getDescriptor();
      }
    }
    return convertResult(descriptor);
  }

  auto oneDescriptor = [&]() -> FailureOr<Value> {
    if (children.size() != 1) {
      emitError(location) << name << " requires one descriptor argument";
      return failure();
    }
    return lowerInteger(children.front(), i32);
  };
  // IEEE 1800-2023 D.5: a key file records the text typed in interactive
  // mode, which a compiled simulation never enters, so it only ever stays
  // empty. $key(file) "causes the old key file to be closed, a new file to be
  // created"; $nokey and $key without a name only disable or reenable output
  // to a file that nothing writes to.
  if (name == "$nokey" || name == "$key") {
    if (children.empty())
      return dummyTaskResult();
    Type stringType = sim::StringType::get(function.getContext());
    FailureOr<Value> value = lowerExpression(children.front());
    FailureOr<Value> path =
        succeeded(value) ? convert(*value, stringType,
                                   isSignedNode(children.front()), location)
                         : FailureOr<Value>(failure());
    if (failed(path))
      return failure();
    Value modeBits = arith::ConstantOp::create(
        builder, location, builder.getI8Type(), builder.getI8IntegerAttr('w'));
    Value mode = sim::SimStringFromPackedOp::create(builder, location,
                                                    stringType, modeBits);
    Value descriptor = sim::SimFileOpenStringOp::create(
                           builder, location, i32, context, *path, mode)
                           .getDescriptor();
    Value opened =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              descriptor, constant(i32, 0));
    Block *closeBlock = addBlock();
    Block *done = addBlock();
    cf::CondBranchOp::create(builder, location, opened, closeBlock,
                             ValueRange{}, done, ValueRange{});
    setCurrent(closeBlock);
    sim::SimFileCloseOp::create(builder, location, context, descriptor);
    cf::BranchOp::create(builder, location, done);
    setCurrent(done);
    return dummyTaskResult();
  }

  if (name == "$fclose" || name == "$feof" || name == "$ftell" ||
      name == "$rewind" || name == "$fgetc") {
    FailureOr<Value> descriptor = oneDescriptor();
    if (failed(descriptor))
      return failure();
    Value result;
    if (name == "$fclose") {
      sim::SimFileCloseOp::create(builder, location, context, *descriptor);
      return dummyTaskResult();
    } else if (name == "$feof")
      result = sim::SimFileEofOp::create(builder, location, i32, context,
                                         *descriptor);
    else if (name == "$ftell")
      result = sim::SimFileTellOp::create(builder, location, i64, context,
                                          *descriptor);
    else if (name == "$rewind")
      result = sim::SimFileRewindOp::create(builder, location, i32, context,
                                            *descriptor);
    else
      result = sim::SimFileGetcOp::create(builder, location, i32, context,
                                          *descriptor);
    return convertResult(result);
  }

  if (name == "$fflush") {
    if (children.size() > 1) {
      emitError(location) << "$fflush accepts zero or one argument";
      return failure();
    }
    Value descriptor = constant(i32, 0);
    if (!children.empty()) {
      FailureOr<Value> lowered = lowerInteger(children.front(), i32);
      if (failed(lowered))
        return failure();
      descriptor = *lowered;
    }
    sim::SimFileFlushOp::create(builder, location, context, descriptor);
    return dummyTaskResult();
  }

  if (name == "$ungetc") {
    if (children.size() != 2) {
      emitError(location) << "$ungetc requires a byte and descriptor";
      return failure();
    }
    FailureOr<Value> byte = lowerInteger(children[0], i32);
    FailureOr<Value> descriptor = lowerInteger(children[1], i32);
    if (failed(byte) || failed(descriptor))
      return failure();
    Value result = sim::SimFileUngetcOp::create(builder, location, i32, context,
                                                *byte, *descriptor);
    return convertResult(result);
  }

  if (name == "$fseek") {
    if (children.size() != 3) {
      emitError(location) << "$fseek requires descriptor, offset, and origin";
      return failure();
    }
    FailureOr<Value> descriptor = lowerInteger(children[0], i32);
    FailureOr<Value> offset = lowerInteger(children[1], i64);
    FailureOr<Value> origin = lowerInteger(children[2], i32);
    if (failed(descriptor) || failed(offset) || failed(origin))
      return failure();
    Value result = sim::SimFileSeekOp::create(builder, location, i32, context,
                                              *descriptor, *offset, *origin);
    return convertResult(result);
  }

  if (name == "$timeformat") {
    // IEEE 1800 20.4.2 gives every argument a default, and calling with none
    // restores them all.
    if (children.size() > 4) {
      emitError(location) << "$timeformat accepts at most four arguments";
      return failure();
    }
    auto argument = [&](size_t index, int64_t fallback) -> FailureOr<Value> {
      if (index >= children.size() ||
          isa<semantic::SVEmptyArgumentExpressionOp>(children[index]))
        return constant(i32, fallback);
      return lowerInteger(children[index], i32);
    };
    FailureOr<Value> units = argument(0, -9);
    FailureOr<Value> fractionDigits = argument(1, 0);
    FailureOr<Value> width = argument(3, 20);
    if (failed(units) || failed(fractionDigits) || failed(width))
      return failure();
    Value suffix;
    if (children.size() > 2 &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(children[2])) {
      FailureOr<Value> lowered = lowerBytes(children[2]);
      if (failed(lowered))
        return failure();
      suffix = *lowered;
    } else {
      suffix = sim::SimBytesConstantOp::create(builder, location, "");
    }
    sim::SimTimeFormatOp::create(builder, location, context, *units,
                                 *fractionDigits, suffix, *width);
    return dummyTaskResult();
  }

  if (name == "$ferror") {
    if (children.size() != 2) {
      emitError(location) << "$ferror requires a descriptor and a string "
                             "destination";
      return failure();
    }
    FailureOr<Value> descriptor = lowerInteger(children[0], i32);
    if (failed(descriptor))
      return failure();
    Operation *actual = children[1];
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(actual)) {
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() == 2 &&
          isa<semantic::SVEmptyArgumentExpressionOp>(outputChildren[1]))
        actual = outputChildren.front();
    }
    FailureOr<Value> destination = lowerWriteTarget(actual);
    if (failed(destination))
      return failure();
    // IEEE 1800-2017 21.3.7: the description is written into `str`, which
    // should be a packed array of at least 640 bits or a string type. A packed
    // destination takes the same bytes the string type would, through the
    // string-to-packed conversion of 5.9.
    auto reference = dyn_cast<sim::RefType>((*destination).getType());
    Type destinationType = reference ? reference.getElementType() : Type{};
    bool stringDestination =
        destinationType && isa<sim::StringType>(destinationType);
    bool packedDestination = destinationType && !stringDestination &&
                             sim::getPackedScalarType(destinationType);
    if (!stringDestination && !packedDestination) {
      emitError(getSemanticLocation(actual))
          << "$ferror destination must be a string or packed variable";
      return failure();
    }
    auto query = sim::SimFileErrorStringOp::create(
        builder, location,
        TypeRange{sim::StringType::get(function.getContext()), i32}, context,
        *descriptor);
    Value message = query.getMessage();
    if (packedDestination) {
      FailureOr<Value> converted =
          convert(message, destinationType, false, location);
      if (failed(converted))
        return failure();
      message = *converted;
    }
    sim::SimRefStoreOp::create(builder, location, message, *destination);
    return convertResult(query.getCode());
  }

  if (name == "$fgets" || name == "$fread") {
    bool validArity = name == "$fgets"
                          ? children.size() == 2
                          : children.size() >= 2 && children.size() <= 4;
    if (!validArity) {
      emitError(location) << name
                          << (name == "$fgets"
                                  ? " requires a destination and descriptor"
                                  : " requires two to four arguments");
      return failure();
    }
    Operation *actual = children[0];
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(actual)) {
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() == 2 &&
          isa<semantic::SVEmptyArgumentExpressionOp>(outputChildren[1]))
        actual = outputChildren.front();
    }
    FailureOr<Value> destination = lowerWriteTarget(actual);
    FailureOr<Value> descriptor = lowerInteger(children[1], i32);
    if (failed(destination) || failed(descriptor))
      return failure();
    Type destinationType = getReferenceElementType(*destination);
    if (!destinationType) {
      emitError(getSemanticLocation(actual))
          << name << " destination must be a variable";
      return failure();
    }
    if (name == "$fgets" && isa<sim::StringType>(destinationType)) {
      auto read = sim::SimFileGetlineStringOp::create(
          builder, location,
          TypeRange{sim::StringType::get(function.getContext()), i32}, context,
          *descriptor);
      if (failed(storeReference(*destination, read.getData(), location)))
        return failure();
      return convertResult(read.getCount());
    }
    auto mergeReadData = [&](Value oldValue, Value readData, Value readCount,
                             Type valueType,
                             unsigned width) -> FailureOr<Value> {
      FailureOr<Value> oldScalar = toPackedScalar(oldValue, location);
      if (failed(oldScalar))
        return failure();
      FailureOr<Value> readScalar =
          convert(readData, (*oldScalar).getType(), false, location);
      if (failed(readScalar))
        return failure();

      // file.read_packed aligns the bytes it obtained to the most significant
      // storage byte. Extract that populated suffix and insert it at the same
      // position in the old value. A zero-byte read produces an out-of-range
      // insertion and therefore leaves every old bit alone.
      uint64_t capacity = (static_cast<uint64_t>(width) + 7) / 8;
      Value count64 = arith::ExtUIOp::create(builder, location, i64, readCount);
      Value unreadBytes = arith::SubIOp::create(
          builder, location, constant(i64, static_cast<int64_t>(capacity)),
          count64);
      Value lowBit = arith::MulIOp::create(builder, location, unreadBytes,
                                           constant(i64, 8));
      Value replacement;
      Value merged;
      if (isa<sim::LogicType>((*oldScalar).getType())) {
        replacement = sim::SimLogicDynExtractOp::create(
            builder, location, (*oldScalar).getType(), *readScalar, lowBit);
        merged = sim::SimLogicDynInsertOp::create(
            builder, location, (*oldScalar).getType(), *oldScalar, replacement,
            lowBit);
      } else {
        replacement = sim::SimBitsDynExtractOp::create(
            builder, location, (*oldScalar).getType(), *readScalar, lowBit);
        merged = sim::SimBitsDynInsertOp::create(
            builder, location, (*oldScalar).getType(), *oldScalar, replacement,
            lowBit);
      }
      return convert(merged, valueType, false, location);
    };

    if (name == "$fread") {
      auto dynamicArray = dyn_cast<sim::DynamicArrayType>(destinationType);
      auto queue = dyn_cast<sim::QueueType>(destinationType);
      if (dynamicArray || queue) {
        Type elementType = dynamicArray ? dynamicArray.getElementType()
                                        : queue.getElementType();
        std::optional<unsigned> elementWidth = sim::getPackedWidth(elementType);
        if (!elementWidth || *elementWidth == 0) {
          emitError(getSemanticLocation(actual))
              << "$fread memory elements must be packed values";
          return failure();
        }

        FailureOr<Value> loaded = loadReference(*destination, location);
        if (failed(loaded))
          return failure();
        Value memory = cloneSequentialValue(*loaded, location);
        // Publish the detached value before mutating its existing elements.
        // This is the same value-semantics boundary used by $readmem*: aliases
        // retain their old container, and no per-element clone is required.
        if (isa<sim::RefType>((*destination).getType()))
          sim::SimRefStoreOp::create(builder, location, memory, *destination);
        else if (isa<sim::ManagedRefType>((*destination).getType()))
          sim::SimManagedStoreOp::create(builder, location, memory,
                                         *destination);
        else if (isa<sim::ArgumentRefType>((*destination).getType()))
          sim::SimArgumentRefStoreOp::create(builder, location, memory,
                                             *destination);
        else if (isa<sim::ReferencePathType>((*destination).getType())) {
          FailureOr<Value> argument =
              toArgumentReference(*destination, destinationType, location);
          if (failed(argument))
            return failure();
          sim::SimArgumentRefStoreOp::create(builder, location, memory,
                                             *argument);
        } else {
          emitError(getSemanticLocation(actual))
              << "$fread variable-size memory must be directly writable";
          return failure();
        }

        Value size =
            sim::SimContainerSizeOp::create(builder, location, i64, memory);
        auto optionalInteger = [&](size_t index,
                                   Value fallback) -> FailureOr<Value> {
          if (index >= children.size() ||
              isa<semantic::SVEmptyArgumentExpressionOp>(children[index]))
            return fallback;
          return lowerInteger(children[index], i64);
        };
        FailureOr<Value> start = optionalInteger(2, constant(i64, 0));
        FailureOr<Value> count = optionalInteger(3, size);
        if (failed(start) || failed(count))
          return failure();

        Block *header = addBlock();
        header->addArgument(i64, location);
        header->addArgument(i64, location);
        header->addArgument(i64, location);
        Block *readElement = addBlock();
        Block *storeElement = addBlock();
        Block *continueRead = addBlock();
        Block *done = addBlock();
        done->addArgument(i64, location);

        cf::BranchOp::create(builder, location, header,
                             ValueRange{*start, *count, constant(i64, 0)});

        setCurrent(header);
        Value index = header->getArgument(0);
        Value remaining = header->getArgument(1);
        Value total = header->getArgument(2);
        Value withinLow =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sge,
                                  index, constant(i64, 0));
        Value withinHigh = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::slt, index, size);
        Value within =
            arith::AndIOp::create(builder, location, withinLow, withinHigh);
        Value hasRemaining =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sgt,
                                  remaining, constant(i64, 0));
        Value shouldRead =
            arith::AndIOp::create(builder, location, within, hasRemaining);
        cf::CondBranchOp::create(builder, location, shouldRead, readElement,
                                 ValueRange{}, done, ValueRange{total});

        setCurrent(readElement);
        IntegerType packedType = builder.getIntegerType(*elementWidth);
        auto read = sim::SimFileReadPackedOp::create(builder, location,
                                                     TypeRange{packedType, i32},
                                                     context, *descriptor);
        Value count64 =
            arith::ExtUIOp::create(builder, location, i64, read.getCount());
        Value readAny =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  read.getCount(), constant(i32, 0));
        cf::CondBranchOp::create(builder, location, readAny, storeElement,
                                 ValueRange{}, done, ValueRange{total});

        setCurrent(storeElement);
        Value oldElement = sim::SimContainerReadOp::create(
            builder, location, elementType, memory, index);
        FailureOr<Value> converted =
            mergeReadData(oldElement, read.getData(), read.getCount(),
                          elementType, *elementWidth);
        if (failed(converted))
          return failure();
        sim::SimContainerWriteOp::create(builder, location, memory, index,
                                         *converted);
        Value nextTotal =
            arith::AddIOp::create(builder, location, total, count64);
        uint64_t elementBytes = (static_cast<uint64_t>(*elementWidth) + 7) / 8;
        Value complete = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, count64,
            constant(i64, static_cast<int64_t>(elementBytes)));
        cf::CondBranchOp::create(builder, location, complete, continueRead,
                                 ValueRange{}, done, ValueRange{nextTotal});

        setCurrent(continueRead);
        Value nextIndex =
            arith::AddIOp::create(builder, location, index, constant(i64, 1));
        Value nextRemaining = arith::SubIOp::create(
            builder, location, remaining, constant(i64, 1));
        cf::BranchOp::create(builder, location, header,
                             ValueRange{nextIndex, nextRemaining, nextTotal});

        setCurrent(done);
        Value result = arith::TruncIOp::create(builder, location, i32,
                                               done->getArgument(0));
        return convertResult(result);
      }
      if (auto memory = dyn_cast<sim::UnpackedArrayType>(destinationType)) {
        Type elementType = memory.getElementType();
        std::optional<unsigned> elementWidth = sim::getPackedWidth(elementType);
        if (!elementWidth || *elementWidth == 0 ||
            isa<sim::UnpackedArrayType>(elementType)) {
          emitError(getSemanticLocation(actual))
              << "$fread memory elements must be packed values";
          return failure();
        }

        uint64_t left = static_cast<uint64_t>(memory.getLeft());
        uint64_t right = static_cast<uint64_t>(memory.getRight());
        uint64_t distance =
            memory.getLeft() >= memory.getRight() ? left - right : right - left;
        if (distance == std::numeric_limits<uint64_t>::max() ||
            distance + 1 >
                static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
          emitError(getSemanticLocation(actual))
              << "$fread memory range is too large";
          return failure();
        }
        int64_t extent = static_cast<int64_t>(distance + 1);
        auto optionalInteger = [&](size_t index,
                                   int64_t fallback) -> FailureOr<Value> {
          if (index >= children.size() ||
              isa<semantic::SVEmptyArgumentExpressionOp>(children[index]))
            return constant(i64, fallback);
          return lowerInteger(children[index], i64);
        };
        // The memory form advances from the lowest numeric address, not from
        // the declaration's left bound when the range is descending.
        FailureOr<Value> start =
            optionalInteger(2, std::min(memory.getLeft(), memory.getRight()));
        FailureOr<Value> count = optionalInteger(3, extent);
        if (failed(start) || failed(count))
          return failure();

        Block *header = addBlock();
        header->addArgument(i64, location);
        header->addArgument(i64, location);
        header->addArgument(i64, location);
        Block *readElement = addBlock();
        Block *storeElement = addBlock();
        Block *continueRead = addBlock();
        Block *done = addBlock();
        done->addArgument(i64, location);

        cf::BranchOp::create(builder, location, header,
                             ValueRange{*start, *count, constant(i64, 0)});

        setCurrent(header);
        Value index = header->getArgument(0);
        Value remaining = header->getArgument(1);
        Value total = header->getArgument(2);
        Value withinLow = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sge, index,
            constant(i64, std::min(memory.getLeft(), memory.getRight())));
        Value withinHigh = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, index,
            constant(i64, std::max(memory.getLeft(), memory.getRight())));
        Value within =
            arith::AndIOp::create(builder, location, withinLow, withinHigh);
        Value hasRemaining =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sgt,
                                  remaining, constant(i64, 0));
        Value shouldRead =
            arith::AndIOp::create(builder, location, within, hasRemaining);
        cf::CondBranchOp::create(builder, location, shouldRead, readElement,
                                 ValueRange{}, done, ValueRange{total});

        setCurrent(readElement);
        IntegerType packedType = builder.getIntegerType(*elementWidth);
        auto read = sim::SimFileReadPackedOp::create(builder, location,
                                                     TypeRange{packedType, i32},
                                                     context, *descriptor);
        Value count64 =
            arith::ExtUIOp::create(builder, location, i64, read.getCount());
        Value readAny =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  read.getCount(), constant(i32, 0));
        cf::CondBranchOp::create(builder, location, readAny, storeElement,
                                 ValueRange{}, done, ValueRange{total});

        setCurrent(storeElement);
        Value elementReference = sim::SimRefArrayElementOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), elementType), *destination,
            index);
        Value oldElement = sim::SimRefLoadOp::create(
            builder, location, elementType, elementReference);
        FailureOr<Value> converted =
            mergeReadData(oldElement, read.getData(), read.getCount(),
                          elementType, *elementWidth);
        if (failed(converted))
          return failure();
        sim::SimRefStoreOp::create(builder, location, *converted,
                                   elementReference);
        Value nextTotal =
            arith::AddIOp::create(builder, location, total, count64);
        uint64_t elementBytes = (static_cast<uint64_t>(*elementWidth) + 7) / 8;
        Value complete = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, count64,
            constant(i64, static_cast<int64_t>(elementBytes)));
        cf::CondBranchOp::create(builder, location, complete, continueRead,
                                 ValueRange{}, done, ValueRange{nextTotal});

        setCurrent(continueRead);
        Value step = constant(i64, 1);
        Value nextIndex = arith::AddIOp::create(builder, location, index, step);
        Value nextRemaining = arith::SubIOp::create(
            builder, location, remaining, constant(i64, 1));
        cf::BranchOp::create(builder, location, header,
                             ValueRange{nextIndex, nextRemaining, nextTotal});

        setCurrent(done);
        Value result = arith::TruncIOp::create(builder, location, i32,
                                               done->getArgument(0));
        return convertResult(result);
      }
      // IEEE 1800-2023 21.3.4.4 ignores start and count when $fread loads an
      // integral variable.
    }
    std::optional<unsigned> width = sim::getPackedWidth(destinationType);
    if (!width) {
      emitError(getSemanticLocation(actual))
          << name << " destination must be a packed integral variable";
      return failure();
    }
    IntegerType packedType = builder.getIntegerType(*width);
    Value data;
    Value count;
    if (name == "$fgets") {
      auto read = sim::SimFileGetlineOp::create(
          builder, location, TypeRange{packedType, i32}, context, *descriptor);
      data = read.getData();
      count = read.getCount();
    } else {
      auto read = sim::SimFileReadPackedOp::create(
          builder, location, TypeRange{packedType, i32}, context, *descriptor);
      data = read.getData();
      count = read.getCount();
    }
    FailureOr<Value> converted;
    if (name == "$fread") {
      FailureOr<Value> oldValue = loadReference(*destination, location);
      if (failed(oldValue))
        return failure();
      converted =
          mergeReadData(*oldValue, data, count, destinationType, *width);
    } else {
      converted = convert(data, destinationType, false, location);
    }
    if (failed(converted))
      return failure();
    if (failed(storeReference(*destination, *converted, location)))
      return failure();
    return convertResult(count);
  }

  op.emitOpError("is not a supported file system call");
  return failure();
}

} // namespace talos::simlowering
