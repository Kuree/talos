//===- BytecodeManagedReferenceEncoding.cpp - Managed reference encoding -===//

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"

using namespace mlir;

namespace talos::bytecode {

std::optional<LogicalResult>
Encoder::encodeManagedReferenceOperation(FunctionPlan &plan,
                                         Operation *operation) {
  if (isa<sim::SimManagedNullOp, sim::SimManagedWatchNullOp>(operation)) {
    uint32_t destination = reg(plan, operation->getResult(0));
    emit({Constant, 0, destination, 0, 0, 0, 0,
          addZeroConstant(plan.layouts[destination])});
    return success();
  }
  if (auto op = dyn_cast<sim::SimManagedIsNullOp>(operation)) {
    uint32_t input = reg(plan, op.getInput());
    uint32_t zero = addZeroConstant(plan.layouts[input]);
    uint32_t constant = temporary(plan, op.getInput().getType());
    if (constant == kInvalidRegister)
      return failure();
    emit({Constant, 0, constant, 0, 0, 0, 0, zero});
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getResult()), input,
          constant});
    return success();
  }
  if (auto op = dyn_cast<sim::SimSemaphoreEqualOp>(operation)) {
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getEqual()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimMailboxEqualOp>(operation)) {
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getEqual()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimReferencePathIndexOp>(operation)) {
    SmallVector<Value> inputs{op.getContainer(), op.getIndex()};
    if (op.getOwnerReference())
      inputs.push_back(op.getOwnerReference());
    return emitIntrinsic(plan, kIntrinsicReferencePathIndex, inputs,
                         {op.getResult()});
  }
  if (auto op = dyn_cast<sim::SimReferencePathStringCharacterOp>(operation))
    return emitIntrinsic(
        plan, kIntrinsicReferencePathStringCharacter,
        {op.getString(), op.getIndex(), op.getOwnerReference()},
        {op.getResult()});
  auto encodeAggregateProjection = [&](auto op) -> LogicalResult {
    using Op = decltype(op);
    uint64_t ownerWidth, ownerSize;
    bool ownerFourState;
    if constexpr (std::is_same_v<Op, sim::SimReferencePathAggregateSliceOp>) {
      ownerWidth = op.getOwnerBitWidth();
      ownerSize = op.getOwnerPlaneSize();
      ownerFourState = op.getOwnerFourState();
    } else {
      Type ownerType = op.getOwnerReference().getType().getElementType();
      auto storage = getManagedValueStorage(ownerType, dataLayout);
      auto width = simulationWidth(ownerType);
      if (failed(storage) || !width)
        return op.emitOpError("aggregate owner has no bytecode layout");
      ownerWidth = *width;
      ownerSize = storage->planeSize;
      ownerFourState = storage->fourState;
    }
    SmallVector<uint8_t> traceSlots;
    for (auto [offset, kind] :
         llvm::zip_equal(op.getTraceOffsets(), op.getTraceKinds())) {
      append64(traceSlots, static_cast<uint64_t>(offset));
      append32(traceSlots, static_cast<uint32_t>(kind));
      append32(traceSlots, 0);
    }
    uint32_t index;
    uint64_t left, right, span;
    if constexpr (std::is_same_v<Op, sim::SimReferencePathAggregateSliceOp>) {
      index = emitU64Constant(plan, op.getBitOffset());
      left = 0;
      right = ownerWidth - 1;
      span = 1;
    } else {
      index = reg(plan, op.getIndex());
      left = op.getLeft();
      right = op.getRight();
      span = op.getElementSpan();
    }
    return emitIntrinsicRegisters(
        plan, kIntrinsicReferencePathAggregateElement,
        {reg(plan, op.getOwnerReference()), index, emitU64Constant(plan, left),
         emitU64Constant(plan, right), emitU64Constant(plan, span),
         emitU64Constant(plan, ownerWidth), emitU64Constant(plan, ownerSize),
         emitU64Constant(plan, ownerFourState),
         emitU64Constant(plan, op.getTypeId()),
         emitU64Constant(plan, static_cast<uint32_t>(op.getElementKind())),
         emitU64Constant(plan, static_cast<uint32_t>(op.getElementFlags())),
         emitU64Constant(plan, op.getValueSize()),
         emitU64Constant(plan, op.getAlignment()),
         emitU64Constant(plan, op.getBitWidth()),
         emitBytesConstant(plan, traceSlots)},
        {reg(plan, op.getResult())});
  };
  if (auto op = dyn_cast<sim::SimReferencePathAggregateElementOp>(operation))
    return encodeAggregateProjection(op);
  if (auto op = dyn_cast<sim::SimReferencePathAggregateSliceOp>(operation))
    return encodeAggregateProjection(op);
  if (auto op = dyn_cast<sim::SimReferencePathAssocOp>(operation))
    return emitIntrinsic(plan, kIntrinsicReferencePathAssoc,
                         {op.getArray(), op.getKey(), op.getOwnerReference()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimArgumentRefFromPathOp>(operation))
    return emitIntrinsic(plan, kIntrinsicArgumentRefFromPath, {op.getInput()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimArgumentRefRetypeOp>(operation)) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
    return success();
  }
  auto encodeRealSpans = [&](ArrayRef<sim::RealFieldSpan> spans,
                             SmallVectorImpl<uint32_t> &inputs) {
    for (const sim::RealFieldSpan &span : spans) {
      uint64_t meta = (static_cast<uint64_t>(span.repeatCount) << 32) |
                      (static_cast<uint64_t>(span.flags) << 16) | span.bitWidth;
      inputs.push_back(emitU64Constant(plan, span.bitOffset));
      inputs.push_back(emitU64Constant(plan, span.bitStride));
      inputs.push_back(emitU64Constant(plan, meta));
    }
  };
  // Automatic storage is released after its last use, so a reference held
  // through an argument reference holds the storage for the frame.
  if (auto op = dyn_cast<sim::SimArgumentRefFrameRetainOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicArgumentRefFrameRetain,
                                  {reg(plan, op.getReference())}, {});
  if (auto op = dyn_cast<sim::SimArgumentRefFrameReleaseOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicArgumentRefFrameRelease,
                                  {reg(plan, op.getReference())}, {});
  if (auto op = dyn_cast<sim::SimArgumentRefFromRefOp>(operation))
    return emitIntrinsic(plan, kIntrinsicArgumentRefFromRef, {op.getInput()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimArgumentRefFromManagedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicArgumentRefFromManaged,
                         {op.getInput()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimArgumentRefLoadOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    std::optional<uint32_t> width = simulationWidth(op.getResult().getType());
    if (failed(storage) || !width)
      return op.emitOpError("argument reference has no bytecode layout");
    uint32_t flags = (storage->fourState ? 1u : 0u) |
                     ((isa<sim::StringType>(op.getResult().getType())
                           ? TALOS_RT_ARGUMENT_VALUE_STRING
                       : sim::isManagedHandleType(op.getResult().getType())
                           ? TALOS_RT_ARGUMENT_VALUE_CLASS
                           : TALOS_RT_ARGUMENT_VALUE_BITS)
                      << 1);
    return emitIntrinsicRegisters(plan, kIntrinsicArgumentRefLoad,
                                  {reg(plan, op.getReference()),
                                   emitU64Constant(plan, storage->planeSize),
                                   emitU64Constant(plan, *width),
                                   emitU64Constant(plan, flags)},
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimArgumentRefStoreOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getValue().getType(), dataLayout);
    std::optional<uint32_t> width = simulationWidth(op.getValue().getType());
    if (failed(storage) || !width)
      return op.emitOpError("argument reference has no bytecode layout");
    uint32_t flags = (storage->fourState ? 1u : 0u) |
                     ((isa<sim::StringType>(op.getValue().getType())
                           ? TALOS_RT_ARGUMENT_VALUE_STRING
                       : sim::isManagedHandleType(op.getValue().getType())
                           ? TALOS_RT_ARGUMENT_VALUE_CLASS
                           : TALOS_RT_ARGUMENT_VALUE_BITS)
                      << 1);
    SmallVector<uint32_t> inputs{
        reg(plan, op.getReference()), reg(plan, op.getValue()),
        emitU64Constant(plan, storage->planeSize),
        emitU64Constant(plan, *width), emitU64Constant(plan, flags)};
    if (op.getMask())
      inputs.push_back(reg(plan, op.getMask()));
    Type valueType = op.getValue().getType();
    SmallVector<sim::RealFieldSpan, 4> realSpans;
    if (sim::containsRealType(valueType) &&
        !sim::collectRealFieldSpans(
            valueType, op.getPart().value_or(ArrayRef<int64_t>{}), realSpans))
      return op.emitOpError("cannot compute real-field layout");
    encodeRealSpans(realSpans, inputs);
    return emitIntrinsicRegisters(plan, kIntrinsicArgumentRefStore, inputs, {});
  }
  if (auto op = dyn_cast<sim::SimManagedWatchOp>(operation)) {
    std::optional<uint64_t> runtimeKind;
    switch (op.getKind()) {
    case sim::ManagedWatchKind::Field:
      runtimeKind = TALOS_RT_MANAGED_WATCH_FIELD;
      break;
    case sim::ManagedWatchKind::ContainerSize:
      runtimeKind = TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE;
      break;
    case sim::ManagedWatchKind::Event:
      runtimeKind = TALOS_RT_MANAGED_WATCH_EVENT;
      break;
    case sim::ManagedWatchKind::ProcessState:
      runtimeKind = TALOS_RT_MANAGED_WATCH_PROCESS_STATE;
      break;
    case sim::ManagedWatchKind::Coverage:
      runtimeKind = TALOS_RT_MANAGED_WATCH_COVERAGE;
      break;
    case sim::ManagedWatchKind::Element: {
      ArrayRef<int64_t> element = *op.getElement();
      Type type = sim::getContainerElement(
          cast<sim::RefType>(op.getInput().getType()).getElementType());
      return emitIntrinsicRegisters(
          plan, kIntrinsicManagedWatch,
          {reg(plan, op.getInput()),
           emitU64Constant(plan, TALOS_RT_MANAGED_WATCH_ELEMENT),
           emitU64Constant(plan, static_cast<uint64_t>(element[0])),
           emitU64Constant(plan, static_cast<uint64_t>(element[1])),
           emitU64Constant(plan, static_cast<uint64_t>(element[2])),
           emitU64Constant(plan, sim::containsFourStateLeaf(type))},
          {reg(plan, op.getResult())});
    }
    }
    if (!runtimeKind) {
      op.emitOpError("has an unknown managed-watch kind");
      return failure();
    }
    return emitIntrinsicRegisters(
        plan, kIntrinsicManagedWatch,
        {reg(plan, op.getInput()), emitU64Constant(plan, *runtimeKind)},
        {reg(plan, op.getResult())});
  }
  if (isa<sim::SimObserverReadsBeginOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicObserverManagedRead,
        {emitU64Constant(plan, TALOS_RT_OBSERVER_READS_BEGIN)}, {});
  if (isa<sim::SimObserverReadsDiscardOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicObserverManagedRead,
        {emitU64Constant(plan, TALOS_RT_OBSERVER_READS_DISCARD)}, {});
  if (auto op = dyn_cast<sim::SimObserverManagedReadOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicObserverManagedRead,
                                  {reg(plan, op.getWatch())}, {});
  if (auto op = dyn_cast<sim::SimManagedLoadOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    if (failed(storage))
      return op.emitOpError("managed result has no bytecode field layout");
    uint32_t size = emitU64Constant(plan, storage->planeSize);
    return emitIntrinsicRegisters(plan, kIntrinsicManagedLoad,
                                  {reg(plan, op.getReference()), size},
                                  {reg(plan, op.getResult())});
  }
  auto store = [&](Operation *op, Value destination, Value value, bool nba,
                   Value delay) -> LogicalResult {
    Type valueType = value.getType();
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(valueType, dataLayout);
    if (failed(storage))
      return op->emitOpError("managed value has no bytecode field layout");
    SmallVector<uint32_t> inputs{reg(plan, destination), reg(plan, value),
                                 emitU64Constant(plan, storage->planeSize)};
    SmallVector<sim::RealFieldSpan, 4> realSpans;
    if (sim::containsRealType(valueType) &&
        !sim::collectRealFieldSpans(valueType, realSpans))
      return op->emitOpError("cannot compute real-field layout");
    bool encodeSpans = !realSpans.empty() && !isa<FloatType>(valueType);
    if (delay)
      inputs.push_back(reg(plan, delay));
    else if (nba && encodeSpans)
      inputs.push_back(emitU64Constant(plan, 0));
    if (encodeSpans) {
      encodeRealSpans(realSpans, inputs);
      if (llvm::is_contained(inputs, kInvalidRegister))
        return op->emitOpError("cannot encode managed real fields");
    }
    uint32_t intrinsic = !nba          ? kIntrinsicManagedStore
                         : encodeSpans ? kIntrinsicManagedRealAggregateNBA
                                       : kIntrinsicManagedNBA;
    return emitIntrinsicRegisters(plan, intrinsic, inputs, {});
  };
  if (auto op = dyn_cast<sim::SimManagedStoreOp>(operation))
    return store(op, op.getReference(), op.getValue(), false, {});
  auto enqueue = [&](auto op) {
    return store(op, op.getDestination(), op.getValue(), true, op.getDelay());
  };
  if (auto op = dyn_cast<sim::SimManagedNBAEnqueueOp>(operation))
    return enqueue(op);
  if (auto op = dyn_cast<sim::SimReferencePathNBAEnqueueOp>(operation))
    return enqueue(op);
  if (auto op = dyn_cast<sim::SimManagedNBAEnqueueMaskedOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getValue().getType(), dataLayout);
    if (failed(storage))
      return op.emitOpError("managed NBA value has no bytecode field layout");
    return emitIntrinsicRegisters(
        plan, kIntrinsicManagedNBAMasked,
        {reg(plan, op.getDestination()), reg(plan, op.getValue()),
         emitU64Constant(plan, storage->planeSize), reg(plan, op.getMask()),
         op.getDelay() ? reg(plan, op.getDelay()) : emitU64Constant(plan, 0)},
        {});
  }
  if (auto op = dyn_cast<sim::SimWeakGetOp>(operation))
    return emitIntrinsic(plan, kIntrinsicWeakGet, {op.getWeak()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimWeakClearOp>(operation))
    return emitIntrinsic(plan, kIntrinsicWeakClear, {op.getWeak()}, {});
  if (isa<sim::SimGCSafepointOp>(operation))
    return emitIntrinsic(plan, kIntrinsicGCSafepoint, {}, {});
  return std::nullopt;
}

} // namespace talos::bytecode
