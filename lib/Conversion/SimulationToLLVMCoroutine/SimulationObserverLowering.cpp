//===- SimulationObserverLowering.cpp - Native observer lowering ----------===//

#include "../SimulationToSchedule/NativeStaticWait.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos::detail {
namespace {

LogicalResult makeNativeObserverThunk(ModuleOp module,
                                      LLVM::LLVMFuncOp evaluator,
                                      uint32_t resultWidth, bool fourState) {
  MLIRContext *context = module.getContext();
  Location location = evaluator.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = IntegerType::get(context, 32);
  Type i64 = IntegerType::get(context, 64);
  Type i192 = IntegerType::get(context, 192);
  ArrayRef<Type> inputs = evaluator.getFunctionType().getParams();
  if (inputs.empty() || inputs.front() != pointer || resultWidth == 0)
    return evaluator.emitError("observer evaluator has an invalid native ABI");
  uint32_t captureCount = inputs.size() - 1;
  // Stable handles and values of 64 bits are i64, argument refs i192, and
  // narrower value captures (TALOS_RT_OBSERVER_CAPTURE_VALUE) their own width.
  if (!llvm::all_of(inputs.drop_front(), [&](Type type) {
        auto integer = dyn_cast<IntegerType>(type);
        return integer && (integer.getWidth() <= 64 || type == i192);
      }))
    return evaluator.emitError("observer captures must lower to stable "
                               "handles, argument refs or values");
  unsigned expectedResults = fourState ? 2 : 1;
  SmallVector<Type> results;
  Type returnType = evaluator.getFunctionType().getReturnType();
  if (auto aggregate = dyn_cast<LLVM::LLVMStructType>(returnType))
    llvm::append_range(results, aggregate.getBody());
  else if (!isa<LLVM::LLVMVoidType>(returnType))
    results.push_back(returnType);
  unsigned resultCount = results.size();
  bool returnsStatus = resultCount == expectedResults + 1;
  if (resultCount != expectedResults && !returnsStatus)
    return evaluator.emitError(
        "observer result plane count does not match its descriptor");
  for (Type type : ArrayRef<Type>(results).take_front(expectedResults)) {
    auto integer = dyn_cast<IntegerType>(type);
    auto floating = dyn_cast<FloatType>(type);
    if ((!integer && !floating) ||
        (integer ? integer.getWidth() : floating.getWidth()) != resultWidth)
      return evaluator.emitError(
          "observer result plane width does not match its descriptor");
  }

  OpBuilder builder(module.getContext());
  std::string thunkName = (evaluator.getSymName() + ".__talos_observer").str();
  auto thunk = module.lookupSymbol<LLVM::LLVMFuncOp>(thunkName);
  if (!thunk)
    return evaluator.emitError(
        "native observer thunk declaration was not materialized");
  if (!thunk.getBody().empty())
    return evaluator.emitError("native observer thunk is defined twice");
  Block *entry = thunk.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  SmallVector<Value> arguments{entry->getArgument(0)};
  Value captures = entry->getArgument(1);
  for (uint32_t index = 0; index != captureCount; ++index) {
    Type input = inputs[index + 1];
    Value argument = LLVM::LoadOp::create(
        builder, location, input == i192 ? i192 : i64,
        byteGEP(builder, location, captures,
                uint64_t{index} * sizeof(talos_rt_computed_capture_v1)),
        8);
    if (input != i192 && input != i64)
      argument = LLVM::TruncOp::create(builder, location, input, argument);
    arguments.push_back(argument);
  }
  auto call = LLVM::CallOp::create(
      builder, location, TypeRange{returnType},
      SymbolRefAttr::get(context, evaluator.getSymName()), arguments);
  auto resultAt = [&](unsigned index) -> Value {
    if (resultCount == 1)
      return call.getResult();
    return LLVM::ExtractValueOp::create(
        builder, location, results[index], call.getResult(),
        ArrayRef<int64_t>{static_cast<int64_t>(index)});
  };
  uint32_t limbs = static_cast<uint32_t>((uint64_t{resultWidth} + 63) / 64);
  Value zero = llvmConstant(builder, location, i64, 0);
  for (uint32_t index = 0; index != limbs; ++index) {
    LLVM::StoreOp::create(
        builder, location, zero,
        byteGEP(builder, location, entry->getArgument(3), uint64_t{index} * 8),
        8);
    LLVM::StoreOp::create(
        builder, location, zero,
        byteGEP(builder, location, entry->getArgument(4), uint64_t{index} * 8),
        8);
  }
  LLVM::StoreOp::create(builder, location, resultAt(0), entry->getArgument(3),
                        1);
  if (fourState)
    LLVM::StoreOp::create(builder, location, resultAt(1), entry->getArgument(4),
                          1);
  Value status = returnsStatus ? resultAt(expectedResults)
                               : llvmConstant(builder, location, i32, 0);
  LLVM::ReturnOp::create(builder, location, status);
  return success();
}

} // namespace

