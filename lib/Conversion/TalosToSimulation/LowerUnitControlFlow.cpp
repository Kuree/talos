#include "talos/Dialect/Schedule/ScheduleFields.h"
//===- LowerUnitControlFlow.cpp - Lower loops, blocks, and forks -------===//

#include "LowerUnit.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <functional>
#include <limits>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

OutlineBindings::OutlineBindings(sim::SimFuncOp parent, Value receiver) {
  auto bindings = sim::get<sim::metadata::Bindings>(parent);
  if (bindings && receiver)
    for (Attribute binding : bindings) {
      auto arg = dyn_cast<sim::ArgumentBindingAttr>(binding);
      if (arg && arg.getArgument() < parent.getNumArguments() &&
          parent.getArgument(arg.getArgument()) == receiver)
        thisPaths.insert(arg.getPath().getValue());
    }
}

void OutlineBindings::collect(Operation *node) {
  auto add = [&](StringRef path) {
    if (path.empty())
      return;
    paths.insert(path);
    usesThis |= thisPaths.contains(path);
  };
  // Include direct uses even if the observer takes only the resulting
  // index, e.g. a sequence endpoint (9.4.4) or an explicit this (8.11).
  if (auto leaf = sim::get<sim::metadata::InterconnectLeafPath>(node))
    add(leaf.getValue());
  else if (node->hasAttr(clockingVariableAttrName)) {
    auto clocking = getClockingVariablePaths(node);
    for (StringAttr path : {clocking.source, clocking.event, clocking.rawEvent})
      if (path)
        add(path.getValue());
    add(clocking.sample);
  } else if (isa<semantic::SVCycleDelayControlOp>(node) ||
             node->hasAttr(clockingBlockEventAttrName)) {
    if (auto path = node->getAttrOfType<StringAttr>(clockingEventPathAttrName))
      add(path.getValue());
  } else if (auto reference = getBindingReference(node)) {
    add(reference->path);
  }
  if (isa<semantic::SVNamedValueExpressionOp>(node))
    usesThis |= sim::has<sim::metadata::ClassField>(node);
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
      call && sim::has<sim::metadata::ClassInstance>(call)) {
    auto formals = sim::get<sim::metadata::CalleeFormals>(call);
    usesThis |= sim::has<sim::metadata::ClassSuper>(call) ||
                (formals && getChildren(call).size() == formals.size());
  }
  forEachCalleeCapture(node, add);
  if (auto captures = sim::get<sim::metadata::ObserverCaptures>(node))
    for (auto capture : captures.getAsRange<StringAttr>())
      add(capture.getValue());
}

LogicalResult UnitLowering::lowerWhile(Operation *op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (while loop arity)";
    return failure();
  }
  Block *conditionBlock = addBlock();
  Block *bodyBlock = addBlock();
  Block *exitBlock = addBlock();
  auto openHeader = openLoopHeader(conditionBlock);
  emitBranch(conditionBlock);
  setCurrent(conditionBlock);
  emitVPICheckpoint(op);
  FailureOr<Value> conditionValue = lowerExpression(children[0]);
  if (failed(conditionValue))
    return failure();
  FailureOr<Value> condition = truthValue(*conditionValue, location);
  if (failed(condition))
    return failure();
  cf::CondBranchOp::create(builder, location, *condition, bodyBlock,
                           ValueRange{}, exitBlock, ValueRange{});
  loopTargets.push_back({exitBlock,
                         conditionBlock,
                         {},
                         controlScopes.size(),
                         vpiFrameScopes.size()});
  setCurrent(bodyBlock);
  if (failed(lowerStatement(children[1])))
    return failure();
  emitBranch(conditionBlock);
  loopTargets.pop_back();
  setCurrent(exitBlock);
  return success();
}

LogicalResult UnitLowering::lowerDoWhile(Operation *op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  // The semantic inventory is condition followed by body, even though the
  // body appears first in source.
  if (children.size() != 2) {
    unsupported(op) << " (do-while loop arity)";
    return failure();
  }
  Block *bodyBlock = addBlock();
  Block *conditionBlock = addBlock();
  Block *exitBlock = addBlock();
  auto openHeader = openLoopHeader(bodyBlock);
  emitBranch(bodyBlock);

  loopTargets.push_back({exitBlock,
                         conditionBlock,
                         {},
                         controlScopes.size(),
                         vpiFrameScopes.size()});
  setCurrent(bodyBlock);
  if (failed(lowerStatement(children[1])))
    return failure();
  emitBranch(conditionBlock);

  setCurrent(conditionBlock);
  emitVPICheckpoint(op);
  FailureOr<Value> conditionValue = lowerExpression(children[0]);
  if (failed(conditionValue))
    return failure();
  FailureOr<Value> condition = truthValue(*conditionValue, location);
  if (failed(condition))
    return failure();
  cf::CondBranchOp::create(builder, location, *condition, bodyBlock,
                           ValueRange{}, exitBlock, ValueRange{});
  loopTargets.pop_back();
  setCurrent(exitBlock);
  return success();
}

LogicalResult UnitLowering::lowerFor(semantic::SVForLoopStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  uint64_t initializerCount = op.getInitializerCount();
  uint64_t stepCount = op.getStepCount();
  size_t conditionCount = op.getHasCondition() ? 1 : 0;
  if (initializerCount > children.size() ||
      conditionCount > children.size() - initializerCount ||
      stepCount > children.size() - initializerCount - conditionCount ||
      children.size() - initializerCount - conditionCount - stepCount != 1) {
    op.emitError("malformed for-loop child inventory");
    return failure();
  }
  size_t initializerSize = static_cast<size_t>(initializerCount);
  size_t stepSize = static_cast<size_t>(stepCount);

  ArrayRef<Operation *> inventory(children);
  ArrayRef<Operation *> initializers = inventory.take_front(initializerSize);
  Operation *condition =
      op.getHasCondition() ? children[initializerSize] : nullptr;
  ArrayRef<Operation *> steps =
      inventory.slice(initializerSize + conditionCount, stepSize);
  Operation *body = children.back();

  // SystemVerilog evaluates expression initializers once, in source order,
  // before the first condition check. Loop-variable declarations are separate
  // declaration statements in the enclosing semantic block and have already
  // been lowered before this node.
  for (Operation *initializer : initializers) {
    emitVPICheckpoint(initializer);
    if (failed(lowerExpression(initializer)))
      return failure();
  }

  Block *conditionBlock = addBlock();
  Block *bodyBlock = addBlock();
  Block *stepBlock = addBlock();
  Block *exitBlock = addBlock();
  auto openHeader = openLoopHeader(conditionBlock);
  emitBranch(conditionBlock);

  setCurrent(conditionBlock);
  emitVPICheckpoint(op);
  if (condition) {
    FailureOr<Value> conditionValue = lowerExpression(condition);
    if (failed(conditionValue))
      return failure();
    FailureOr<Value> truth = truthValue(*conditionValue, location);
    if (failed(truth))
      return failure();
    cf::CondBranchOp::create(builder, location, *truth, bodyBlock, ValueRange{},
                             exitBlock, ValueRange{});
  } else {
    cf::BranchOp::create(builder, location, bodyBlock);
  }

  loopTargets.push_back(
      {exitBlock, stepBlock, {}, controlScopes.size(), vpiFrameScopes.size()});
  setCurrent(bodyBlock);
  if (failed(lowerStatement(body)))
    return failure();
  emitBranch(stepBlock);

  setCurrent(stepBlock);
  for (Operation *step : steps) {
    emitVPICheckpoint(step);
    if (failed(lowerExpression(step)))
      return failure();
  }
  emitBranch(conditionBlock);
  loopTargets.pop_back();
  setCurrent(exitBlock);
  return success();
}

LogicalResult UnitLowering::lowerForever(Operation *op) {
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 1) {
    unsupported(op) << " (forever loop arity)";
    return failure();
  }
  Block *bodyBlock = addBlock();
  Block *exitBlock = addBlock();
  auto openHeader = openLoopHeader(bodyBlock);
  emitBranch(bodyBlock);

  loopTargets.push_back(
      {exitBlock, bodyBlock, {}, controlScopes.size(), vpiFrameScopes.size()});
  setCurrent(bodyBlock);
  if (failed(lowerStatement(children.front())))
    return failure();
  emitBranch(bodyBlock);
  loopTargets.pop_back();
  setCurrent(exitBlock);
  return success();
}

