//===- BytecodeStateEncoding.cpp - State handle instruction selection ----===//

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

using namespace mlir;

namespace talos::bytecode {

std::optional<LogicalResult>
Encoder::encodeStateOperation(FunctionPlan &plan, Operation *operation) {
  if (auto op = dyn_cast<sim::SimPowerCancelNBAOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_POWER_CANCEL_NBA,
        {reg(plan, op.getTarget()), emitU64Constant(plan, op.getWidth())}, {});
  if (auto op = dyn_cast<sim::SimEventCreateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicEventCreate, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimAggregateCreateEventsOp>(operation)) {
    // The bit offsets of the events in the value plane, which has the
    // aggregate's packed provenance layout, as a native value has.
    SmallVector<int64_t> offsets;
    analysis::appendEventOffsets(op.getResult().getType(), 0, offsets);
    SmallVector<uint8_t> table(offsets.size() * sizeof(uint64_t));
    for (auto [index, offset] : llvm::enumerate(offsets))
      write64(table, index * sizeof(uint64_t), static_cast<uint64_t>(offset));
    return emitIntrinsicRegisters(
        plan, kIntrinsicAggregateCreateEvents,
        {reg(plan, op.getInput()), emitBytesConstant(plan, table)},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimAggregateCreateStringsOp>(operation)) {
    // The string default table, with offsets into the value plane, as a
    // native value has them.
    SmallVector<analysis::StringDefault> defaults;
    analysis::appendStringDefaults(op.getResult().getType(), 0, defaults);
    SmallVector<uint64_t> words = analysis::encodeStringDefaults(defaults);
    SmallVector<uint8_t> table(words.size() * sizeof(uint64_t));
    for (auto [index, word] : llvm::enumerate(words))
      write64(table, index * sizeof(uint64_t), word);
    return emitIntrinsicRegisters(
        plan, kIntrinsicAggregateCreateStrings,
        {reg(plan, op.getInput()), emitBytesConstant(plan, table)},
        {reg(plan, op.getResult())});
  }
  if (isa<sim::SimEventNullOp>(operation)) {
    uint32_t destination = reg(plan, operation->getResult(0));
    const Layout &layout = plan.layouts[destination];
    if (layout.kind != Handle || layout.size != 32)
      return operation->emitOpError(
          "event null requires the canonical handle layout");
    SmallVector<uint8_t, 32> bytes(layout.size, 0);
    write32(bytes, 0, TALOS_RT_DESCRIPTOR_EVENT);
    write64(bytes, 8, UINT64_MAX);
    write64(bytes, 16, UINT64_MAX);
    emit({Constant, 0, destination, 0, 0, 0, 0, addRawConstant(bytes)});
    return success();
  }
  if (isa<sim::SimRefNullOp, sim::SimNetNullOp>(operation)) {
    uint32_t destination = reg(plan, operation->getResult(0));
    const Layout &layout = plan.layouts[destination];
    if (layout.kind != Handle || layout.size != 32)
      return operation->emitOpError(
          "null signal requires the canonical handle layout");
    SmallVector<uint8_t, 32> bytes(layout.size, 0);
    write32(bytes, 0,
            isa<sim::SimNetNullOp>(operation) ? TALOS_RT_DESCRIPTOR_NET
                                              : TALOS_RT_DESCRIPTOR_STORAGE);
    write64(bytes, 8, 0);
    write64(bytes, 16, static_cast<uint64_t>(INT64_MIN));
    write64(bytes, 24, 0);
    emit({Constant, 0, destination, 0, 0, 0, 0, addRawConstant(bytes)});
    return success();
  }
  if (auto op = dyn_cast<sim::SimContextStorageOp>(operation))
    return encodeHandle(plan, op.getResult(), op.getId(), state.storage,
                        TALOS_RT_DESCRIPTOR_STORAGE);
  if (auto op = dyn_cast<sim::SimContextNetOp>(operation))
    return encodeHandle(plan, op.getResult(), op.getId(), state.nets,
                        TALOS_RT_DESCRIPTOR_NET);
  if (auto op = dyn_cast<sim::SimContextDriverOp>(operation))
    return encodeHandle(plan, op.getResult(), op.getId(), state.drivers,
                        TALOS_RT_DESCRIPTOR_DRIVER);
  if (auto op = dyn_cast<sim::SimContextEventOp>(operation)) {
    emit({MakeHandle, 0, reg(plan, op.getResult()), TALOS_RT_DESCRIPTOR_EVENT,
          0, 0, 0, op.getId()});
    return success();
  }
  if (auto op = dyn_cast<sim::SimRefExtractOp>(operation))
    return encodeHandleOffset(plan, op.getResult(), op.getInput(),
                              op.getLowBit(), Value{});
  if (auto op = dyn_cast<sim::SimNetExtractOp>(operation))
    return encodeHandleOffset(plan, op.getResult(), op.getInput(),
                              op.getLowBit(), Value{});
  if (auto op = dyn_cast<sim::SimDriverExtractOp>(operation))
    return encodeHandleOffset(plan, op.getResult(), op.getInput(),
                              op.getLowBit(), Value{});
  if (auto op = dyn_cast<sim::SimRefDynExtractOp>(operation))
    return encodeHandleOffset(plan, op.getResult(), op.getInput(), 0,
                              op.getLowBit());
  if (auto op = dyn_cast<sim::SimDriverDynExtractOp>(operation))
    return encodeHandleOffset(plan, op.getResult(), op.getInput(), 0,
                              op.getLowBit());
  if (auto op = dyn_cast<sim::SimRefSubelementOp>(operation))
    return encodeSubelementView(plan, op.getResult(), op.getInput(),
                                op.getIndices(), op.getOperation());
  if (auto op = dyn_cast<sim::SimDriverSubelementOp>(operation))
    return encodeSubelementView(plan, op.getResult(), op.getInput(),
                                op.getIndices(), op.getOperation());
  if (auto op = dyn_cast<sim::SimRefArrayElementOp>(operation))
    return encodeArrayView(plan, op.getResult(), op.getInput(), op.getIndex(),
                           op.getOperation());
  if (auto op = dyn_cast<sim::SimDriverArrayElementOp>(operation))
    return encodeArrayView(plan, op.getResult(), op.getInput(), op.getIndex(),
                           op.getOperation());
  if (auto op = dyn_cast<sim::SimRefLoadOp>(operation)) {
    emit({LoadState, 0, reg(plan, op.getResult()),
          reg(plan, op.getReference())});
    return normalizeAggregateRegister(plan, op.getResult());
  }
  if (auto op = dyn_cast<sim::SimNetReadOp>(operation)) {
    emit({LoadState, 0, reg(plan, op.getResult()), reg(plan, op.getNet())});
    return normalizeAggregateRegister(plan, op.getResult());
  }
  if (auto op = dyn_cast<sim::SimDriverReadOp>(operation)) {
    emit({LoadState, 0, reg(plan, op.getResult()), reg(plan, op.getDriver())});
    return normalizeAggregateRegister(plan, op.getResult());
  }
  if (auto op = dyn_cast<sim::SimRefStoreOp>(operation)) {
    uint32_t reference = reg(plan, op.getReference());
    uint32_t value = reg(plan, op.getValue());
    uint8_t valueKind = plan.layouts[value].kind;
    // A release shows the retained value again. An event handle has none.
    bool supportsContinuousStore = valueKind == Bits || valueKind == Logic ||
                                   valueKind == String || valueKind == Real32 ||
                                   valueKind == Real64 || valueKind == Managed;
    sim::EntryKind entryKind = plan.function.getEntryKind();
    bool continuous = retainContinuousHistory && supportsContinuousStore &&
                      (sim::has<sim::metadata::ContinuousStore>(op) ||
                       entryKind == sim::EntryKind::Continuous ||
                       entryKind == sim::EntryKind::PortInput ||
                       entryKind == sim::EntryKind::PortOutput);
    Instruction store{StoreState,
                      static_cast<uint16_t>(
                          continuous ? TALOS_RT_DB_STORE_STATE_CONTINUOUS : 0),
                      0, reference, value};
    Type type = op.getValue().getType();
    if (!isa<FloatType>(type) && sim::containsRealType(type)) {
      SmallVector<sim::RealFieldSpan, 4> spans;
      if (!sim::collectRealFieldSpans(type, spans) || spans.size() > UINT32_MAX)
        return op.emitOpError("cannot compute real-field layout");
      SmallVector<uint8_t> table;
      for (const auto &span : spans) {
        append64(table, span.bitOffset);
        append64(table, span.bitStride);
        append32(table, span.repeatCount);
        append16(table, span.bitWidth);
        append16(table, span.flags);
      }
      store.auxiliary = static_cast<uint32_t>(spans.size());
      store.immediate = addRawConstant(table);
    }
    emit(store);
    return success();
  }
  if (auto op = dyn_cast<sim::SimNetWriteOp>(operation)) {
    emit({StoreState, 0, 0, reg(plan, op.getNet()), reg(plan, op.getValue())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimOverrideOp>(operation)) {
    if (isa<sim::ManagedRefType>(op.getTarget().getType())) {
      FailureOr<ManagedValueStorage> storage =
          getManagedValueStorage(op.getValue().getType(), dataLayout);
      if (failed(storage))
        return op.emitOpError("managed override value has no field layout");
      uint64_t flags =
          (op.getIsAssign() ? 1u : 0u) | (storage->fourState ? 8u : 0u);
      return emitIntrinsicRegisters(
          plan, kIntrinsicManagedOverride,
          {reg(plan, op.getTarget()), reg(plan, op.getValue()),
           emitU64Constant(plan, storage->planeSize),
           emitU64Constant(plan, flags), emitU64Constant(plan, 0)},
          {});
    }
    emit({OverrideState,
          static_cast<uint16_t>(op.getIsAssign() ? TALOS_RT_DB_OVERRIDE_ASSIGN
                                                 : TALOS_RT_DB_OVERRIDE_FORCE),
          0, reg(plan, op.getTarget()), reg(plan, op.getValue())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimDynamicOverrideOp>(operation)) {
    if (isa<sim::ManagedRefType>(op.getTarget().getType())) {
      FailureOr<ManagedValueStorage> storage =
          getManagedValueStorage(op.getValue().getType(), dataLayout);
      if (failed(storage))
        return op.emitOpError("managed override value has no field layout");
      uint64_t flags = (op.getIsAssign() ? 1u : 0u) | 2u |
                       (op.getClaim() ? 4u : 0u) |
                       (storage->fourState ? 8u : 0u);
      return emitIntrinsicRegisters(
          plan, kIntrinsicManagedOverride,
          {reg(plan, op.getTarget()), reg(plan, op.getValue()),
           emitU64Constant(plan, storage->planeSize),
           emitU64Constant(plan, flags), reg(plan, op.getOwner())},
          {});
    }
    uint16_t flags = op.getIsAssign() ? TALOS_RT_DB_OVERRIDE_ASSIGN
                                      : TALOS_RT_DB_OVERRIDE_FORCE;
    flags |= TALOS_RT_DB_OVERRIDE_DYNAMIC;
    if (op.getClaim())
      flags |= TALOS_RT_DB_OVERRIDE_CLAIM;
    emit({OverrideState, flags, 0, reg(plan, op.getTarget()),
          reg(plan, op.getValue()), reg(plan, op.getOwner())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimReleaseOverrideOp>(operation)) {
    if (auto reference =
            dyn_cast<sim::ManagedRefType>(op.getTarget().getType())) {
      FailureOr<ManagedValueStorage> storage =
          getManagedValueStorage(reference.getElementType(), dataLayout);
      if (failed(storage))
        return op.emitOpError("managed override target has no field layout");
      uint64_t flags =
          (op.getIsAssign() ? 1u : 0u) | (storage->fourState ? 8u : 0u);
      return emitIntrinsicRegisters(plan, kIntrinsicManagedReleaseOverride,
                                    {reg(plan, op.getTarget()),
                                     emitU64Constant(plan, storage->planeSize),
                                     emitU64Constant(plan, flags)},
                                    {});
    }
    uint16_t flags = op.getIsAssign()      ? TALOS_RT_DB_OVERRIDE_ASSIGN
                     : op.getReevaluated() ? TALOS_RT_DB_OVERRIDE_REEVALUATED
                                           : TALOS_RT_DB_OVERRIDE_FORCE;
    emit({ReleaseState, flags, 0, reg(plan, op.getTarget())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimDriverDriveOp>(operation)) {
    uint16_t flags =
        ::talos::schedule::has<::talos::schedule::Field::DeferNetResolution>(op)
            ? TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION
            : 0;
    return emitDrive(plan, op,
                     {StoreState, flags, 0, reg(plan, op.getDriver()),
                      reg(plan, op.getValue())});
  }
  if (auto op = dyn_cast<sim::SimDriverDriveDelayedNetOp>(operation)) {
    uint16_t flags = op.getDeferResolution()
                         ? TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION
                         : 0;
    return emitDrive(plan, op,
                     {StoreState, flags, 0, reg(plan, op.getDriver()),
                      reg(plan, op.getValue())});
  }
  if (auto op = dyn_cast<sim::SimDriverDriveChangedOp>(operation)) {
    uint16_t flags = TALOS_RT_DB_STORE_STATE_CHANGED;
    if (::talos::schedule::has<::talos::schedule::Field::DeferNetResolution>(
            op))
      flags |= TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION;
    return emitDrive(plan, op,
                     {StoreState, flags, reg(plan, op.getChanged()),
                      reg(plan, op.getDriver()), reg(plan, op.getValue())});
  }
  return std::nullopt;
}

LogicalResult Encoder::emitDrive(FunctionPlan &plan, Operation *drive,
                                 Instruction store) {
  // An output drive of a VPI-writable gate without delays stores through the
  // gate's inertial site once VPI has given the gate delays (IEEE 1800-2023
  // 38.32, 28.16); until then it stores plainly, as native code does.
  if (auto site = sim::get<sim::metadata::VpiDelaySite>(drive)) {
    std::optional<uint32_t> bank = site.getBank();
    if (bank && *bank > 1)
      return drive->emitOpError("has an invalid VPI delay site bank");
    auto index = vpiGateSiteOfDrive.find(drive);
    if (index == vpiGateSiteOfDrive.end())
      return drive->emitOpError("has no VPI delay site");
    store.flags |= TALOS_RT_DB_STORE_STATE_VPI_GATE_SITE;
    store.immediate = index->second;
    // A gate terminal cannot connect a net of a user-defined nettype (the
    // frontend rejects one), so the site never publishes a raw drive.
    if (sim::has<sim::metadata::UserNetRawDrive>(drive))
      return drive->emitOpError(
          "drives a user-defined net through a VPI delay site");
    if (bank)
      store.flags |= *bank == 0 ? TALOS_RT_DB_STORE_STATE_VPI_GATE_LOW_BANK
                                : TALOS_RT_DB_STORE_STATE_VPI_GATE_HIGH_BANK;
  }
  emit(store);
  return success();
}

} // namespace talos::bytecode