Operation *getConvertedObserverBinding(Value value) {
  return value.getDefiningOp<schedule::NativeObserverOp>();
}

uint32_t getConvertedObserverCaptureCount(Operation *binding) {
  return cast<schedule::NativeObserverOp>(binding).getCaptureCount();
}

Operation::operand_range getConvertedObserverCaptures(Operation *binding) {
  return binding->getOperands().take_front(
      getConvertedObserverCaptureCount(binding));
}

Operation::operand_range getConvertedObserverDependencies(Operation *binding) {
  return binding->getOperands().drop_front(
      getConvertedObserverCaptureCount(binding));
}

LogicalResult serializeComputedObserverRecord(
    Operation *operation, ArrayRef<Operation *> bindings,
    ArrayRef<ValueRange> initialPlanes, ArrayRef<int32_t> edges,
    ArrayRef<int32_t> conditionIndices, Value wait, uint64_t waitSize,
    OpBuilder &builder, SmallVectorImpl<Operation *> &observerBindings) {
  Location location = operation->getLoc();
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  if (edges.empty() || edges.size() > UINT32_MAX)
    return operation->emitError(
        "computed observer primary count exceeds runtime ABI limit");
  uint32_t primaryCount = static_cast<uint32_t>(edges.size());
  if (initialPlanes.size() != primaryCount ||
      conditionIndices.size() != primaryCount ||
      bindings.size() < primaryCount || bindings.size() > UINT32_MAX)
    return operation->emitError("malformed computed observer list");
  uint32_t observerCount = static_cast<uint32_t>(bindings.size());

  uint64_t captureCountWide = 0;
  uint64_t dependencyCountWide = 0;
  uint64_t previousLimbsWide = 0;
  SmallVector<uint32_t> widths;
  for (auto [index, binding] : llvm::enumerate(bindings)) {
    uint64_t captures = getConvertedObserverCaptureCount(binding);
    uint64_t dependencies = getConvertedObserverDependencies(binding).size();
    if (captures > UINT32_MAX - captureCountWide ||
        dependencies > UINT32_MAX - dependencyCountWide)
      return binding->emitOpError(
          "converted observer count exceeds runtime ABI count fields");
    captureCountWide += captures;
    dependencyCountWide += dependencies;
    auto width =
        ::talos::schedule::get<::talos::schedule::Field::NativeObserverWidth>(
            binding);
    auto fourState = ::talos::schedule::get<
        ::talos::schedule::Field::NativeObserverFourState>(binding);
    if (!width || !fourState || width.getValue().isNegative() ||
        width.getValue().isZero() || width.getValue().getActiveBits() > 32)
      return binding->emitOpError(
          "missing or invalid converted observer metadata");
    widths.push_back(static_cast<uint32_t>(width.getValue().getZExtValue()));
    if (index < primaryCount) {
      uint64_t limbs = (uint64_t{widths.back()} + 63) / 64;
      if (limbs > UINT32_MAX - previousLimbsWide)
        return binding->emitOpError(
            "computed observer history exceeds runtime ABI limb count");
      previousLimbsWide += limbs;
    }
  }
  uint32_t captureCount = static_cast<uint32_t>(captureCountWide);
  uint32_t dependencyCount = static_cast<uint32_t>(dependencyCountWide);
  uint32_t previousLimbs = static_cast<uint32_t>(previousLimbsWide);

  uint64_t observersOffset = sizeof(talos_rt_computed_wait_record_v1);
  uint64_t capturesOffset =
      observersOffset +
      uint64_t{observerCount} * sizeof(talos_rt_computed_observer_v1);
  uint64_t dependenciesOffset =
      capturesOffset +
      uint64_t{captureCount} * sizeof(talos_rt_computed_capture_v1);
  uint64_t clausesOffset =
      dependenciesOffset +
      uint64_t{dependencyCount} * sizeof(talos_rt_computed_dependency_v1);
  uint64_t previousValueOffset =
      clausesOffset +
      uint64_t{primaryCount} * sizeof(talos_rt_computed_clause_v1);
  uint64_t totalSize =
      previousValueOffset + uint64_t{previousLimbs} * sizeof(uint64_t) * 2;
  if (totalSize > UINT32_MAX)
    return operation->emitError(
        "computed observer record exceeds runtime ABI offset fields");
  if (totalSize > waitSize)
    return operation->emitError(
        "computed observer wait exceeds its canonical frame field");

  auto storeI32 = [&](uint64_t offset, uint32_t value) {
    storeAt(builder, location, wait, offset,
            llvmConstant(builder, location, i32, value), 4);
  };
  auto storeI64 = [&](uint64_t offset, uint64_t value) {
    storeAt(builder, location, wait, offset,
            llvmConstant(builder, location, i64, value), 8);
  };
  storeI32(0, TALOS_RT_VERSION);
  storeI32(4, TALOS_RT_SUSPEND_OBSERVER);
  storeI32(8, computedWaitFlags(operation));
  storeI32(12, primaryCount);
  storeI32(16, observerCount);
  storeI32(20, captureCount);
  storeI32(24, dependencyCount);
  storeI32(28, previousLimbs);
  storeI64(32, observersOffset);
  storeI64(40, capturesOffset);
  storeI64(48, dependenciesOffset);
  storeI64(56, clausesOffset);
  storeI64(64, previousValueOffset);
  storeI64(72, 0);
  storeI64(80, totalSize);
  storeI64(88, 0);

  uint32_t captureCursor = 0;
  uint32_t dependencyCursor = 0;
  uint32_t previousCursor = 0;
  llvm::SetVector<Operation *> uniqueBindings;
  for (auto [index, binding] : llvm::enumerate(bindings)) {
    auto observerID =
        ::talos::schedule::get<::talos::schedule::Field::NativeObserverId>(
            binding);
    auto dependencyKinds =
        ::talos::schedule::get<::talos::schedule::Field::NativeDependencyKinds>(
            binding);
    auto dependencyWidths = ::talos::schedule::get<
        ::talos::schedule::Field::NativeDependencyWidths>(binding);
    auto dependencyCaptureIndices = ::talos::schedule::get<
        ::talos::schedule::Field::NativeDependencyCaptureIndices>(binding);
    if (!observerID || !dependencyKinds || !dependencyWidths ||
        !dependencyCaptureIndices ||
        static_cast<size_t>(dependencyKinds.size()) !=
            getConvertedObserverDependencies(binding).size() ||
        static_cast<size_t>(dependencyWidths.size()) !=
            getConvertedObserverDependencies(binding).size() ||
        static_cast<size_t>(dependencyCaptureIndices.size()) !=
            getConvertedObserverDependencies(binding).size())
      return binding->emitOpError(
          "has malformed converted dependency metadata");
    uint64_t entry =
        observersOffset + index * sizeof(talos_rt_computed_observer_v1);
    storeI64(entry, observerID.getValue().getZExtValue());
    storeI32(entry + 8, captureCursor);
    storeI32(entry + 12, getConvertedObserverCaptureCount(binding));
    storeI32(entry + 16, dependencyCursor);
    storeI32(entry + 20, getConvertedObserverDependencies(binding).size());
    storeI32(entry + 24, index < primaryCount
                             ? static_cast<uint32_t>(previousValueOffset +
                                                     uint64_t{previousCursor} *
                                                         sizeof(uint64_t) * 2)
                             : UINT32_MAX);
    storeI32(entry + 28, 0);
    const uint32_t observerCaptureBegin = captureCursor;
    for (Value capture : getConvertedObserverCaptures(binding)) {
      uint64_t captureOffset =
          capturesOffset +
          uint64_t{captureCursor++} * sizeof(talos_rt_computed_capture_v1);
      auto integer = dyn_cast<IntegerType>(capture.getType());
      if (!integer || (integer.getWidth() != 64 && integer.getWidth() != 192))
        return binding->emitOpError(
            "converted capture is neither a stable handle nor argument ref");
      storeAt(builder, location, wait, captureOffset, capture, 8);
      if (integer.getWidth() == 64) {
        storeI64(captureOffset + 8, 0);
        storeI64(captureOffset + 16, 0);
      }
      storeI64(captureOffset + 24, 0);
    }
    for (auto [dependencyIndex, dependency] :
         llvm::enumerate(getConvertedObserverDependencies(binding))) {
      uint64_t dependencyOffset =
          dependenciesOffset + uint64_t{dependencyCursor++} *
                                   sizeof(talos_rt_computed_dependency_v1);
      int32_t captureIndex = dependencyCaptureIndices[dependencyIndex];
      if (dependencyKinds[dependencyIndex] ==
          TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF) {
        if (captureIndex < 0 || static_cast<uint32_t>(captureIndex) >=
                                    getConvertedObserverCaptureCount(binding))
          return binding->emitOpError(
              "argument-ref dependency has an invalid capture index");
        storeI64(dependencyOffset,
                 observerCaptureBegin + static_cast<uint32_t>(captureIndex));
      } else {
        if (captureIndex != -1)
          return binding->emitOpError(
              "non-argument dependency names an argument-ref capture");
        storeAt(builder, location, wait, dependencyOffset,
                asI64(builder, location, dependency), 8);
      }
      storeI32(dependencyOffset + 8, dependencyKinds[dependencyIndex]);
      storeI32(dependencyOffset + 12, dependencyWidths[dependencyIndex]);
    }
    if (index < primaryCount)
      previousCursor += (uint64_t{widths[index]} + 63) / 64;
    uniqueBindings.insert(binding);
  }
  llvm::append_range(observerBindings, uniqueBindings);

  bool levelTrue =
      ::talos::schedule::has<
          ::talos::schedule::Field::ConcurrentCancelLevelTrue>(operation) ||
      ::talos::schedule::has<
          ::talos::schedule::Field::ConcurrentAbortLevelTrue>(operation);
  uint32_t clauseFlags =
      (levelTrue ? TALOS_RT_COMPUTED_CLAUSE_LEVEL_TRUE : 0) |
      (::talos::schedule::has<::talos::schedule::Field::ConditionWait>(
           operation)
           ? TALOS_RT_COMPUTED_CLAUSE_CONDITION
           : 0);
  auto blockClauses =
      ::talos::schedule::get<::talos::schedule::Field::BlockEventClauses>(
          operation);
  bool blockEventPending =
      ::talos::schedule::has<::talos::schedule::Field::BlockEventPending>(
          operation);
  auto blockEventFlags = [&](uint32_t index) -> uint32_t {
    if (!blockClauses || !llvm::is_contained(blockClauses.asArrayRef(),
                                             static_cast<int32_t>(index)))
      return 0;
    return TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT |
           (blockEventPending ? TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT_PENDING
                              : 0);
  };

  for (uint32_t index = 0; index != primaryCount; ++index) {
    uint64_t clause =
        clausesOffset + uint64_t{index} * sizeof(talos_rt_computed_clause_v1);
    int32_t conditionIndex = conditionIndices[index];
    storeI32(clause, index);
    storeI32(clause + 4,
             conditionIndex < 0
                 ? TALOS_RT_OBSERVER_CONDITION_NONE
                 : primaryCount + static_cast<uint32_t>(conditionIndex));
    storeI32(clause + 8, edges[index]);
    storeI32(clause + 12,
             (::talos::schedule::has<::talos::schedule::Field::EventPrimary>(
                  bindings[index])
                  ? TALOS_RT_COMPUTED_CLAUSE_EVENT_PRIMARY
                  : clauseFlags) |
                 blockEventFlags(index));
  }
  for (uint32_t limb = 0; limb != previousLimbs * 2; ++limb)
    storeI64(previousValueOffset + uint64_t{limb} * 8, 0);
  previousCursor = 0;
  for (uint32_t index = 0; index != primaryCount; ++index) {
    ValueRange planes = initialPlanes[index];
    if (planes.empty() || planes.size() > 2)
      return operation->emitError(
          "computed observer initial plane list is malformed");
    storeAt(builder, location, wait,
            previousValueOffset + uint64_t{previousCursor} * 16, planes.front(),
            1);
    if (planes.size() == 2)
      storeAt(builder, location, wait,
              previousValueOffset + uint64_t{previousCursor} * 16 +
                  ((uint64_t{widths[index]} + 63) / 64) * 8,
              planes[1], 1);
    previousCursor += (uint64_t{widths[index]} + 63) / 64;
  }
  return success();
}