LogicalResult
UnitLowering::lowerForeach(semantic::SVForeachLoopStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (expected array expression and body)";
    return failure();
  }

  struct SavedObserverCapture {
    std::string path;
    Value value;
    bool existed;
  };
  SmallVector<SavedObserverCapture> savedObserverCaptures;
  llvm::scope_exit restoreObserverCaptures([&] {
    for (const SavedObserverCapture &capture : savedObserverCaptures) {
      if (capture.existed)
        observerCaptureOverrides[capture.path] = capture.value;
      else
        observerCaptureOverrides.erase(capture.path);
    }
  });
  auto allocateObserverCapture = [&](StringRef path,
                                     Type type) -> FailureOr<Value> {
    auto previous = observerCaptureOverrides.find(path);
    savedObserverCaptures.push_back(
        {path.str(),
         previous == observerCaptureOverrides.end() ? Value{}
                                                    : previous->second,
         previous != observerCaptureOverrides.end()});
    Value initial = createDefaultValue(builder, location, type);
    if (!initial) {
      emitError(location) << "cannot initialize foreach iterator capture '"
                          << path << "' of type " << type;
      return failure();
    }
    Value reference = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), type),
        initial);
    observerCaptureOverrides[path] = reference;
    return reference;
  };

  if (foreach_metadata::hasRuntimeDimension(op.getLoopDimensions())) {
    struct RuntimeDimension {
      bool hasIterator = false;
      bool runtime = false;
      bool observerCapture = false;
      int64_t left = 0;
      int64_t right = 0;
      std::string iteratorPath;
      Type iteratorType;
      Value observerReference;
    };
    SmallVector<RuntimeDimension> dimensions;
    for (Attribute attribute : op.getLoopDimensions()) {
      auto dimension = dyn_cast<DictionaryAttr>(attribute);
      auto hasIterator =
          dimension ? dimension.getAs<BoolAttr>(foreach_metadata::hasIterator)
                    : BoolAttr{};
      auto hasRange =
          dimension
              ? dimension.getAs<BoolAttr>(foreach_metadata::hasStaticRange)
              : BoolAttr{};
      if (!dimension || !hasIterator || !hasRange) {
        emitError(location) << "malformed runtime foreach metadata";
        return failure();
      }
      RuntimeDimension lowered;
      lowered.hasIterator = hasIterator.getValue();
      lowered.runtime = !hasRange.getValue();
      lowered.observerCapture = dimension.contains(
          sim::metadata::ForeachIteratorObserverCapture::getNameStr());
      if (hasRange.getValue()) {
        auto left = dimension.getAs<IntegerAttr>(foreach_metadata::left);
        auto right = dimension.getAs<IntegerAttr>(foreach_metadata::right);
        if (!left || !right) {
          emitError(location) << "static foreach range metadata is missing";
          return failure();
        }
        lowered.left = left.getInt();
        lowered.right = right.getInt();
      }
      if (hasIterator.getValue()) {
        auto path = dimension.getAs<StringAttr>(foreach_metadata::iteratorPath);
        auto semanticIteratorType =
            dimension.getAs<TypeAttr>(foreach_metadata::iteratorType);
        if (!path || !semanticIteratorType) {
          emitError(location) << "runtime foreach iterator metadata is missing";
          return failure();
        }
        FailureOr<Type> iteratorType = normalizeSemanticType(
            semanticIteratorType.getValue(), location, function);
        if (failed(iteratorType))
          return failure();
        lowered.iteratorPath = path.getValue().str();
        lowered.iteratorType = *iteratorType;
      }
      dimensions.push_back(std::move(lowered));
    }
    if (dimensions.empty())
      return success();
    // IEEE 1800-2017 12.7.3: an omitted loop variable suppresses iteration
    // over that dimension. If every variable is omitted the body is never
    // executed, including for runtime-sized collections.
    if (llvm::none_of(dimensions, [](const RuntimeDimension &dimension) {
          return dimension.hasIterator;
        }))
      return success();

    FailureOr<Value> collection = lowerExpression(children[0]);
    if (failed(collection))
      return failure();
    for (RuntimeDimension &dimension : dimensions) {
      if (!dimension.observerCapture)
        continue;
      FailureOr<Value> reference = allocateObserverCapture(
          dimension.iteratorPath, dimension.iteratorType);
      if (failed(reference))
        return failure();
      dimension.observerReference = *reference;
    }
    Block *exit = addBlock();
    Type indexType = builder.getI64Type();
    auto constant = [&](uint64_t value) -> Value {
      return arith::ConstantOp::create(builder, location, indexType,
                                       builder.getI64IntegerAttr(value));
    };

    std::function<LogicalResult(unsigned, Value, Block *, ValueRange)>
        emitDimension = [&](unsigned dimensionIndex, Value currentCollection,
                            Block *parentStep,
                            ValueRange parentStepOperands) -> LogicalResult {
      if (dimensionIndex == dimensions.size()) {
        if (!parentStep) {
          emitError(location) << "runtime foreach has no iterated dimension";
          return failure();
        }
        loopTargets.push_back({exit, parentStep,
                               SmallVector<Value>(parentStepOperands.begin(),
                                                  parentStepOperands.end()),
                               controlScopes.size(), vpiFrameScopes.size()});
        LogicalResult status = lowerStatement(children[1]);
        loopTargets.pop_back();
        return status;
      }
      RuntimeDimension &dimension = dimensions[dimensionIndex];
      bool traverseOmitted =
          !dimension.hasIterator &&
          llvm::any_of(
              ArrayRef(dimensions).drop_front(dimensionIndex + 1),
              [](const RuntimeDimension &next) { return next.runtime; });
      if (!dimension.hasIterator) {
        // A terminal omitted dimension contributes no loop. An omitted outer
        // dimension still traverses the collection so a later runtime
        // dimension can be selected, but it does not create an iterator
        // binding.
        if (!traverseOmitted)
          return emitDimension(dimensionIndex + 1, currentCollection,
                               parentStep, parentStepOperands);
      }

      if (dimension.runtime &&
          isa<sim::AssocArrayType>(currentCollection.getType())) {
        auto associative =
            cast<sim::AssocArrayType>(currentCollection.getType());
        Type keyType = associative.getKeyType();
        Value initialKey = createDefaultValue(builder, location, keyType);
        FailureOr<std::pair<Value, Value>> first =
            traverseAssoc(currentCollection, initialKey, 1, true, location);
        if (failed(first))
          return failure();
        Block *header = addBlock();
        header->addArgument(keyType, location);
        header->addArgument(builder.getI1Type(), location);
        Block *body = addBlock();
        Block *step = addBlock();
        step->addArgument(keyType, location);
        Block *localExit = !parentStep ? exit : addBlock();
        auto openHeader = openLoopHeader(header);
        cf::BranchOp::create(builder, location, header,
                             ValueRange{first->first, first->second});
        setCurrent(header);
        Value key = header->getArgument(0);
        Value valid = header->getArgument(1);
        cf::CondBranchOp::create(builder, location, valid, body, ValueRange{},
                                 localExit, ValueRange{});

        setCurrent(body);
        bool hadPrevious = false;
        Value saved;
        if (dimension.hasIterator) {
          auto previous = values.find(dimension.iteratorPath);
          hadPrevious = previous != values.end();
          saved = hadPrevious ? previous->second : Value{};
          FailureOr<Value> iterator =
              convert(key, dimension.iteratorType, associative.getSignedKey(),
                      location, true);
          if (failed(iterator))
            return failure();
          values[dimension.iteratorPath] = *iterator;
          if (dimension.observerReference)
            sim::SimRefStoreOp::create(builder, location, *iterator,
                                       dimension.observerReference);
        }

        Value nestedCollection = currentCollection;
        if (dimensionIndex + 1 != dimensions.size())
          nestedCollection = sim::SimAssocReadOp::create(
              builder, location, associative.getElementType(),
              currentCollection, key);
        if (failed(emitDimension(dimensionIndex + 1, nestedCollection, step,
                                 ValueRange{key})))
          return failure();
        if (dimension.hasIterator) {
          if (hadPrevious)
            values[dimension.iteratorPath] = saved;
          else
            values.erase(dimension.iteratorPath);
        }
        if (current->empty() ||
            !current->back().hasTrait<OpTrait::IsTerminator>())
          cf::BranchOp::create(builder, location, step, ValueRange{key});

        setCurrent(step);
        Value previousKey = step->getArgument(0);
        FailureOr<std::pair<Value, Value>> next =
            traverseAssoc(currentCollection, previousKey, 1, false, location);
        if (failed(next))
          return failure();
        cf::BranchOp::create(builder, location, header,
                             ValueRange{next->first, next->second});
        setCurrent(localExit);
        if (parentStep)
          cf::BranchOp::create(builder, location, parentStep,
                               parentStepOperands);
        return success();
      }

      Value count;
      if (dimension.runtime) {
        if (isa<sim::DynamicArrayType, sim::QueueType>(
                currentCollection.getType())) {
          count = sim::SimContainerSizeOp::create(builder, location, indexType,
                                                  currentCollection);
        } else if (isa<sim::StringType>(currentCollection.getType())) {
          count = sim::SimStringLengthOp::create(builder, location, indexType,
                                                 currentCollection);
        } else {
          emitError(location)
              << "runtime foreach dimension is not a sequential container";
          return failure();
        }
      } else {
        APInt left(65, static_cast<uint64_t>(dimension.left), true);
        APInt right(65, static_cast<uint64_t>(dimension.right), true);
        APInt distance = left.sge(right) ? left - right : right - left;
        ++distance;
        if (distance.getActiveBits() > 64) {
          emitError(location) << "foreach dimension range is too large";
          return failure();
        }
        count = constant(distance.getZExtValue());
      }

      Block *header = addBlock();
      header->addArgument(indexType, location);
      Block *body = addBlock();
      Block *step = addBlock();
      Block *localExit = !parentStep ? exit : addBlock();
      auto openHeader = openLoopHeader(header);
      cf::BranchOp::create(builder, location, header, ValueRange{constant(0)});
      setCurrent(header);
      Value ordinal = header->getArgument(0);
      Value more = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, ordinal, count);
      cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                               localExit, ValueRange{});

      setCurrent(body);
      Value sourceIndex = ordinal;
      if (!dimension.runtime) {
        Value left = arith::ConstantOp::create(
            builder, location, indexType,
            builder.getIntegerAttr(
                indexType, APInt(64, static_cast<uint64_t>(dimension.left))));
        sourceIndex =
            dimension.left <= dimension.right
                ? Value(arith::AddIOp::create(builder, location, left, ordinal))
                : Value(
                      arith::SubIOp::create(builder, location, left, ordinal));
      }
      auto previous = values.end();
      bool hadPrevious = false;
      Value saved;
      if (dimension.hasIterator) {
        previous = values.find(dimension.iteratorPath);
        hadPrevious = previous != values.end();
        saved = hadPrevious ? previous->second : Value{};
        FailureOr<Value> iterator =
            convert(sourceIndex, dimension.iteratorType, true, location, true);
        if (failed(iterator))
          return failure();
        values[dimension.iteratorPath] = *iterator;
        if (dimension.observerReference)
          sim::SimRefStoreOp::create(builder, location, *iterator,
                                     dimension.observerReference);
      }

      Value nestedCollection = currentCollection;
      if (dimensionIndex + 1 != dimensions.size() &&
          isa<sim::DynamicArrayType, sim::QueueType>(
              currentCollection.getType())) {
        Type nestedType =
            isa<sim::DynamicArrayType>(currentCollection.getType())
                ? cast<sim::DynamicArrayType>(currentCollection.getType())
                      .getElementType()
                : cast<sim::QueueType>(currentCollection.getType())
                      .getElementType();
        nestedCollection = sim::SimContainerReadOp::create(
            builder, location, nestedType, currentCollection, sourceIndex);
      } else if (dimensionIndex + 1 != dimensions.size()) {
        if (auto fixed =
                dyn_cast<sim::UnpackedArrayType>(currentCollection.getType()))
          nestedCollection = sim::SimArrayDynExtractOp::create(
              builder, location, fixed.getElementType(), currentCollection,
              sourceIndex);
      }
      if (failed(emitDimension(dimensionIndex + 1, nestedCollection, step,
                               ValueRange{})))
        return failure();
      if (dimension.hasIterator) {
        if (hadPrevious)
          values[dimension.iteratorPath] = saved;
        else
          values.erase(dimension.iteratorPath);
      }
      emitBranch(step);

      setCurrent(step);
      Value next =
          arith::AddIOp::create(builder, location, ordinal, constant(1));
      cf::BranchOp::create(builder, location, header, ValueRange{next});
      setCurrent(localExit);
      if (parentStep)
        cf::BranchOp::create(builder, location, parentStep, parentStepOperands);
      return success();
    };

    if (failed(emitDimension(0, *collection, nullptr, ValueRange{})))
      return failure();
    setCurrent(exit);
    return success();
  }

  struct Dimension {
    int64_t left;
    int64_t right;
    uint64_t size;
    uint64_t stride;
    std::string iteratorPath;
    Type iteratorType;
    bool observerCapture;
    FlatSymbolRefAttr vpiLocal;
    Value observerReference;
  };
  SmallVector<Dimension> dimensions;
  for (Attribute attribute : op.getLoopDimensions()) {
    auto dimension = dyn_cast<DictionaryAttr>(attribute);
    auto hasIterator =
        dimension ? dimension.getAs<BoolAttr>(foreach_metadata::hasIterator)
                  : BoolAttr{};
    if (!hasIterator) {
      emitError(location) << "malformed foreach dimension metadata";
      return failure();
    }
    // An omitted iterator skips that dimension.
    if (!hasIterator.getValue())
      continue;
    auto hasRange = dimension.getAs<BoolAttr>(foreach_metadata::hasStaticRange);
    auto left = dimension.getAs<IntegerAttr>(foreach_metadata::left);
    auto right = dimension.getAs<IntegerAttr>(foreach_metadata::right);
    auto path = dimension.getAs<StringAttr>(foreach_metadata::iteratorPath);
    auto semanticIteratorType =
        dimension.getAs<TypeAttr>(foreach_metadata::iteratorType);
    if (!hasRange || !hasRange.getValue()) {
      emitError(location)
          << "runtime-sized foreach dimension survived simulation "
             "preparation";
      return failure();
    }
    if (!left || !right || !path || !semanticIteratorType) {
      emitError(location) << "malformed foreach dimension metadata";
      return failure();
    }
    FailureOr<Type> iteratorType = normalizeSemanticType(
        semanticIteratorType.getValue(), location, function);
    if (failed(iteratorType))
      return failure();

    int64_t leftValue = left.getInt();
    int64_t rightValue = right.getInt();
    llvm::APInt wideLeft(64, static_cast<uint64_t>(leftValue), true);
    llvm::APInt wideRight(64, static_cast<uint64_t>(rightValue), true);
    wideLeft = wideLeft.sext(65);
    wideRight = wideRight.sext(65);
    llvm::APInt distance =
        wideLeft.sge(wideRight) ? wideLeft - wideRight : wideRight - wideLeft;
    ++distance;
    if (distance.getActiveBits() > 64) {
      emitError(location) << "foreach dimension range is too large";
      return failure();
    }
    dimensions.push_back(
        {leftValue,
         rightValue,
         distance.getZExtValue(),
         0,
         path.getValue().str(),
         *iteratorType,
         dimension.contains(
             sim::metadata::ForeachIteratorObserverCapture::getNameStr()),
         dimension.getAs<FlatSymbolRefAttr>(
             sim::metadata::VpiLocal::getNameStr()),
         {}});
  }
  if (dimensions.empty())
    return success();

  for (Dimension &dimension : dimensions) {
    const bool observedByVPI =
        hasVPIFrameInstrumentation() && dimension.vpiLocal;
    if (!dimension.observerCapture && !observedByVPI)
      continue;
    FailureOr<Value> reference =
        allocateObserverCapture(dimension.iteratorPath, dimension.iteratorType);
    if (failed(reference))
      return failure();
    dimension.observerReference = *reference;
    if (observedByVPI)
      bindVPILocal(dimension.vpiLocal, *reference, location);
  }

  uint64_t iterationCount = 1;
  for (Dimension &dimension : llvm::reverse(dimensions)) {
    dimension.stride = iterationCount;
    if (dimension.size != 0 &&
        iterationCount >
            std::numeric_limits<uint64_t>::max() / dimension.size) {
      emitError(location) << "foreach iteration space is too large";
      return failure();
    }
    iterationCount *= dimension.size;
  }

  Type indexType = builder.getI64Type();
  auto indexConstant = [&](uint64_t value) -> Value {
    return arith::ConstantOp::create(
        builder, location, indexType,
        builder.getIntegerAttr(indexType, llvm::APInt(64, value)));
  };
  Block *header = addBlock();
  header->addArgument(indexType, location);
  Block *body = addBlock();
  Block *step = addBlock();
  step->addArgument(indexType, location);
  Block *exit = addBlock();
  auto openHeader = openLoopHeader(header);
  cf::BranchOp::create(builder, location, header, ValueRange{indexConstant(0)});

  setCurrent(header);
  Value more = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ult, header->getArgument(0),
      indexConstant(iterationCount));
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});

  setCurrent(body);
  struct SavedBinding {
    std::string path;
    Value value;
    bool existed;
  };
  SmallVector<SavedBinding> savedBindings;
  savedBindings.reserve(dimensions.size());
  for (const Dimension &dimension : dimensions) {
    auto previous = values.find(dimension.iteratorPath);
    savedBindings.push_back(
        {dimension.iteratorPath,
         previous == values.end() ? Value{} : previous->second,
         previous != values.end()});

    Value position = header->getArgument(0);
    if (dimension.stride != 1)
      position = arith::DivUIOp::create(builder, location, position,
                                        indexConstant(dimension.stride));
    position = arith::RemUIOp::create(builder, location, position,
                                      indexConstant(dimension.size));
    Value leftValue =
        arith::ConstantOp::create(builder, location, indexType,
                                  builder.getI64IntegerAttr(dimension.left));
    Value index = dimension.left <= dimension.right
                      ? Value(arith::AddIOp::create(builder, location,
                                                    leftValue, position))
                      : Value(arith::SubIOp::create(builder, location,
                                                    leftValue, position));
    FailureOr<Value> converted =
        convert(index, dimension.iteratorType, true, location, true);
    if (failed(converted))
      return failure();
    values[dimension.iteratorPath] = *converted;
    if (dimension.observerReference)
      sim::SimRefStoreOp::create(builder, location, *converted,
                                 dimension.observerReference);
  }

  loopTargets.push_back({exit,
                         step,
                         {header->getArgument(0)},
                         controlScopes.size(),
                         vpiFrameScopes.size()});
  if (failed(lowerStatement(children[1])))
    return failure();
  if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
    cf::BranchOp::create(builder, location, step,
                         ValueRange{header->getArgument(0)});
  loopTargets.pop_back();
  for (const SavedBinding &binding : savedBindings) {
    if (binding.existed)
      values[binding.path] = binding.value;
    else
      values.erase(binding.path);
  }

  setCurrent(step);
  Value next = arith::AddIOp::create(builder, location, step->getArgument(0),
                                     indexConstant(1));
  cf::BranchOp::create(builder, location, header, ValueRange{next});
  setCurrent(exit);
  return success();
}

LogicalResult UnitLowering::lowerRepeat(Operation *op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  if (children.size() != 2) {
    unsupported(op) << " (repeat loop inventory)";
    return failure();
  }
  FailureOr<Value> normalized = lowerRepeatCount(children[0]);
  if (failed(normalized))
    return failure();
  Type countType = builder.getI64Type();

  Block *header = addBlock();
  header->addArgument(countType, location);
  Block *body = addBlock();
  Block *step = addBlock();
  step->addArgument(countType, location);
  Block *exit = addBlock();
  auto openHeader = openLoopHeader(header);
  cf::BranchOp::create(builder, location, header, ValueRange{*normalized});

  setCurrent(header);
  Value zero = arith::ConstantOp::create(builder, location, countType,
                                         builder.getI64IntegerAttr(0));
  Value more =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sgt,
                            header->getArgument(0), zero);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, exit,
                           ValueRange{});

  loopTargets.push_back({exit,
                         step,
                         {header->getArgument(0)},
                         controlScopes.size(),
                         vpiFrameScopes.size()});
  setCurrent(body);
  if (failed(lowerStatement(children[1])))
    return failure();
  if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>())
    cf::BranchOp::create(builder, location, step,
                         ValueRange{header->getArgument(0)});

  setCurrent(step);
  Value one = arith::ConstantOp::create(builder, location, countType,
                                        builder.getI64IntegerAttr(1));
  Value remaining =
      arith::SubIOp::create(builder, location, step->getArgument(0), one);
  cf::BranchOp::create(builder, location, header, ValueRange{remaining});
  loopTargets.pop_back();
  setCurrent(exit);
  return success();
}

Value UnitLowering::createDefaultBeforeInitializers(
    semantic::SVVariableDeclStatementOp declaration, Type type,
    Location location) {
  Value initial = sim::SimAggregateDefaultOp::create(builder, location, type);
  // An initializer of the whole variable replaces every member.
  if (!sim::has<sim::metadata::AggregateMemberInitializers>(declaration))
    return initial;
  llvm::SmallDenseSet<int64_t> initialized;
  for (Operation *child : getChildren(declaration))
    if (auto ordinal = sim::get<sim::metadata::InitializeSubelement>(child))
      initialized.insert(ordinal.getInt());
  for (unsigned i = 0, count = sim::getAggregateNumElements(type); i != count;
       ++i) {
    Type member = sim::getAggregateElementType(type, i);
    if (initialized.contains(i) ||
        !(holdsEvent(member) || holdsContainerDefault(member) ||
          analysis::holdsStringDefault(member)))
      continue;
    Value value = createDefaultValue(builder, location, member);
    if (!value)
      return {};
    initial = sim::SimAggregateInsertOp::create(builder, location, type,
                                                initial, value, i);
  }
  return initial;
}

LogicalResult
UnitLowering::lowerVariableDeclaration(semantic::SVVariableDeclStatementOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef path = op.getReferencedPath();
  Value initial = localDefaults.lookup(path);
  bool aggregateMemberInitializers =
      sim::has<sim::metadata::AggregateMemberInitializers>(op);
  auto initializeAggregateMembers = [&](Value destination) -> LogicalResult {
    auto referenceType = dyn_cast<sim::RefType>(destination.getType());
    if (!referenceType) {
      emitError(location)
          << "aggregate member initializer destination is not a reference";
      return failure();
    }
    Type aggregateType = referenceType.getElementType();
    for (Operation *child : children) {
      auto ordinalAttr = sim::get<sim::metadata::InitializeSubelement>(child);
      if (!ordinalAttr) {
        emitError(getSemanticLocation(child))
            << "aggregate member initializer has no field ordinal";
        return failure();
      }
      int64_t ordinal = ordinalAttr.getInt();
      if (ordinal < 0 || static_cast<uint64_t>(ordinal) >=
                             sim::getAggregateNumElements(aggregateType)) {
        emitError(getSemanticLocation(child))
            << "aggregate member initializer ordinal " << ordinal
            << " is out of range for " << aggregateType;
        return failure();
      }
      Type fieldType =
          sim::getAggregateElementType(aggregateType, unsigned(ordinal));
      FailureOr<Value> lowered = lowerExpression(child);
      if (failed(lowered))
        return failure();
      FailureOr<Value> converted = convert(
          *lowered, fieldType, isSignedNode(child), getSemanticLocation(child));
      if (failed(converted))
        return failure();
      Value fieldReference = sim::SimRefSubelementOp::create(
          builder, getSemanticLocation(child),
          sim::RefType::get(function.getContext(), fieldType), destination,
          builder.getDenseI64ArrayAttr({ordinal}));
      sim::SimRefStoreOp::create(
          builder, getSemanticLocation(child),
          copyInitialValue(*converted, getSemanticLocation(child)),
          fieldReference);
    }
    return success();
  };
  if (automaticLocals.contains(path)) {
    if (!initial) {
      emitError(location)
          << "automatic variable declaration has no frozen binding type";
      return failure();
    }
    // An uninitialized event denotes a fresh synchronization object each time
    // the automatic declaration executes (IEEE 1800-2023 6.17). Reusing the
    // entry-block default would alias separate loop/block activations.
    // Mutable member defaults likewise belong to each activation.
    Type localType = initial.getType();
    if (aggregateMemberInitializers && holdsContainerDefault(localType)) {
      initial = createDefaultBeforeInitializers(op, localType, location);
      if (!initial)
        return failure();
    } else if ((children.empty() || aggregateMemberInitializers) &&
               (holdsEvent(localType) || holdsContainerDefault(localType))) {
      initial = createDefaultValue(builder, location, localType);
    }
    if (!children.empty() && !aggregateMemberInitializers) {
      FailureOr<Value> lowered = lowerExpression(children.front());
      if (failed(lowered))
        return failure();
      FailureOr<Value> converted =
          convert(*lowered, initial.getType(), isSignedNode(children.front()),
                  location);
      if (failed(converted))
        return failure();
      initial = copyInitialValue(*converted, location);
    }
    Value destination = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), initial.getType()), initial);
    recordImplicitEventActivationLocal(destination);
    bindVPILocal(vpiLocalDeclarations.lookup(path), destination, location);
    // An automatic declaration executes on each entry to this statement.
    // Keep that reset explicit so SSA promotion does not mistake the
    // allocator's default value for a once-per-function initialization when
    // this block is reentered after a suspension or through a loop backedge.
    sim::SimRefStoreOp::create(builder, location, initial, destination);
    values[path] = destination;
    lvalues[path] = destination;
    if (aggregateMemberInitializers)
      return initializeAggregateMembers(destination);
    return success();
  }
  // A named event of static lifetime is a design object whose cell already
  // exists (IEEE 1800-2017 6.21 and 15.5). Its declaration statement only
  // brings the name into scope; there is nothing to allocate or initialize,
  // and the event handle is bound rather than referenced.
  Value bound = values.lookup(path);
  if (children.empty() && bound && isa<sim::EventType>(bound.getType()))
    return success();
  Value destination = lvalues.lookup(path);
  if (!destination || !isa<sim::RefType>(destination.getType())) {
    emitError(location) << "variable declaration has no reference binding";
    return failure();
  }
  // Descriptor-backed static locals are initialized once by the root
  // initialization phase. The first direct activation claims a stable site;
  // later and concurrent activations skip the initializer.
  if (!initial && children.empty())
    return success();
  if (!initial) {
    auto siteIDAttr = sim::get<sim::metadata::StaticSiteId>(op);
    if (!siteIDAttr || !siteIDAttr.getValue().isStrictlyPositive()) {
      emitError(location)
          << "static declaration has no prepared initialization site ID";
      return failure();
    }
    uint64_t siteID = siteIDAttr.getValue().getZExtValue();
    Value first = sim::SimStaticOnceOp::create(
        builder, location, builder.getI64IntegerAttr(siteID));
    Block *initialize = addBlock();
    Block *continuation = addBlock();
    cf::CondBranchOp::create(builder, location, first, initialize, ValueRange{},
                             continuation, ValueRange{});
    setCurrent(initialize);
    if (aggregateMemberInitializers) {
      if (failed(initializeAggregateMembers(destination)))
        return failure();
    } else {
      FailureOr<Value> lowered = lowerExpression(children.front());
      if (failed(lowered))
        return failure();
      FailureOr<Value> converted = convert(
          *lowered, cast<sim::RefType>(destination.getType()).getElementType(),
          isSignedNode(children.front()), location);
      if (failed(converted))
        return failure();
      sim::SimRefStoreOp::create(builder, location,
                                 copyInitialValue(*converted, location),
                                 destination);
    }
    cf::BranchOp::create(builder, location, continuation);
    setCurrent(continuation);
    return success();
  }
  if (aggregateMemberInitializers)
    return initializeAggregateMembers(destination);
  if (!children.empty()) {
    FailureOr<Value> lowered = lowerExpression(children.front());
    if (failed(lowered))
      return failure();
    FailureOr<Value> converted = convert(
        *lowered, cast<sim::RefType>(destination.getType()).getElementType(),
        isSignedNode(children.front()), location);
    if (failed(converted))
      return failure();
    initial = copyInitialValue(*converted, location);
  }
  if (initial)
    sim::SimRefStoreOp::create(builder, location, initial, destination);
  return success();
}