LogicalResult
serializeComputedObserverWait(Operation *operation, Value wait,
                              uint64_t waitSize, OpBuilder &builder,
                              SmallVectorImpl<Operation *> &observerBindings) {
  auto observe = dyn_cast<schedule::NativeSuspendObserveOp>(operation);
  if (!observe)
    return operation->emitError("expected an observer suspension");
  const uint32_t primaryCount = observe.getEdges().size();
  auto planeCounts = ::talos::schedule::get<
      ::talos::schedule::Field::NativeInitialPlaneCounts>(operation);
  auto conditionBegin = ::talos::schedule::get<
      ::talos::schedule::Field::NativeConditionOperandBegin>(operation);
  if (!planeCounts || planeCounts.size() != primaryCount || !conditionBegin)
    return operation->emitError("missing converted observer operand metadata");
  SmallVector<Operation *> bindings;
  for (uint32_t index = 0; index != primaryCount; ++index) {
    Operation *binding =
        getConvertedObserverBinding(operation->getOperand(index));
    if (!binding)
      return operation->emitError(
          "primary observer token is not produced by observer.bind");
    bindings.push_back(binding);
  }
  uint64_t conditionOperand = conditionBegin.getValue().getZExtValue();
  for (uint32_t index = 0; index != observe.getConditionCount(); ++index) {
    if (conditionOperand + index >= operation->getNumOperands())
      return operation->emitError("condition observer list is truncated");
    Operation *binding = getConvertedObserverBinding(
        operation->getOperand(conditionOperand + index));
    if (!binding)
      return operation->emitError(
          "condition observer token is not produced by observer.bind");
    bindings.push_back(binding);
  }
  SmallVector<ValueRange> initialPlanes;
  uint64_t cursor = primaryCount;
  for (int32_t count : planeCounts.asArrayRef()) {
    if (count <= 0 || count > 2 ||
        static_cast<uint64_t>(count) > operation->getNumOperands() - cursor)
      return operation->emitError(
          "computed observer initial plane list is malformed");
    initialPlanes.push_back(
        operation->getOperands().slice(cursor, static_cast<uint64_t>(count)));
    cursor += static_cast<uint64_t>(count);
  }
  return serializeComputedObserverRecord(
      operation, bindings, initialPlanes, observe.getEdges(),
      observe.getConditionIndices(), wait, waitSize, builder, observerBindings);
}

LogicalResult materializeNativeObserverThunks(ModuleOp module) {
  SmallVector<LLVM::LLVMFuncOp> evaluators;
  ::talos::detail::walkNativeFunctions<LLVM::LLVMFuncOp>(
      module, [&](LLVM::LLVMFuncOp function) {
        if (native::has<native::ObserverWidth>(function))
          evaluators.push_back(function);
      });
  for (LLVM::LLVMFuncOp evaluator : evaluators) {
    auto width = native::get<native::ObserverWidth>(evaluator);
    auto fourState = native::get<native::ObserverFourState>(evaluator);
    if (!width || !fourState ||
        failed(makeNativeObserverThunk(
            module, evaluator,
            static_cast<uint32_t>(width.getValue().getZExtValue()),
            fourState.getValue())))
      return failure();
  }
  return success();
}

} // namespace talos::detail