void UnitLowering::recordThreadOrigin(sim::SimFuncOp thread,
                                      Operation *source) {
  auto statement = sim::get<sim::metadata::VpiStatementId>(source);
  if (!statement)
    return;
  OpBuilder inventoryBuilder(thread);
  sim::SimVPIThreadOriginBindingOp::create(
      inventoryBuilder, getSemanticLocation(source), *thread.getCodeUnitId(),
      statement.getValue().getZExtValue());
}

void dropCarriedVPILocals(sim::SimFuncOp helper) {
  auto bindings = sim::get<sim::metadata::Bindings>(helper);
  if (!bindings)
    return;
  SmallVector<Attribute> kept;
  llvm::copy_if(bindings, std::back_inserter(kept), [](Attribute binding) {
    auto local = dyn_cast<sim::LocalBindingAttr>(binding);
    return !local || !local.getVpiLocal();
  });
  sim::set<sim::metadata::Bindings>(helper,
                                    ArrayAttr::get(helper.getContext(), kept));
}

FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>>
UnitLowering::outlineForkBranch(
    Operation *branch, uint64_t forkNode, unsigned branchIndex,
    std::optional<sim::EventRegion> fixedRegion, bool captureReferences,
    ArrayRef<std::pair<Operation *, Value>> expressionCaptures,
    ArrayRef<std::pair<Operation *, Value>> globalFutureCurrentCaptures,
    ArrayRef<std::pair<StringRef, Value>> explicitCaptures,
    SmallVectorImpl<MonitorObservation> *outlinedMonitorObservations) {
  auto design = designOp;
  if (!design)
    return function.emitError("fork outlining requires a simulation design"),
           failure();

  Location location = getSemanticLocation(branch);
  MLIRContext *context = function.getContext();
  SmallVector<Type> inputs;
  SmallVector<Value> captures;
  SmallVector<DictionaryAttr> argumentAttrs;
  SmallVector<Attribute> bindings;

  Value processContext = function.getBody().front().getArgument(0);
  inputs.push_back(processContext.getType());
  captures.push_back(processContext);
  argumentAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Context));

  // IEEE 1800-2023 16.4: evaluate each input before enqueueing. Send all
  // packed and real values as one struct so that each spawn needs only one
  // argument slot for them. Keep references and managed values typed.
  bool report =
      deferredReport || sim::has<sim::metadata::DeferredEvaluator>(branch);
  llvm::MapVector<Operation *, Value> expressions;
  DenseSet<Operation *> expressionCaptureTrees;
  llvm::SetVector<Value> group;
  for (auto [expression, capture] : expressionCaptures) {
    if (!expression || !capture ||
        !expressions.try_emplace(expression, capture).second)
      continue;
    expression->walk(
        [&](Operation *nested) { expressionCaptureTrees.insert(nested); });
    if (report && (sim::getPackedWidth(capture.getType()) ||
                   isa<FloatType>(capture.getType())))
      group.insert(capture);
  }

  struct CaptureSlot {
    unsigned argument;
    std::optional<unsigned> element;
  };
  DenseMap<Value, CaptureSlot> slots;
  for (auto [expression, capture] : expressions) {
    if (slots.contains(capture))
      continue;
    unsigned argument = inputs.size();
    Value input = capture;
    if (group.size() > 1 && group.contains(capture)) {
      SmallVector<Attribute> fields;
      for (auto [index, value] : llvm::enumerate(group)) {
        fields.push_back(sim::FieldAttr::get(
            context, builder.getStringAttr("input" + Twine(index)),
            value.getType(), static_cast<uint32_t>(index), 0));
        slots[value] = {argument, index};
      }
      FailureOr<Type> type = analysis::encodeNativeStorageLayout(
          sim::UnpackedStructType::get(context, builder.getArrayAttr(fields)),
          function);
      if (failed(type))
        return failure();
      input = sim::SimAggregateConstructOp::create(builder, location, *type,
                                                   group.getArrayRef());
    } else {
      slots[capture] = {argument, std::nullopt};
    }
    inputs.push_back(input.getType());
    captures.push_back(input);
    argumentAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Formal));
  }
  DenseMap<Operation *, unsigned> globalFutureCurrentCaptureArguments;
  for (auto [call, capture] : globalFutureCurrentCaptures) {
    if (!call || !capture ||
        !globalFutureCurrentCaptureArguments.try_emplace(call, inputs.size())
             .second)
      continue;
    inputs.push_back(capture.getType());
    captures.push_back(capture);
    argumentAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Formal));
  }

  llvm::StringSet<> capturedPaths;
  llvm::StringMap<Value> capturedValues;
  llvm::StringSet<> branchDeclarations;
  auto captureMetadataFor = [&](Value capture) {
    // A captured entry argument may still name concrete design storage. Keep
    // its descriptor/view metadata on the outlined ABI so sampled reads and
    // effect analysis can recover the same canonical state range. Falling
    // back to Formal is appropriate only for lexical SSA values and values
    // produced inside the parent body.
    DictionaryAttr metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front())
      metadata = function.getArgAttrDict(argument.getArgNumber());
    if (!metadata)
      metadata = captureMetadata(builder, sim::CaptureKind::Formal);
    if (!isStaticallyAllocatedOverrideTarget(capture)) {
      SmallVector<NamedAttribute> entries(metadata.begin(), metadata.end());
      if (!metadata.contains(
              sim::metadata::AutomaticReferenceCapture::getNameStr()))
        entries.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      metadata = builder.getDictionaryAttr(entries);
    }
    return metadata;
  };
  auto addCaptureValue = [&](StringRef path, Value capture) {
    if (!capturedPaths.insert(path).second)
      return;
    if (!capture)
      return;
    capturedValues[path] = capture;
    unsigned argument = inputs.size();
    inputs.push_back(capture.getType());
    captures.push_back(capture);
    argumentAttrs.push_back(captureMetadataFor(capture));
    bindings.push_back(sim::ArgumentBindingAttr::get(
        context, builder.getStringAttr(path), argument,
        sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
        /*copyIn=*/true));
  };
  // The driver of a net has no value to read: the branch reads the net itself
  // (IEEE 1800-2023 6.6) and binds the driver for lvalue uses only.
  SmallVector<StringRef> separateLvaluePaths;
  auto addCapture = [&](StringRef path) {
    bool byReference = captureReferences;
    Value net = values.lookup(path);
    Value driver = lvalues.lookup(path);
    if (byReference && !capturedPaths.contains(path) && net && driver &&
        isa<sim::NetType>(net.getType()) &&
        isa<sim::DriverType>(driver.getType())) {
      byReference = false;
      separateLvaluePaths.push_back(path);
    }
    Value capture = byReference ? lvalues.lookup(path) : values.lookup(path);
    if (!capture)
      capture = byReference ? values.lookup(path) : lvalues.lookup(path);
    addCaptureValue(path, capture);
  };
  for (auto [path, capture] : explicitCaptures)
    addCaptureValue(path, capture);
  ArrayAttr parentBindings = sim::get<sim::metadata::Bindings>(function);
  OutlineBindings references(function, thisObject);
  // The object may have a covergroup derived from the one that is named (IEEE
  // 1800-2023 19.4.1).
  auto collectCoveragePaths = [&](Operation *covergroup) {
    llvm::SetVector<Operation *> family;
    family.insert(covergroup);
    for (unsigned index = 0; index < family.size(); ++index) {
      auto member = cast<semantic::SVCovergroupTypeOp>(family[index]);
      member->walk([&](Operation *nested) { references.collect(nested); });
      for (Operation *derived :
           loweringInputs.getDerivedCovergroups(member.getSemanticType()))
        family.insert(derived);
    }
  };
  // The driver of a clocking output net belongs to the node that drives it.
  SmallVector<std::pair<IntegerAttr, Value>> nodeDrivers;
  auto collectNodeDriver = [&](Operation *nested) {
    auto node = nested->getAttrOfType<IntegerAttr>("node_id");
    if (!node || node.getValue().isNegative())
      return;
    Value driver = nodeLvalues.lookup(node.getValue().getZExtValue());
    if (driver && isa<sim::DriverType>(driver.getType()) &&
        llvm::none_of(nodeDrivers,
                      [&](const auto &known) { return known.first == node; }))
      nodeDrivers.push_back({node, driver});
  };
  branch->walk([&](Operation *nested) {
    // A captured expression is replaced wholesale in the outlined body. Its
    // internal references must not retain descriptor-backed bindings that
    // could accidentally make a later-region reread possible.
    if (expressionCaptureTrees.contains(nested))
      return;
    references.collect(nested);
    if (auto declaration =
            dyn_cast<semantic::SVVariableDeclStatementOp>(nested))
      branchDeclarations.insert(declaration.getReferencedPath());
    else if (auto pattern = dyn_cast<semantic::SVVariablePatternOp>(nested))
      branchDeclarations.insert(pattern.getReferencedPath());
    if (nested->hasAttr(clockingVariableAttrName))
      collectNodeDriver(nested);
    // A drive also names the signals of its output expression.
    if (auto declaration = getClockingOutputDeclaration(nested))
      declaration->walk([&](Operation *expression) {
        collectNodeDriver(expression);
        if (auto path =
                expression->getAttrOfType<StringAttr>("referenced_path");
            path && !path.getValue().empty())
          references.paths.insert(path.getValue());
      });
    if (auto construct =
            dyn_cast<semantic::SVNewCovergroupExpressionOp>(nested))
      if (semantic::SVCovergroupTypeOp covergroup =
              findSemanticCovergroup(construct))
        collectCoveragePaths(covergroup);
    // sample() evaluates the expressions of the covergroup (19.8).
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
        call && !call.getIsSystemCall() && call.getCalleeName() == "sample")
      for (Operation *operand : getChildren(call))
        if (auto type = operand->getAttrOfType<TypeAttr>("semantic_type");
            type && isa<semantic::CovergroupHandleType>(type.getValue()))
          if (Operation *covergroup =
                  loweringInputs.getCovergroup(type.getValue()))
            collectCoveragePaths(covergroup);
  });
  std::optional<unsigned> outlinedThisArgument;
  if (references.usesThis && thisObject) {
    outlinedThisArgument = inputs.size();
    inputs.push_back(thisObject.getType());
    captures.push_back(thisObject);
    argumentAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Formal));
    // Preserve the receiver's frozen path as an alias of the distinguished
    // `this` argument. Observer and callee capture inventories resolve by
    // path, while ordinary implicit member accesses use thisArgument.
    for (const auto &entry : references.thisPaths)
      if (capturedPaths.insert(entry.getKey()).second)
        bindings.push_back(sim::ArgumentBindingAttr::get(
            context, builder.getStringAttr(entry.getKey()),
            *outlinedThisArgument, sim::UnitArgumentKind::Direct,
            /*copyOut=*/false, IntegerAttr{}, /*copyIn=*/true));
  }
  if (parentBindings)
    for (Attribute attribute : parentBindings) {
      StringRef path = sim::getUnitBindingPath(attribute);
      if (path.empty())
        continue;
      // Only pass bindings actually referenced by the branch or a direct
      // callee. This also excludes pattern variables from unrelated matches.
      if (!references.paths.contains(path))
        continue;
      // An automatic declaration or pattern variable nested in this branch
      // belongs to the child process activation (IEEE 1800-2023 9.3.2, 12.6).
      // Preserve its frozen type and lifetime contract so the child allocates
      // it at the declaration or match. Capturing a parent reference here
      // would incorrectly share storage between activations.
      if (auto local = dyn_cast<sim::LocalBindingAttr>(attribute);
          local &&
          (local.getAutomatic() ||
           (hasVPIFrameInstrumentation() && local.getVpiLocal())) &&
          branchDeclarations.contains(path)) {
        // The default report of an assertion is outlined from the whole
        // assertion, but runs none of its action blocks.
        if (!sim::has<sim::metadata::DefaultAssertionFailure>(branch) &&
            !sim::has<sim::metadata::AssertionCoverageReport>(branch) &&
            capturedPaths.insert(path).second)
          bindings.push_back(attribute);
        continue;
      }
      // Elaborated constants are immutable compile-time facts, not runtime
      // ABI captures. Preserve their typed binding on the outlined child.
      if (isa<sim::ConstantBindingAttr>(attribute)) {
        if (capturedPaths.insert(path).second)
          bindings.push_back(attribute);
        continue;
      }
      // Descriptor-backed storage is available from the process context in
      // every outlined child. Preserve the binding instead of threading a
      // reference through the spawn ABI.
      if (isa<sim::DescriptorBindingAttr>(attribute)) {
        if (capturedPaths.insert(path).second)
          bindings.push_back(attribute);
        continue;
      }
      addCapture(path);
    }

  // Foreach iterators and other lexical SSA bindings have no frozen function
  // binding entry. Capture any such path referenced by the branch explicitly.
  SmallVector<StringRef> lexicalPaths;
  lexicalPaths.reserve(references.paths.size());
  for (const auto &entry : references.paths)
    if (!capturedPaths.contains(entry.getKey()))
      lexicalPaths.push_back(entry.getKey());
  llvm::sort(lexicalPaths);
  for (StringRef path : lexicalPaths)
    addCapture(path);
  for (StringRef path : separateLvaluePaths) {
    Value captured = capturedValues.lookup(path);
    Value reference = lvalues.lookup(path);
    if (!captured || !reference || captured == reference)
      continue;
    unsigned argument = inputs.size();
    inputs.push_back(reference.getType());
    captures.push_back(reference);
    argumentAttrs.push_back(captureMetadataFor(reference));
    bindings.push_back(sim::ArgumentBindingAttr::get(
        context, builder.getStringAttr(path), argument,
        sim::UnitArgumentKind::LValueOnly, /*copyOut=*/false, IntegerAttr{},
        /*copyIn=*/true));
  }

  for (auto [node, driver] : nodeDrivers) {
    unsigned argument = inputs.size();
    inputs.push_back(driver.getType());
    captures.push_back(driver);
    argumentAttrs.push_back(captureMetadataFor(driver));
    bindings.push_back(sim::ArgumentBindingAttr::get(
        context, builder.getStringAttr(".$driver." + Twine(node.getInt())),
        argument, sim::UnitArgumentKind::LValueOnly, /*copyOut=*/false, node,
        /*copyIn=*/true));
  }

  uint64_t ordinal = nextForkOrdinal++;
  std::string symbol = (function.getSymName() + ".fork." + Twine(forkNode) +
                        "." + Twine(ordinal) + "." + Twine(branchIndex))
                           .str();
  auto [scopeID, parentHierarchy] = getCodeUnit();
  std::string hierarchy = (Twine(parentHierarchy) + ".$fork." +
                           Twine(forkNode) + "." + Twine(branchIndex))
                              .str();
  auto codeUnitIDAttr = sim::get<sim::metadata::ForkCodeUnitId>(branch);
  if (!codeUnitIDAttr || !codeUnitIDAttr.getValue().isStrictlyPositive())
    return emitError(location) << "fork branch has no prepared code-unit ID",
           failure();
  uint64_t preparedID = codeUnitIDAttr.getValue().getZExtValue();
  uint64_t codeUnitID = getOutlinedUseID(preparedID, hierarchy);

  OpBuilder outlineBuilder = getOutlineBuilder();
  auto declaration = sim::SimCodeUnitDeclOp::create(
      outlineBuilder, location, codeUnitID, scopeID, sim::EntryKind::Fork,
      outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr("fork branch"),
      outlineBuilder.getUnitAttr());

  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(
          outlineBuilder.getArrayAttr(bindings)),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
  };
  if (hasVPIFrameInstrumentation() &&
      sim::has<sim::metadata::VpiStatementId>(branch))
    attributes.push_back(sim::named<sim::metadata::VpiFrameInstrumentation>(
        outlineBuilder.getUnitAttr()));
  if (outlinedThisArgument)
    attributes.push_back(sim::named<sim::metadata::ThisArgument>(
        outlineBuilder.getI32IntegerAttr(*outlinedThisArgument)));
  SmallVector<Attribute> inheritedControls;
  llvm::StringMap<uint64_t> inherited = inheritedControlIDs;
  for (const ControlScope &scope : controlScopes)
    inherited[scope.path] = scope.targetID;
  SmallVector<StringRef> inheritedPaths;
  inheritedPaths.reserve(inherited.size());
  for (const auto &entry : inherited)
    inheritedPaths.push_back(entry.getKey());
  llvm::sort(inheritedPaths);
  for (StringRef path : inheritedPaths)
    inheritedControls.push_back(outlineBuilder.getDictionaryAttr({
        outlineBuilder.getNamedAttr("path", outlineBuilder.getStringAttr(path)),
        outlineBuilder.getNamedAttr(
            "id", outlineBuilder.getI64IntegerAttr(inherited.lookup(path))),
    }));
  if (!inheritedControls.empty())
    attributes.push_back(outlineBuilder.getNamedAttr(
        "inherited_controls", outlineBuilder.getArrayAttr(inheritedControls)));
  const StringRef inheritedAttributes[] = {
      sim::metadata::DelayScale::getNameStr(),
      sim::metadata::DelayQuantum::getNameStr(), "home_region", "domain"};
  for (StringRef name : inheritedAttributes)
    if (Attribute attribute = function->getAttr(name))
      attributes.push_back(outlineBuilder.getNamedAttr(name, attribute));
  attributes.push_back(sim::named<sim::metadata::HierarchicalName>(
      outlineBuilder.getStringAttr(hierarchy)));

  auto outlined =
      sim::SimFuncOp::create(outlineBuilder, location, symbol,
                             FunctionType::get(context, inputs, TypeRange{}),
                             sim::EntryKind::Fork, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(outlined, SymbolTable::Visibility::Private);
  if (fixedRegion) {
    outlined.setHomeRegion(*fixedRegion);
    outlined.setDomain(sim::ExecutionDomain::Design);
  } else {
    inheritProceduralRegion(outlined);
  }
  // Future sampled-value calls are only legal while lowering the detached
  // resolver.  Make that context visible before lowering the cloned branch;
  // the caller cannot attach the marker after outlineForkBranch returns
  // because nested lowering is completed inside this routine.
  if (sim::has<sim::metadata::GlobalFutureResolver>(branch))
    sim::mark<sim::metadata::GlobalFutureResolver>(outlined);
  if (sim::has<sim::metadata::ProceduralAssertionAttempt>(branch) &&
      !sim::has<sim::metadata::DefaultAssertionFailure>(branch))
    sim::mark<sim::metadata::ProceduralAssertionAttempt>(outlined);

  OpBuilder bodyBuilder = OpBuilder::atBlockEnd(&outlined.getBody().front());
  IRMapping mapping;
  Operation *root = bodyBuilder.clone(*branch, mapping);
  UnitLowering nested(outlined, loweringInputs, designOp, declaration);
  nested.outlinedLexicalScope = getLexicalScope(branch);
  nested.repeatedUse = codeUnitID != preparedID;
  nested.deferredReport = report;
  for (auto [expression, capture] : expressions) {
    CaptureSlot slot = slots.lookup(capture);
    Operation *cloned = mapping.lookupOrNull(expression);
    if (!cloned) {
      outlined.erase();
      return emitError(location)
                 << "outlined expression capture is outside the branch",
             failure();
    }
    Value value = outlined.getArgument(slot.argument);
    if (slot.element)
      value = sim::SimAggregateExtractOp::create(
          nested.builder, location, capture.getType(), value, *slot.element);
    nested.expressionCaptures[cloned] = value;
  }
  for (auto [call, argument] : globalFutureCurrentCaptureArguments) {
    Operation *cloned = mapping.lookupOrNull(call);
    if (!cloned) {
      outlined.erase();
      return emitError(location)
                 << "outlined global-future call is outside the branch",
             failure();
    }
    nested.globalFutureCurrentCaptures[cloned] = outlined.getArgument(argument);
  }
  // IEEE 1800-2023 9.4.2.2: an implicit event list adds the variables the
  // statement it controls reads, and a fork branch in it is part of that
  // statement. Collect what the branch reads, then name it in this process.
  llvm::SetVector<Value> branchDependencies;
  llvm::DenseSet<Value> branchLocals;
  bool collectsImplicitEvent =
      implicitEventDependencies &&
      observedDependencies == implicitEventDependencies;
  if (collectsImplicitEvent) {
    nested.observedDependencies = &branchDependencies;
    nested.implicitEventDependencies = &branchDependencies;
    nested.implicitEventActivationLocals = &branchLocals;
    nested.implicitStatement = root;
  }
  if (failed(nested.lower({root}))) {
    outlined.erase();
    return failure();
  }
  if (collectsImplicitEvent &&
      failed(addBranchDependencies(nested, captures, branchDependencies,
                                   branchLocals, location))) {
    outlined.erase();
    return failure();
  }
  nested.outlines.publish(outlined);
  if (outlinedMonitorObservations)
    llvm::append_range(*outlinedMonitorObservations,
                       nested.monitorObservations);
  root->erase();
  sim::mark<sim::metadata::Lowered>(outlined);
  return std::make_pair(outlined, std::move(captures));
}

FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>>
UnitLowering::outlinePostponedDisplay(semantic::SVCallExpressionOp call,
                                      StringRef immediateName, bool persistent,
                                      Value descriptor, Value epoch) {
  uint64_t ordinal = nextPostponedOrdinal++;
  uint64_t node = call->getAttrOfType<IntegerAttr>("node_id")
                      ? call->getAttrOfType<IntegerAttr>("node_id")
                            .getValue()
                            .getZExtValue()
                      : ordinal;
  std::string identity = (function.getSymName() + ".$postponed." + Twine(node) +
                          "." + Twine(ordinal))
                             .str();

  auto previousForkID = sim::get<sim::metadata::ForkCodeUnitId>(call);
  auto previousMonitorCallback = sim::get<sim::metadata::MonitorCallback>(call);
  StringAttr previousName = call.getCalleeNameAttr();
  sim::set<sim::metadata::ForkCodeUnitId>(
      call, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
  call->setAttr("callee_name", builder.getStringAttr(immediateName));
  if (persistent)
    sim::mark<sim::metadata::MonitorCallback>(call);
  SmallVector<MonitorObservation> observations;
  SmallVector<std::pair<Operation *, Value>> expressionCaptures;
  SmallVector<std::pair<StringRef, Value>> explicitCaptures;
  if (epoch) {
    expressionCaptures.emplace_back(getChildren(call).front(), descriptor);
    explicitCaptures.emplace_back(fileEpochPath, epoch);
  }
  // A deferred action has already evaluated the arguments of $strobe
  // (IEEE 1800-2023 16.4). Forward them to the Postponed process too.
  if (!this->expressionCaptures.empty())
    for (Operation *argument : getChildren(call))
      if (Value value = this->expressionCaptures.lookup(argument))
        expressionCaptures.emplace_back(argument, value);
  FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> outlined =
      outlineForkBranch(call, node, static_cast<unsigned>(ordinal),
                        sim::EventRegion::Postponed,
                        /*captureReferences=*/true, expressionCaptures, {},
                        explicitCaptures, persistent ? &observations : nullptr);
  call->setAttr("callee_name", previousName);
  if (previousMonitorCallback)
    sim::set<sim::metadata::MonitorCallback>(call, previousMonitorCallback);
  else
    sim::remove<sim::metadata::MonitorCallback>(call);
  if (previousForkID)
    sim::set<sim::metadata::ForkCodeUnitId>(call, previousForkID);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(call);
  if (failed(outlined))
    return failure();

  sim::SimFuncOp callback = outlined->first;
  // A strobed or continuous display is no subprocess of the thread that asks
  // for it (IEEE 1800-2023 9.6, 21.2.2, 21.2.3, 24.3): wait fork does not wait
  // for it, and neither a disable nor the end of its program cancels it.
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      callback, builder.getUnitAttr());
  if (!persistent)
    return outlined;
  sim::mark<sim::metadata::PersistentMonitor>(callback);

  Block &entry = callback.getBody().front();
  // What keeps the value of an argument stays from one wait to the next
  // (lowerKeptValue).
  Block::iterator first = entry.begin();
  for (const MonitorObservation &observation : observations)
    if (auto binding =
            observation.observer.getDefiningOp<sim::SimObserverBindOp>())
      for (Value capture : binding.getCaptures())
        if (auto variable = capture.getDefiningOp<sim::SimRefAllocOp>();
            variable && variable->getBlock() == &entry &&
            (first == entry.end() || first == entry.begin() ||
             std::prev(first)->isBeforeInBlock(variable)))
          first = std::next(variable->getIterator());
  Block *loop = entry.splitBlock(first);
  SmallVector<sim::SimReturnOp> returns;
  callback.walk([&](sim::SimReturnOp op) { returns.push_back(op); });

  Block *dispatch = new Block;
  callback.getBody().getBlocks().insert(loop->getIterator(), dispatch);
  Block *stale = new Block;
  callback.getBody().push_back(stale);
  auto postponed = sim::EventRegionAttr::get(function.getContext(),
                                             sim::EventRegion::Postponed);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  if (epoch) {
    cf::BranchOp::create(entryBuilder, callback.getLoc(), dispatch);
  } else {
    // A $monitor that is registered while $monitoroff holds the display off
    // evaluates nothing before $monitoron displays it (IEEE 1800-2023 21.2.3).
    // The flag does not concern an $fmonitor (21.3.2).
    Block *gate = new Block, *off = new Block;
    callback.getBody().getBlocks().insert(dispatch->getIterator(), gate);
    callback.getBody().getBlocks().insert(dispatch->getIterator(), off);
    cf::BranchOp::create(entryBuilder, callback.getLoc(), gate);
    OpBuilder gateBuilder = OpBuilder::atBlockEnd(gate);
    Value enabled = sim::SimMonitorEnabledOp::create(
        gateBuilder, callback.getLoc(), gateBuilder.getI1Type());
    cf::CondBranchOp::create(gateBuilder, callback.getLoc(), enabled, dispatch,
                             off);
    OpBuilder offBuilder = OpBuilder::atBlockEnd(off);
    sim::SimSuspendForeverOp::create(offBuilder, callback.getLoc(),
                                     ValueRange{},
                                     schedule::ContinuationSiteAttr{},
                                     postponed, gate);
  }
  OpBuilder dispatchBuilder = OpBuilder::atBlockEnd(dispatch);
  Value current = sim::SimMonitorCurrentOp::create(
      dispatchBuilder, callback.getLoc(), dispatchBuilder.getI1Type());
  cf::CondBranchOp::create(dispatchBuilder, callback.getLoc(), current, loop,
                           stale);

  DominanceInfo dominance(callback);
  for (sim::SimReturnOp returnOp : returns) {
    // A return the observations do not reach follows a call that latched
    // termination (IEEE 1800-2023 20.2): the monitor ends there.
    if (llvm::any_of(observations, [&](const MonitorObservation &observation) {
          return !dominance.properlyDominates(observation.observer, returnOp) ||
                 !dominance.properlyDominates(observation.initial, returnOp);
        }))
      continue;
    OpBuilder waitBuilder(returnOp);
    // IEEE 1800-2023 21.2.3: the monitor waits on a change of its arguments'
    // values, also when every argument is a plain variable. One observer wait
    // per argument lets a generated periodic loop compare them at the end of
    // each time slot (4.4.2.9) instead of the runtime subscribing to them.
    if (!observations.empty()) {
      SmallVector<Value> operands;
      SmallVector<int32_t> edges(observations.size(),
                                 static_cast<int32_t>(sim::EdgeKind::Change));
      SmallVector<int32_t> conditionIndices(observations.size(), -1);
      operands.reserve(observations.size() * 2);
      for (const MonitorObservation &observation : observations)
        operands.push_back(observation.observer);
      for (const MonitorObservation &observation : observations)
        operands.push_back(observation.initial);
      sim::SimSuspendObserveOp::create(
          waitBuilder, returnOp.getLoc(), operands, uint32_t{0}, edges,
          conditionIndices, schedule::ContinuationSiteAttr{}, postponed,
          dispatch);
    } else {
      sim::SimSuspendForeverOp::create(
          waitBuilder, returnOp.getLoc(), ValueRange{},
          schedule::ContinuationSiteAttr{}, postponed, dispatch);
    }
    returnOp.erase();
  }
  OpBuilder staleBuilder = OpBuilder::atBlockEnd(stale);
  sim::SimReturnOp::create(staleBuilder, callback.getLoc(), ValueRange{});
  return outlined;
}

FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>>
UnitLowering::outlineAsyncPla(semantic::SVCallExpressionOp call,
                              StringRef synchronousName) {
  Location location = getSemanticLocation(call);
  SmallVector<Operation *> children = getChildren(call);
  if (children.size() != 3)
    return failure();

  // Record only the memory and input dependencies. The output reference is a
  // capture too, but watching it would make the callback retrigger itself.
  llvm::StringSet<> dependencyPaths;
  auto collectDependencies = [&](Operation *root) {
    root->walk([&](Operation *nested) {
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested))
        path = hierarchical.getReferencedPath();
      else if (auto member =
                   dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
        path = member.getReferencedPath();
      if (!path.empty())
        dependencyPaths.insert(path);
      forEachCalleeCapture(
          nested, [&](StringRef capture) { dependencyPaths.insert(capture); });
      if (auto observerCaptures =
              sim::get<sim::metadata::ObserverCaptures>(nested))
        for (Attribute capture : observerCaptures)
          dependencyPaths.insert(cast<StringAttr>(capture).getValue());
    });
  };
  collectDependencies(children[0]);
  collectDependencies(children[1]);

  uint64_t ordinal = nextPlaOrdinal++;
  uint64_t node = call->getAttrOfType<IntegerAttr>("node_id")
                      ? call->getAttrOfType<IntegerAttr>("node_id")
                            .getValue()
                            .getZExtValue()
                      : ordinal;
  std::string identity =
      (function.getSymName() + ".$pla." + Twine(node) + "." + Twine(ordinal))
          .str();
  auto previousForkID = sim::get<sim::metadata::ForkCodeUnitId>(call);
  StringAttr previousName = call.getCalleeNameAttr();
  sim::set<sim::metadata::ForkCodeUnitId>(
      call, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
  call->setAttr("callee_name", builder.getStringAttr(synchronousName));
  FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> outlined =
      outlineForkBranch(call, node, static_cast<unsigned>(ordinal),
                        sim::EventRegion::Active,
                        /*captureReferences=*/true);
  call->setAttr("callee_name", previousName);
  if (previousForkID)
    sim::set<sim::metadata::ForkCodeUnitId>(call, previousForkID);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(call);
  if (failed(outlined))
    return failure();

  sim::SimFuncOp callback = outlined->first;
  // An async PLA call must not lose a source transition made later in the
  // same activation. Priming executes this internal detached child only as
  // far as its initial wait, atomically installing the subscriptions before
  // the caller continues; it does not evaluate the PLA a second time.
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      callback, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::PrimeOnSpawn>(
      callback, builder.getUnitAttr());

  Block &entry = callback.getBody().front();
  SmallVector<Value> watched;
  if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(callback))
    for (Attribute attribute : bindings) {
      auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
      if (!binding || !dependencyPaths.contains(binding.getPath().getValue()) ||
          binding.getArgument() >= callback.getNumArguments())
        continue;
      Value argument = callback.getArgument(binding.getArgument());
      if (isa<sim::RefType, sim::NetType>(argument.getType()) &&
          !llvm::is_contained(watched, argument))
        watched.push_back(argument);
    }
  if (watched.empty()) {
    callback.erase();
    emitError(location)
        << call.getCalleeName()
        << " has no persistently watchable memory or input dependency";
    return failure();
  }

  // The caller emitted the initial value already. Begin the child at a change
  // wait, then reevaluate the cloned source expressions after each event.
  Block *evaluate = entry.splitBlock(entry.begin());
  Block *wait = new Block;
  callback.getBody().getBlocks().insert(evaluate->getIterator(), wait);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  cf::BranchOp::create(entryBuilder, location, wait);

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
  auto active = sim::EventRegionAttr::get(function.getContext(),
                                          sim::EventRegion::Active);
  if (watched.size() == 1) {
    sim::SimSuspendChangeOp::create(
        waitBuilder, location, watched.front(), ValueRange{},
        schedule::ContinuationSiteAttr{}, active, evaluate);
  } else {
    SmallVector<int32_t> edges(watched.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    sim::SimSuspendAnyOp::create(
        waitBuilder, location, watched, waitBuilder.getDenseI32ArrayAttr(edges),
        schedule::ContinuationSiteAttr{}, active, evaluate);
  }

  SmallVector<sim::SimReturnOp> returns;
  evaluate->getParentOp()->walk(
      [&](sim::SimReturnOp returnOp) { returns.push_back(returnOp); });
  for (sim::SimReturnOp returnOp : returns) {
    OpBuilder returnBuilder(returnOp);
    cf::BranchOp::create(returnBuilder, returnOp.getLoc(), wait);
    returnOp.erase();
  }
  return outlined;
}

LogicalResult UnitLowering::addBranchDependencies(
    UnitLowering &nested, ArrayRef<Value> captures,
    const llvm::SetVector<Value> &dependencies,
    const llvm::DenseSet<Value> &branchLocals, Location location) {
  Block &entry = nested.function.getBody().front();
  // Do not clone loads into the fork's parent. The enclosing wait uses
  // the same guarded loads and selection rules as a non-forked read.
  for (auto [arg, capture] : llvm::zip(entry.getArguments(), captures))
    branchInputs[arg] = capture;
  branchInputs.insert(nested.branchInputs.begin(), nested.branchInputs.end());
  callWrites.insert(nested.callWrites.begin(), nested.callWrites.end());
  for (auto &[selection, targets] : nested.virtualInterfaceWrittenSelections)
    virtualInterfaceWrittenSelections[selection] = targets;
  interfaceReads.insert(nested.interfaceReads.begin(),
                        nested.interfaceReads.end());
  conditionalSelections.insert(nested.conditionalSelections.begin(),
                               nested.conditionalSelections.end());
  storedElements.insert(nested.storedElements.begin(),
                        nested.storedElements.end());
  materializedContainerSources.insert(
      nested.materializedContainerSources.begin(),
      nested.materializedContainerSources.end());
  implicitEventActivationLocals->insert(branchLocals.begin(),
                                        branchLocals.end());
  // The variable a view selects from: @* waits on the variables a statement
  // reads, not on the parts it selects (9.4.2.2).
  auto variable = [](Value value) {
    while (Operation *definition = value.getDefiningOp()) {
      if (!isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
               sim::SimRefSubelementOp, sim::SimRefArrayElementOp>(definition))
        break;
      value = definition->getOperand(0);
    }
    return value;
  };
  auto inParent = [&](Value value) -> FailureOr<Value> {
    if (Value capture = branchInputs.lookup(value))
      return capture;
    if (auto storage = value.getDefiningOp<sim::SimContextStorageOp>())
      return getVirtualInterfaceHandle(storage.getId(), storage.getType(),
                                       storage.getLoc());
    if (auto net = value.getDefiningOp<sim::SimContextNetOp>())
      return getVirtualInterfaceHandle(net.getId(), net.getType(),
                                       net.getLoc());
    if (value.getDefiningOp<sim::SimManagedWatchOp>() ||
        interfaceReads.contains(value))
      return value;
    return failure();
  };
  for (Value dependency : dependencies) {
    Value read = dependency;
    if (isa<sim::RefType, sim::NetType>(read.getType()))
      read = variable(read);
    // A variable declared in the branch does not exist at the wait, and one
    // declared in the statement is not on its list.
    if (branchLocals.contains(read) ||
        read.getDefiningOp<sim::SimRefAllocOp>())
      continue;
    FailureOr<Value> named = inParent(read);
    if (failed(named))
      return emitError(location)
                 << "@* cannot watch this variable in a fork branch",
             failure();
    if (implicitEventActivationLocals &&
        implicitEventActivationLocals->contains(variable(*named)))
      continue;
    observedDependencies->insert(*named);
  }
  return success();
}

void UnitLowering::inheritProceduralRegion(sim::SimFuncOp child) {
  if (function.getDomain() != sim::ExecutionDomain::Program &&
      (function.getEntryKind() == sim::EntryKind::Task ||
       function.getEntryKind() == sim::EntryKind::Function ||
       schedule::has<schedule::Field::InheritHome>(function)))
    schedule::set<schedule::Field::InheritHome>(child, builder.getUnitAttr());
}

LogicalResult UnitLowering::lowerFork(semantic::SVBlockStatementOp op) {
  Location location = getSemanticLocation(op);
  if (function.getEntryKind() == sim::EntryKind::Function &&
      op.getBlockKind() != semantic::SVStatementBlockKind::JoinNone) {
    emitError(location) << "a fork in a zero-time function must use join_none";
    return failure();
  }
  SmallVector<Operation *> contents = getChildren(op);
  SmallVector<Operation *> branches;
  if (contents.size() == 1 &&
      isa<semantic::SVStatementListOp>(contents.front()))
    branches = getChildren(contents.front());
  else
    branches = contents;

  // Declarations in the fork block are initialized in lexical order before
  // any child starts. Slang places them before the branch statements.
  while (!branches.empty() &&
         isa<semantic::SVVariableDeclStatementOp>(branches.front())) {
    if (failed(lowerVariableDeclaration(
            cast<semantic::SVVariableDeclStatementOp>(branches.front()))))
      return failure();
    branches.erase(branches.begin());
  }

  std::optional<uint64_t> blockEventTargetID;
  if (auto targetID = cov::get<cov::BlockEventTargetId>(op)) {
    if (!targetID.getValue().isStrictlyPositive())
      return op.emitError("coverage block-event target ID must be positive");
    blockEventTargetID = targetID.getValue().getZExtValue();
    emitCovergroupBlockEvent(*blockEventTargetID, /*eventKind=*/0, location);
  }

  uint64_t forkNode =
      op->getAttrOfType<IntegerAttr>("node_id")
          ? op->getAttrOfType<IntegerAttr>("node_id").getValue().getZExtValue()
          : nextForkOrdinal;
  SmallVector<Value> processes;
  for (auto [index, branch] : llvm::enumerate(branches)) {
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> outlined =
        outlineForkBranch(branch, forkNode, index, std::nullopt);
    if (failed(outlined))
      return failure();
    recordThreadOrigin(outlined->first, branch);
    processes.push_back(sim::SimSpawnOp::create(
                            builder, location, outlined->first.getSymNameAttr(),
                            outlined->second, ArrayAttr{}, ArrayAttr{})
                            .getProcess());
  }

  semantic::SVStatementBlockKind kind = op.getBlockKind();
  if (kind == semantic::SVStatementBlockKind::JoinNone || processes.empty()) {
    if (blockEventTargetID)
      emitCovergroupBlockEvent(*blockEventTargetID, /*eventKind=*/1, location);
    return success();
  }
  Block *continuation = addBlock();
  sim::JoinKind joinKind = kind == semantic::SVStatementBlockKind::JoinAny
                               ? sim::JoinKind::Any
                               : sim::JoinKind::All;
  sim::SimSuspendJoinOp::create(
      builder, location, joinKind, processes, processes.size(),
      schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, continuation);
  setCurrent(continuation);
  if (blockEventTargetID)
    emitCovergroupBlockEvent(*blockEventTargetID, /*eventKind=*/1, location);
  return success();
}

LogicalResult UnitLowering::lowerBlock(semantic::SVBlockStatementOp op) {
  auto path = op.getBlockPathAttr();
  SmallVector<Operation *> contents = getChildren(op);
  SmallVector<Operation *> sequentialContents = contents;
  if (op.getBlockKind() == semantic::SVStatementBlockKind::Sequential &&
      sequentialContents.size() == 1 &&
      isa<semantic::SVStatementListOp>(sequentialContents.front()))
    sequentialContents = getChildren(sequentialContents.front());
  auto lowerContents = [&](std::optional<uint64_t> blockEventTargetID =
                               std::nullopt) {
    // A statement block is a lexical scope. Keep bindings introduced by the
    // block (and bindings that shadow an outer declaration) from leaking into
    // the lowering of following statements. The values themselves remain in
    // SSA; only name resolution returns to the enclosing scope.
    llvm::StringMap<Value> enclosingValues = values;
    llvm::StringMap<Value> enclosingLValues = lvalues;
    llvm::scope_exit restoreBindings([&] {
      values = std::move(enclosingValues);
      lvalues = std::move(enclosingLValues);
    });
    if (op.getBlockKind() == semantic::SVStatementBlockKind::Sequential) {
      SmallVector<Operation *> statements = sequentialContents;
      while (!statements.empty() &&
             isa<semantic::SVVariableDeclStatementOp>(statements.front())) {
        if (failed(lowerVariableDeclaration(
                cast<semantic::SVVariableDeclStatementOp>(statements.front()))))
          return failure();
        statements.erase(statements.begin());
      }
      if (blockEventTargetID)
        emitCovergroupBlockEvent(*blockEventTargetID, /*eventKind=*/0,
                                 getSemanticLocation(op));
      return lowerSequence(statements);
    }
    return lowerFork(op);
  };
  if (!path) {
    bool entered = enterVPIStatementFrame(op);
    LogicalResult result = lowerContents();
    if (entered) {
      if (succeeded(result) &&
          (current->empty() ||
           !current->back().hasTrait<OpTrait::IsTerminator>()))
        emitVPIFrameLeaves(vpiFrameScopes.size() - 1, getSemanticLocation(op));
      vpiFrameScopes.pop_back();
    }
    return result;
  }

  // Slang represents a labeled concurrent assertion as a synthetic named
  // statement block. The label names the assertion instance for assertion
  // control; it is not a procedural `begin : name` activation and must not
  // remain entered while the assertion monitor waits forever on its clock.
  // An expect statement is no concurrent assertion: the thread that executes
  // it waits in the block, which a disable ends (IEEE 1800-2023 9.3.5, 16.17).
  if (auto assertion =
          dyn_cast_if_present<semantic::SVConcurrentAssertionStatementOp>(
              contents.size() == 1 ? contents.front() : nullptr);
      assertion &&
      op.getBlockKind() == semantic::SVStatementBlockKind::Sequential &&
      assertion.getAssertionKind() != semantic::SVAssertionKind::Expect)
    return lowerContents();

  // A label on an immediate assertion names that assertion, not an enclosing
  // procedural block. Preserve the prepared target identity on the assertion
  // so a later `disable label` can cancel its pending deferred report without
  // entering a dynamic control activation around the assertion statement.
  if (op.getBlockKind() == semantic::SVStatementBlockKind::Sequential &&
      contents.size() == 1 && isAssertionLabel(op) &&
      isa<semantic::SVImmediateAssertionStatementOp>(contents.front())) {
    auto targetID = sim::get<sim::metadata::ControlTargetId>(op);
    if (!targetID || !targetID.getValue().isStrictlyPositive())
      return emitError(getSemanticLocation(op))
                 << "labeled assertion has no prepared control ID",
             failure();
    sim::set<sim::metadata::AssertionControlTargetId>(contents.front(),
                                                      targetID);
    return lowerContents();
  }

  Location location = getSemanticLocation(op);
  auto targetIDAttr = sim::get<sim::metadata::ControlTargetId>(op);
  if (!targetIDAttr || !targetIDAttr.getValue().isStrictlyPositive()) {
    emitError(location) << "named block has no prepared control ID";
    return failure();
  }
  uint64_t targetID = targetIDAttr.getValue().getZExtValue();
  std::optional<uint64_t> blockEventTargetID;
  if (auto eventTarget = cov::get<cov::BlockEventTargetId>(op)) {
    if (!eventTarget.getValue().isStrictlyPositive())
      return op.emitError("coverage block-event target ID must be positive");
    blockEventTargetID = eventTarget.getValue().getZExtValue();
  }
  auto enter = sim::SimControlEnterOp::create(
      builder, location, builder.getI64IntegerAttr(targetID));
  Value activation = enter.getControl();
  Block *exit = addBlock();
  Operation *parent = op->getParentOp();
  // Timing controls, stacked or not, open no scope (9.4).
  while (isa_and_nonnull<semantic::SVTimedStatementOp>(parent))
    parent = parent->getParentOp();
  bool outermost = parent == function.getOperation();
  if (outermost)
    outermostScopeExit = exit;
  if (outermost && sim::has<sim::metadata::ExternalControlTarget>(op)) {
    if (externallyDisabledOutermostEnter)
      return emitError(location)
             << "procedure has multiple externally disabled outermost scopes";
    externallyDisabledOutermostEnter = enter;
    // The queue of the procedure uses the epoch that the disable advances.
    if (auto storage = sim::get<sim::metadata::AssertionEpochStorage>(op))
      proceduralAssertionEpoch = getAssertionEpoch(storage, location);
  }
  bool resumable = sim::has<sim::metadata::ResumableControlTarget>(op) &&
                   function.getEntryKind() != sim::EntryKind::Function &&
                   function.getEntryKind() != sim::EntryKind::Observer;
  if (resumable) {
    Block *body = addBlock();
    sim::SimControlBoundaryOp::create(
        builder, location, activation, ValueRange{},
        schedule::ContinuationSiteAttr{}, exit, body);
    setCurrent(body);
  } else if (hasVPIFrameInstrumentation() &&
             function.getEntryKind() == sim::EntryKind::Function) {
    Block *body = addBlock();
    sim::SimControlLocalBoundaryOp::create(builder, location, activation, exit,
                                           body);
    setCurrent(body);
  }
  const size_t vpiFrameDepth = vpiFrameScopes.size();
  bool enteredVPIFrame = enterVPIStatementFrame(op);
  controlScopes.push_back({path.getValue().str(), targetID, activation, exit,
                           blockEventTargetID, vpiFrameDepth});
  LogicalResult result = lowerContents(blockEventTargetID);
  controlScopes.pop_back();
  llvm::scope_exit popVPIFrame([&] {
    if (enteredVPIFrame)
      vpiFrameScopes.pop_back();
  });
  if (failed(result))
    return failure();
  if (current->empty() || !current->back().hasTrait<OpTrait::IsTerminator>()) {
    if (blockEventTargetID &&
        op.getBlockKind() == semantic::SVStatementBlockKind::Sequential)
      emitCovergroupBlockEvent(*blockEventTargetID, /*eventKind=*/1, location);
    if (enteredVPIFrame)
      emitVPIFrameLeaves(vpiFrameScopes.size() - 1, location);
    sim::SimControlLeaveOp::create(builder, location, activation);
    cf::BranchOp::create(builder, location, exit);
  }
  setCurrent(exit);
  return success();
}

LogicalResult UnitLowering::lowerDisable(semantic::SVDisableStatementOp op) {
  Location location = getSemanticLocation(op);
  auto path = op.getTargetPathAttr();
  if (!path) {
    unsupported(op) << " (unresolved disable target)";
    return failure();
  }
  auto targetIDAttr = sim::get<sim::metadata::ControlTargetId>(op);
  if (!targetIDAttr || !targetIDAttr.getValue().isStrictlyPositive()) {
    emitError(location) << "disable has no prepared control ID";
    return failure();
  }
  uint64_t targetID = targetIDAttr.getValue().getZExtValue();
  bool hierarchical = op.getIsHierarchical();
  // IEEE 1800-2023 9.6.2: disabling a block inside a task, by any name,
  // disables it in all concurrent executions of the task, and a block that
  // several fork children run at once is disabled in each of them. A
  // process runs its own blocks one at a time, and disabling a block that
  // called a function is undefined: there the innermost activation is meant.
  bool taskOrFork = function.getEntryKind() == sim::EntryKind::Task ||
                    function.getEntryKind() == sim::EntryKind::Fork;
  bool allExecutions = hierarchical || taskOrFork;
  // IEEE 1800-2023 16.4.4: only a disable of a procedure's outermost scope
  // flushes its deferred assertion reports (see Prepare).
  bool outermostScope = sim::has<sim::metadata::OutermostScopeDisable>(op);
  // IEEE 1800-2023 16.14.6.4: disabling a procedural concurrent assertion, or
  // the outermost scope of its procedure, clears its pending instances; its
  // matured attempts are unaffected.
  if (auto storage = sim::get<sim::metadata::AssertionEpochStorage>(op)) {
    Value epoch = getAssertionEpoch(storage, location);
    Value current = sim::SimRefLoadOp::create(builder, location,
                                              builder.getI64Type(), epoch);
    Value one = arith::ConstantOp::create(
        builder, location, builder.getI64Type(), builder.getI64IntegerAttr(1));
    Value next = arith::AddIOp::create(builder, location, current, one);
    sim::SimRefStoreOp::create(builder, location, next, epoch);
  }
  if (llvm::is_contained(llvm::make_second_range(proceduralAssertionLabels),
                         path.getValue()))
    return success();
  auto assertion = assertionControlIDs.find(path.getValue());
  if (assertion != assertionControlIDs.end() && assertion->second == targetID) {
    sim::SimControlDisableOp::create(
        builder, location, builder.getI64IntegerAttr(targetID), Value{},
        builder.getBoolAttr(hierarchical));
    return success();
  }
  // Disabling a block or task that holds the expect statement jumps out of its
  // action, which leaves the region of the action.
  if (!expectActions.empty()) {
    const ExpectAction &action = expectActions.back();
    auto ownTarget = sim::get<sim::metadata::ControlTargetId>(function);
    bool leavesTask = function.getEntryKind() == sim::EntryKind::Task &&
                      ownTarget && ownTarget.getValue() == targetID;
    if (leavesTask ||
        llvm::any_of(ArrayRef(controlScopes).take_front(action.controlDepth),
                     [&](const ControlScope &scope) {
                       return scope.targetID == targetID;
                     }))
      moveToRegion(action.monitorProcess, {}, location);
  }
  if (hasVPIFrameInstrumentation()) {
    Value lexicalActivation;
    if (!hierarchical)
      for (const ControlScope &scope : llvm::reverse(controlScopes))
        if (scope.path == path.getValue()) {
          lexicalActivation = scope.activation;
          break;
        }
    // An out-of-scope exact name denotes all live occurrences. A lexical
    // source inside this activation can select its actual control token.
    bool all =
        allExecutions ||
        (!lexicalActivation && !inheritedControlIDs.contains(path.getValue()));
    auto disable = sim::SimControlDisableSelectedOp::create(
        builder, location, builder.getI64IntegerAttr(targetID),
        all ? Value{} : lexicalActivation, builder.getBoolAttr(all));
    disable.setOutermostScope(outermostScope);
    Value selected = disable.getSelected();
    Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
    Value unaffected = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, selected, zero);
    Block *continuation = addBlock();
    Block *dispatch = addBlock();
    cf::CondBranchOp::create(builder, location, unaffected, continuation,
                             dispatch);
    setCurrent(dispatch);
    for (const ControlScope &scope : llvm::reverse(controlScopes)) {
      if (scope.targetID != targetID)
        continue;
      Value matches = sim::SimControlMatchOp::create(
          builder, location, selected, scope.activation);
      Block *leave = addBlock();
      Block *next = addBlock();
      cf::CondBranchOp::create(builder, location, matches, leave, next);
      setCurrent(leave);
      sim::SimVPIFrameObservationEndOp::create(
          builder, location, getVPIObservedRefs(scope.vpiFrameDepth));
      auto branch = cf::BranchOp::create(builder, location, scope.exit);
      if (scope.exit == outermostScopeExit)
        outermostScopeDisables.push_back(branch);
      setCurrent(next);
    }
    if (function.getEntryKind() == sim::EntryKind::Function) {
      if (failed(emitFunctionReturn(location, std::nullopt, false,
                                    /*emitBlockEventEnd=*/false)))
        return failure();
      builder.setInsertionPoint(current->getTerminator());
      sim::SimControlNonlocalExitOp::create(
          builder, location, builder.getI64IntegerAttr(targetID), selected);
    } else {
      sim::SimVPIFrameObservationEndOp::create(builder, location,
                                               getVPIObservedRefs());
      sim::SimReturnOp::create(builder, location, ValueRange{});
    }
    setCurrent(continuation);
    return success();
  }
  for (const ControlScope &scope : llvm::reverse(controlScopes)) {
    if (scope.path == path.getValue()) {
      // Every activation is disabled. A task that reaches itself again,
      // directly or in a fork child, may hold an older one than this
      // scope's. The exit below leaves only this scope; with an older one
      // selected this code ends, and the runtime resumes the activation that
      // owns it or has killed this fork child.
      if (taskOrFork) {
        auto disable = sim::SimControlDisableSelectedOp::create(
            builder, location, builder.getI64IntegerAttr(targetID), Value{},
            builder.getBoolAttr(true));
        disable.setOutermostScope(outermostScope);
        Value matches = sim::SimControlMatchOp::create(
            builder, location, disable.getSelected(), scope.activation);
        Block *leave = addBlock();
        Block *abandon = addBlock();
        cf::CondBranchOp::create(builder, location, matches, leave, abandon);
        setCurrent(abandon);
        sim::SimReturnOp::create(builder, location, ValueRange{});
        setCurrent(leave);
        auto branch = cf::BranchOp::create(builder, location, scope.exit);
        if (scope.exit == outermostScopeExit)
          outermostScopeDisables.push_back(branch);
        setCurrent(addBlock());
        return success();
      }
      sim::SimControlDisableOp::create(
          builder, location, builder.getI64IntegerAttr(targetID),
          hierarchical ? Value{} : scope.activation,
          builder.getBoolAttr(hierarchical))
          .setOutermostScope(outermostScope);
      if (hasVPIFrameInstrumentation())
        sim::SimVPIFrameObservationEndOp::create(
            builder, location, getVPIObservedRefs(scope.vpiFrameDepth));
      auto branch = cf::BranchOp::create(builder, location, scope.exit);
      if (scope.exit == outermostScopeExit)
        outermostScopeDisables.push_back(branch);
      setCurrent(addBlock());
      return success();
    }
  }

  if (inheritedControlIDs.contains(path.getValue())) {
    sim::SimControlDisableOp::create(
        builder, location, builder.getI64IntegerAttr(targetID), Value{},
        builder.getBoolAttr(allExecutions))
        .setOutermostScope(outermostScope);
    if (hasVPIFrameInstrumentation())
      sim::SimVPIFrameObservationEndOp::create(builder, location,
                                               getVPIObservedRefs());
    sim::SimReturnOp::create(builder, location, ValueRange{});
    setCurrent(addBlock());
    return success();
  }

  // A resolved target outside the lexical activation stack is hierarchical:
  // disable every live activation of that exact elaborated block identity.
  sim::SimControlDisableOp::create(builder, location,
                                   builder.getI64IntegerAttr(targetID), Value{},
                                   builder.getBoolAttr(true))
      .setOutermostScope(outermostScope);
  if (function.getEntryKind() == sim::EntryKind::Task ||
      function.getEntryKind() == sim::EntryKind::Function) {
    // IEEE 1800-2023 9.6.2: a task that disables itself ends this activation
    // as well, which the runtime has already dropped from the control stack.
    auto ownTarget = sim::get<sim::metadata::ControlTargetId>(function);
    bool disablesSelf = function.getEntryKind() == sim::EntryKind::Task &&
                        ownTarget && ownTarget.getValue() == targetID;
    Value escape =
        disablesSelf
            ? arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true))
                  .getResult()
            : sim::SimControlEscapePendingOp::create(builder, location)
                  .getResult();
    Block *abandon = addBlock();
    Block *continuation = addBlock();
    cf::CondBranchOp::create(builder, location, escape, abandon, ValueRange{},
                             continuation, ValueRange{});
    setCurrent(abandon);
    if (function.getEntryKind() == sim::EntryKind::Function) {
      if (failed(emitFunctionReturn(location, std::nullopt, false,
                                    /*emitBlockEventEnd=*/false)))
        return failure();
      builder.setInsertionPoint(current->getTerminator());
      sim::SimControlNonlocalExitOp::create(
          builder, location, builder.getI64IntegerAttr(targetID), Value{});
    } else {
      // A nonlocal exit discards this task activation. In particular it must
      // neither copy output/inout formals nor leave controls that the runtime
      // has already unwound through the target boundary.
      if (hasVPIFrameInstrumentation())
        sim::SimVPIFrameObservationEndOp::create(builder, location,
                                                 getVPIObservedRefs());
      sim::SimControlNonlocalExitOp::create(
          builder, location, builder.getI64IntegerAttr(targetID), Value{});
      sim::SimReturnOp::create(builder, location, ValueRange{});
    }
    setCurrent(continuation);
  } else if (function.getEntryKind() == sim::EntryKind::Fork) {
    // IEEE 1800-2023 9.6.2, 9.7: a fork child inherits the activations of the
    // process that forked it. Disabling one of them, such as the task that
    // forked it, kills this child too, which ends here.
    Value escape = sim::SimControlEscapePendingOp::create(builder, location);
    Block *abandon = addBlock();
    Block *continuation = addBlock();
    cf::CondBranchOp::create(builder, location, escape, abandon, ValueRange{},
                             continuation, ValueRange{});
    setCurrent(abandon);
    if (hasVPIFrameInstrumentation())
      sim::SimVPIFrameObservationEndOp::create(builder, location,
                                               getVPIObservedRefs());
    sim::SimReturnOp::create(builder, location, ValueRange{});
    setCurrent(continuation);
  }
  return success();
}

} // namespace talos::simlowering
