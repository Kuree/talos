//===- BytecodeContainerEncoding.cpp - Container instruction selection ---===//

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"
#include "talos/Conversion/AssocReadSite.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Endian.h"

using namespace mlir;

namespace talos::bytecode {

std::optional<LogicalResult>
Encoder::encodeContainerOperation(FunctionPlan &plan, Operation *operation) {
  if (auto op = dyn_cast<sim::SimBoxPackOp>(operation)) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimBoxCastOp>(operation)) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimBoxBindTypeOp>(operation)) {
    auto descriptor =
        SymbolTable::lookupNearestSymbolFrom<sim::SimVPIBoxTypeDeclOp>(
            op, op.getDescriptorAttr());
    if (!descriptor)
      return op.emitOpError("box descriptor was not preserved");
    return emitIntrinsicRegisters(
        plan, kIntrinsicBoxBindType,
        {reg(plan, op.getInput()), emitU64Constant(plan, descriptor.getId())},
        {});
  }
  if (auto op = dyn_cast<sim::SimBoxIsTypeOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicBoxIsType,
        {reg(plan, op.getInput()), emitU64Constant(plan, op.getTypeId())},
        {reg(plan, op.getResult())});
  if (auto op = dyn_cast<sim::SimContainerSizeOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerSize, {op.getContainer()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimContainerEqualOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicContainerEqual,
                                  {reg(plan, op.getLeft()),
                                   reg(plan, op.getRight()),
                                   emitU64Constant(plan, op.getCaseEquality())},
                                  {reg(plan, op.getResult())});
  if (auto op = dyn_cast<sim::SimContainerCreateLikeOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerCreateLike,
                         {op.getPreferred(), op.getFallback(), op.getSize()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimContainerCreateOp>(operation)) {
    SmallVector<uint8_t> traceSlots;
    for (auto [offset, kind] :
         llvm::zip_equal(op.getTraceOffsets(), op.getTraceKinds())) {
      append64(traceSlots, static_cast<uint64_t>(offset));
      append32(traceSlots, static_cast<uint32_t>(kind));
      append32(traceSlots, 0);
    }
    std::optional<SmallVector<uint64_t>> patternPlan =
        sim::getFixedArrayPatternPlan(
            sim::getContainerElement(op.getResult().getType()));
    if (!patternPlan)
      return op.emitOpError("container pattern has no stable layout");
    SmallVector<uint32_t, 11> inputs{
        emitU64Constant(plan, static_cast<uint32_t>(op.getContainerKind())),
        emitU64Constant(plan, op.getTypeId()),
        emitU64Constant(plan, static_cast<uint32_t>(op.getElementKind())),
        emitU64Constant(plan, static_cast<uint32_t>(op.getElementFlags())),
        emitU64Constant(plan, op.getValueSize()),
        emitU64Constant(plan, op.getAlignment()),
        emitU64Constant(plan, op.getBitWidth()),
        emitBytesConstant(plan, traceSlots)};
    if (!patternPlan->empty()) {
      SmallVector<uint8_t> pattern;
      pattern.reserve(patternPlan->size() * sizeof(uint64_t));
      for (uint64_t word : *patternPlan)
        append64(pattern, word);
      inputs.push_back(emitBytesConstant(plan, pattern));
    }
    inputs.push_back(reg(plan, op.getSize()));
    inputs.push_back(emitU64Constant(plan, op.getBound()));
    return emitIntrinsicRegisters(plan, kIntrinsicContainerCreate, inputs,
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimContainerCloneOp>(operation)) {
    SmallVector<uint32_t> inputs{reg(plan, op.getInput())};
    if (op.getCurrent()) {
      auto containsRealLeaf = [](auto &&self, Type type) -> bool {
        if (isa<FloatType>(type))
          return true;
        if (Type nested = sim::getContainerElement(type))
          return !isa<FloatType>(nested) && self(self, nested);
        if (isa<sim::PackedArrayType, sim::UnpackedArrayType>(type))
          return sim::getAggregateNumElements(type) &&
                 self(self, sim::getAggregateElementType(type, 0));
        if (!sim::isAggregateType(type))
          return false;
        for (unsigned i = 0, n = sim::getAggregateNumElements(type); i < n; ++i)
          if (self(self, sim::getAggregateElementType(type, i)))
            return true;
        return false;
      };
      Type element = sim::getContainerElement(op.getInput().getType());
      if (element && !isa<FloatType>(element) &&
          containsRealLeaf(containsRealLeaf, element)) {
        if (auto keyPlan = sim::getArrayUniqueKeyPlan(element)) {
          SmallVector<uint8_t> planBytes;
          planBytes.reserve(keyPlan->size() * sizeof(uint64_t));
          for (uint64_t word : *keyPlan)
            append64(planBytes, word);
          inputs.push_back(reg(plan, op.getCurrent()));
          inputs.push_back(emitBytesConstant(plan, planBytes));
        }
      } else {
        inputs.push_back(reg(plan, op.getCurrent()));
      }
    }
    return emitIntrinsicRegisters(plan, kIntrinsicContainerClone, inputs,
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimContainerImportFixedOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getInput().getType(), dataLayout);
    std::optional<uint32_t> width = simulationWidth(op.getInput().getType());
    if (failed(storage) || !width)
      return op.emitOpError("fixed array has no bytecode layout");
    return emitIntrinsicRegisters(
        plan, kIntrinsicContainerImportFixed,
        {reg(plan, op.getContainer()), reg(plan, op.getInput()),
         emitU64Constant(plan, storage->planeSize),
         emitU64Constant(plan, *width),
         emitU64Constant(plan, storage->fourState),
         emitU64Constant(plan, op.getElementSpan()),
         emitU64Constant(
             plan, sim::getAggregateNumElements(op.getInput().getType()))},
        {});
  }
  if (auto op = dyn_cast<sim::SimContainerExportFixedOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    std::optional<uint32_t> width = simulationWidth(op.getResult().getType());
    if (failed(storage) || !width)
      return op.emitOpError("fixed array has no bytecode layout");
    return emitIntrinsicRegisters(
        plan, kIntrinsicContainerExportFixed,
        {reg(plan, op.getContainer()),
         emitU64Constant(plan, storage->planeSize),
         emitU64Constant(plan, *width),
         emitU64Constant(plan, storage->fourState),
         emitU64Constant(plan, op.getElementSpan()),
         emitU64Constant(
             plan, sim::getAggregateNumElements(op.getResult().getType()))},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimContainerExportBitstreamOp>(operation)) {
    FailureOr<ManagedValueStorage> storage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    Type containerType = op.getContainer().getType();
    Type element = sim::getContainerElement(containerType);
    FailureOr<ManagedValueStorage> elementStorage =
        getManagedValueStorage(element, dataLayout);
    std::optional<uint32_t> width = simulationWidth(op.getResult().getType());
    std::optional<uint32_t> elementWidth = simulationWidth(element);
    if (failed(storage) || failed(elementStorage) || !width || !elementWidth ||
        *elementWidth == 0 || *width % *elementWidth != 0)
      return op.emitOpError("bit-stream export has no bytecode layout");
    requiresContainerBitstreamFeature = true;
    return emitIntrinsicRegisters(
        plan, kIntrinsicContainerExportBitstream,
        {reg(plan, op.getContainer()),
         emitU64Constant(plan, storage->planeSize),
         emitU64Constant(plan, *width),
         emitU64Constant(plan, storage->fourState),
         emitU64Constant(plan, *elementWidth),
         emitU64Constant(plan, *width / *elementWidth),
         emitU64Constant(plan, elementStorage->planeSize),
         emitU64Constant(plan, elementStorage->fourState)},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimRecursiveExportBitstreamOp>(operation)) {
    if (op.getClassSiteId()) {
      if (intrinsicSites.size() >= UINT32_MAX || plan.index == UINT32_MAX)
        return op.emitOpError("class bit-stream intrinsic table is too large");
      LogicalResult emitted = emitIntrinsicRegisters(
          plan, kIntrinsicContainerExportBitstream, {reg(plan, op.getInput())},
          {reg(plan, op.getResult()), reg(plan, op.getMatched()),
           reg(plan, op.getWatch())},
          op.getObserve() ? 4 : 3);
      if (failed(emitted))
        return emitted;
      // Sites are interned: the emitted instruction names the canonical one.
      uint32_t site = static_cast<uint32_t>(instructions.back().immediate);
      if (options.requireBytecode) {
        requiresContainerBitstreamFeature = true;
        sim::set<sim::metadata::ClassBitstreamBytecodeFunction>(
            op, IntegerAttr::get(IntegerType::get(op.getContext(), 32),
                                 plan.index));
        sim::set<sim::metadata::ClassBitstreamBytecodeSite>(
            op, IntegerAttr::get(IntegerType::get(op.getContext(), 32), site));
      }
      return success();
    }
    SmallVector<uint8_t> bytes;
    bytes.reserve(op.getPlan().size() * 8);
    for (int64_t word : op.getPlan())
      append64(bytes, static_cast<uint64_t>(word));
    requiresContainerBitstreamFeature = true;
    requiresRecursiveBitstreamFeature = true;
    return emitIntrinsicRegisters(
        plan, kIntrinsicContainerExportBitstream,
        {reg(plan, op.getInput()), emitBytesConstant(plan, bytes)},
        {reg(plan, op.getResult()), reg(plan, op.getMatched()),
         reg(plan, op.getWatch())},
        op.getObserve() ? 2 : 1);
  }
  if (auto op = dyn_cast<sim::SimAggregateExportBitstreamOp>(operation)) {
    FailureOr<ManagedValueStorage> inputStorage =
        getManagedValueStorage(op.getInput().getType(), dataLayout);
    FailureOr<ManagedValueStorage> outputStorage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    std::optional<uint32_t> inputWidth =
        simulationWidth(op.getInput().getType());
    std::optional<uint32_t> outputWidth =
        simulationWidth(op.getResult().getType());
    if (failed(inputStorage) || failed(outputStorage) || !inputWidth ||
        !outputWidth)
      return op.emitOpError("fixed bit-stream export has no bytecode layout");
    SmallVector<uint8_t> bytes;
    bytes.reserve(op.getPlan().size() * 8);
    for (int64_t word : op.getPlan())
      append64(bytes, static_cast<uint64_t>(word));
    requiresContainerBitstreamFeature = true;
    return emitIntrinsicRegisters(
        plan, kIntrinsicAggregateExportBitstream,
        {reg(plan, op.getInput()), emitBytesConstant(plan, bytes)},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimAggregateImportBitstreamOp>(operation)) {
    FailureOr<ManagedValueStorage> inputStorage =
        getManagedValueStorage(op.getInput().getType(), dataLayout);
    FailureOr<ManagedValueStorage> outputStorage =
        getManagedValueStorage(op.getResult().getType(), dataLayout);
    std::optional<uint32_t> inputWidth =
        simulationWidth(op.getInput().getType());
    std::optional<uint32_t> outputWidth =
        simulationWidth(op.getResult().getType());
    if (failed(inputStorage) || failed(outputStorage) || !inputWidth ||
        !outputWidth)
      return op.emitOpError("fixed bit-stream import has no bytecode layout");
    SmallVector<uint8_t> bytes;
    bytes.reserve(op.getPlan().size() * 8);
    for (int64_t word : op.getPlan())
      append64(bytes, static_cast<uint64_t>(word));
    requiresContainerBitstreamFeature = true;
    return emitIntrinsicRegisters(
        plan, kIntrinsicAggregateImportBitstream,
        {reg(plan, op.getInput()), emitBytesConstant(plan, bytes)},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimContainerSwapOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerSwap,
                         {op.getContainer(), op.getLeft(), op.getRight()}, {});
  if (auto op = dyn_cast<sim::SimContainerEpochOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerEpoch, {op.getContainer()},
                         {op.getEpoch()});
  if (auto op = dyn_cast<sim::SimContainerNotifyOwnerOp>(operation))
    return emitIntrinsic(
        plan, kIntrinsicContainerNotifyOwner,
        {op.getReference(), op.getContainer(), op.getPreviousEpoch()}, {});
  if (auto op = dyn_cast<sim::SimContainerDeleteOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerDelete, {op.getContainer()},
                         {});
  if (auto op = dyn_cast<sim::SimQueueDeleteOp>(operation))
    return emitIntrinsic(plan, kIntrinsicQueueDelete,
                         {op.getQueue(), op.getIndex()}, {});
  if (auto pop = dyn_cast<sim::SimQueuePopOp>(operation)) {
    // Keep the existing bytecode contract and the captured index for both
    // actions. An empty pop reads the element type's default (7.10.2.4--5).
    if (failed(emitIntrinsic(plan, kIntrinsicContainerRead,
                             {pop.getContainer(), pop.getIndex()},
                             {pop.getResult()})))
      return failure();
    return emitIntrinsic(plan, kIntrinsicQueueDelete,
                         {pop.getContainer(), pop.getIndex()}, {});
  }
  if (auto op = dyn_cast<sim::SimQueueInsertOp>(operation))
    return emitIntrinsic(plan, kIntrinsicQueueInsert,
                         {op.getQueue(), op.getIndex(), op.getValue()}, {});
  if (auto op = dyn_cast<sim::SimQueuePushBackOp>(operation)) {
    uint32_t size = temporary(plan, IntegerType::get(op.getContext(), 64));
    uint32_t queue = reg(plan, op.getContainer());
    if (size == UINT32_MAX ||
        failed(emitIntrinsicRegisters(plan, kIntrinsicContainerSize, {queue},
                                      {size})))
      return failure();
    return emitIntrinsicRegisters(plan, kIntrinsicContainerWrite,
                                  {queue, size, reg(plan, op.getValue())}, {});
  }
  if (auto op = dyn_cast<sim::SimMailboxCreateOp>(operation)) {
    SmallVector<uint8_t> traceSlots;
    for (auto [offset, kind] :
         llvm::zip_equal(op.getTraceOffsets(), op.getTraceKinds())) {
      append64(traceSlots, static_cast<uint64_t>(offset));
      append32(traceSlots, static_cast<uint32_t>(kind));
      append32(traceSlots, 0);
    }
    return emitIntrinsicRegisters(
        plan, kIntrinsicMailboxCreate,
        {emitU64Constant(plan, op.getTypeId()),
         emitU64Constant(plan, static_cast<uint32_t>(op.getElementKind())),
         emitU64Constant(plan, static_cast<uint32_t>(op.getElementFlags())),
         emitU64Constant(plan, op.getValueSize()),
         emitU64Constant(plan, op.getAlignment()),
         emitU64Constant(plan, op.getBitWidth()),
         emitBytesConstant(plan, traceSlots), reg(plan, op.getBound())},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimMailboxNumOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMailboxNum, {op.getMailbox()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimMailboxTryPutOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMailboxTryPut,
                         {op.getMailbox(), op.getValue()}, {op.getSuccess()});
  if (auto op = dyn_cast<sim::SimMailboxTryPeekOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMailboxTryPeek, {op.getMailbox()},
                         {op.getSuccess(), op.getValue()});
  if (auto op = dyn_cast<sim::SimMailboxTryGetOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMailboxTryGet, {op.getMailbox()},
                         {op.getSuccess(), op.getValue()});
  if (auto op = dyn_cast<sim::SimSemaphoreCreateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicSemaphoreCreate, {op.getKeys()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimSemaphorePutOp>(operation))
    return emitIntrinsic(plan, kIntrinsicSemaphorePut,
                         {op.getSemaphore(), op.getKeys()}, {});
  if (auto op = dyn_cast<sim::SimSemaphoreTryGetOp>(operation))
    return emitIntrinsic(plan, kIntrinsicSemaphoreTryGet,
                         {op.getSemaphore(), op.getKeys()}, {op.getSuccess()});
  if (auto op = dyn_cast<sim::SimRandomInitializationEnterOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicRandomInitializationEnter,
                                  {emitU64Constant(plan, op.getScope())},
                                  {reg(plan, op.getActivation())});
  if (auto op = dyn_cast<sim::SimRandomInitializationLeaveOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomInitializationLeave,
                         {op.getActivation()}, {});
  if (auto op = dyn_cast<sim::SimRandomReserveSourceOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_RANDOM_RESERVE_SOURCE,
        {emitU64Constant(plan, op.getSource())}, {});
  if (auto op = dyn_cast<sim::SimRandomSourceEnterOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_RANDOM_SOURCE_ENTER,
        {emitU64Constant(plan, op.getSource())},
        {reg(plan, op.getActivation())});
  if (auto op = dyn_cast<sim::SimRandomSourceLeaveOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_RANDOM_SOURCE_LEAVE,
                         {op.getActivation()}, {});
  if (auto op = dyn_cast<sim::SimRandomNextOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomNext, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimLegacyRandomOp>(operation))
    return emitIntrinsic(plan, kIntrinsicLegacyRandom, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimRandomStateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomGetState, {},
                         {op.getState(), op.getIncrement()});
  if (auto op = dyn_cast<sim::SimRandomSetStateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomSetState,
                         {op.getState(), op.getIncrement()}, {});
  if (auto op = dyn_cast<sim::SimSampledReadOp>(operation)) {
    if (failed(emitIntrinsic(plan, kIntrinsicSampledRead, {op.getSource()},
                             {op.getResult()})))
      return failure();
    return normalizeAggregateRegister(plan, op.getResult());
  }
  if (auto op = dyn_cast<sim::SimSampledHistoryOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicSampledHistory,
                                  {emitU64Constant(plan, op.getId()),
                                   emitU64Constant(plan, op.getDepth()),
                                   reg(plan, op.getGate()),
                                   reg(plan, op.getCurrent())},
                                  {reg(plan, op.getResult())});
  if (auto op = dyn_cast<sim::SimClockedSampleUpdateOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicClockedSampleUpdate,
                                  {emitU64Constant(plan, op.getId()),
                                   emitU64Constant(plan, op.getDepth()),
                                   reg(plan, op.getGate()),
                                   reg(plan, op.getCurrent())},
                                  {});
  if (auto op = dyn_cast<sim::SimClockedSampleReadOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicClockedSampleRead,
        {emitU64Constant(plan, op.getId()),
         emitU64Constant(plan, op.getDepth()),
         emitU64Constant(
             plan,
             op.getAge() |
                 (op.getStrictlyPrior() ? TALOS_RT_SAMPLE_STRICTLY_PRIOR : 0))},
        {reg(plan, op.getResult())});
  if (auto op = dyn_cast<sim::SimRandomSeedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomSeed, {op.getSeed()}, {});
  if (auto op = dyn_cast<sim::SimRandomBoundedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomBounded, {op.getBound()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimRandomDistributionOp>(operation)) {
    uint32_t distribution =
        emitU64Constant(plan, static_cast<uint32_t>(op.getDistribution()));
    return emitIntrinsicRegisters(
        plan, kIntrinsicRandomDistribution,
        {distribution, reg(plan, op.getSeed()), reg(plan, op.getFirst()),
         reg(plan, op.getSecond())},
        {reg(plan, op.getResult()), reg(plan, op.getNextSeed())});
  }
  if (auto op = dyn_cast<sim::SimStochasticQueueOp>(operation)) {
    uint32_t action =
        emitU64Constant(plan, static_cast<uint32_t>(op.getAction()));
    uint32_t unitScale = emitU64Constant(plan, op.getUnitScale());
    return emitIntrinsicRegisters(
        plan, kIntrinsicStochasticQueue,
        {action, reg(plan, op.getId()), reg(plan, op.getFirst()),
         reg(plan, op.getSecond()), unitScale},
        {reg(plan, op.getPrimary()), reg(plan, op.getSecondary()),
         reg(plan, op.getStatus())});
  }
  if (auto op = dyn_cast<sim::SimRandomCycleNextOp>(operation)) {
    uint32_t width = emitU64Constant(plan, op.getWidth());
    return emitIntrinsicRegisters(
        plan, kIntrinsicRandomCycleNext,
        {reg(plan, op.getKey()), reg(plan, op.getPosition()), width},
        {reg(plan, op.getNextPosition()), reg(plan, op.getValue())});
  }
  if (auto op = dyn_cast<sim::SimRandomSolveOp>(operation)) {
    StringRef program = op.getProgram();
    SmallVector<uint32_t> inputs{
        emitBytesConstant(
            plan,
            ArrayRef<uint8_t>(reinterpret_cast<const uint8_t *>(program.data()),
                              program.size())),
        reg(plan, op.getStart()),
        reg(plan, op.getMutableMask()),
        reg(plan, op.getConstraintMask()),
        reg(plan, op.getMaxAttempts()),
        reg(plan, op.getRngState()),
        reg(plan, op.getRngIncrement())};
    for (Value capture : op.getCaptures())
      inputs.push_back(reg(plan, capture));
    return emitIntrinsicRegisters(plan, kIntrinsicRandomSolveState, inputs,
                                  {reg(plan, op.getAssignment()),
                                   reg(plan, op.getSuccess()),
                                   reg(plan, op.getNextRngState())});
  }
  if (auto op = dyn_cast<sim::SimRandomSolveWideOp>(operation)) {
    StringRef program = op.getProgram();
    SmallVector<uint32_t> inputs{
        emitBytesConstant(
            plan,
            ArrayRef<uint8_t>(reinterpret_cast<const uint8_t *>(program.data()),
                              program.size())),
        reg(plan, op.getStart()),
        reg(plan, op.getMutableMask()),
        reg(plan, op.getConstraintMask()),
        reg(plan, op.getMaxAttempts()),
        reg(plan, op.getRngState()),
        reg(plan, op.getRngIncrement())};
    for (Value capture : op.getCaptures())
      inputs.push_back(reg(plan, capture));
    bool hasSequence = llvm::any_of(op.getCaptures(), [](Value capture) {
      return isa<sim::DynamicArrayType, sim::QueueType>(capture.getType());
    });
    unsigned intrinsic = hasSequence
                             ? TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_SEQUENCE_STATE
                             : kIntrinsicRandomSolveWideState;
    return emitIntrinsicRegisters(plan, intrinsic, inputs,
                                  {reg(plan, op.getAssignment()),
                                   reg(plan, op.getSuccess()),
                                   reg(plan, op.getNextRngState())});
  }
  if (auto op = dyn_cast<sim::SimRandomFunctionStageOp>(operation)) {
    StringRef program = op.getProgram();
    SmallVector<uint32_t> inputs{
        emitBytesConstant(
            plan,
            ArrayRef<uint8_t>(reinterpret_cast<const uint8_t *>(program.data()),
                              program.size())),
        reg(plan, op.getStart()),
        reg(plan, op.getMutableMask()),
        reg(plan, op.getConstraintMask()),
        reg(plan, op.getMaxAttempts()),
        reg(plan, op.getRngState()),
        reg(plan, op.getRngIncrement())};
    for (Value capture : op.getCaptures())
      inputs.push_back(reg(plan, capture));
    return emitIntrinsicRegisters(
        plan, kIntrinsicRandomFunctionStage, inputs,
        {reg(plan, op.getAssignment()), reg(plan, op.getSuccess()),
         reg(plan, op.getNextRngState()), reg(plan, op.getRemainingMask()),
         reg(plan, op.getComplete())});
  }
  if (auto op = dyn_cast<sim::SimRandomCycleSampleOp>(operation)) {
    StringRef program = op.getProgram();
    SmallVector<uint32_t> inputs{
        emitBytesConstant(
            plan,
            ArrayRef<uint8_t>(reinterpret_cast<const uint8_t *>(program.data()),
                              program.size())),
        reg(plan, op.getStart()),
        reg(plan, op.getMutableMask()),
        reg(plan, op.getConstraintMask()),
        reg(plan, op.getRngState()),
        reg(plan, op.getRngIncrement()),
        reg(plan, op.getKey()),
        reg(plan, op.getPosition()),
        reg(plan, op.getDomain()),
        reg(plan, op.getFieldOffset()),
        reg(plan, op.getFieldWidth())};
    for (Value capture : op.getCaptures())
      inputs.push_back(reg(plan, capture));
    return emitIntrinsicRegisters(
        plan, kIntrinsicRandomCycleSample, inputs,
        {reg(plan, op.getAssignment()), reg(plan, op.getSuccess()),
         reg(plan, op.getNextRngState()), reg(plan, op.getNextKey()),
         reg(plan, op.getNextPosition()), reg(plan, op.getNextDomain())});
  }
  if (auto op = dyn_cast<sim::SimRandomRealToRankOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomRealToRank, {op.getValue()},
                         {op.getRank(), op.getFinite()});
  if (auto op = dyn_cast<sim::SimRandomRealFromRankOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRandomRealFromRank, {op.getRank()},
                         {op.getValue()});
  if (auto op = dyn_cast<sim::SimContainerReadOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerRead,
                         {op.getContainer(), op.getIndex()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimContainerWriteOp>(operation))
    return emitIntrinsic(plan, kIntrinsicContainerWrite,
                         {op.getContainer(), op.getIndex(), op.getValue()}, {},
                         op.getOwned() ? 1u : 0u);
  if (auto op = dyn_cast<sim::SimArrayUniqueKeyOp>(operation)) {
    auto keyPlan = sim::getArrayUniqueKeyPlan(op.getInput().getType());
    if (!keyPlan)
      return op.emitOpError("input has no locator equality plan");
    SmallVector<uint8_t> planBytes;
    for (uint64_t word : *keyPlan)
      append64(planBytes, word);
    uint32_t input = reg(plan, op.getInput());
    uint32_t program = emitBytesConstant(plan, planBytes);
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_ARRAY_UNIQUE_KEY, {input, program},
        {reg(plan, op.getKey()), reg(plan, op.getMatchable())});
  }
  if (auto op = dyn_cast<sim::SimAssocCreateOp>(operation)) {
    auto encodeTrace = [](ArrayRef<int64_t> offsets, ArrayRef<int32_t> kinds) {
      SmallVector<uint8_t> traceSlots;
      for (auto [offset, kind] : llvm::zip_equal(offsets, kinds)) {
        append64(traceSlots, static_cast<uint64_t>(offset));
        append32(traceSlots, static_cast<uint32_t>(kind));
        append32(traceSlots, 0);
      }
      return traceSlots;
    };
    SmallVector<uint32_t> inputs{
        emitU64Constant(plan, op.getTypeId()),
        emitU64Constant(plan, static_cast<uint32_t>(op.getElementKind())),
        emitU64Constant(plan, static_cast<uint32_t>(op.getElementFlags())),
        emitU64Constant(plan, op.getValueSize()),
        emitU64Constant(plan, op.getAlignment()),
        emitU64Constant(plan, op.getBitWidth()),
        emitBytesConstant(
            plan, encodeTrace(op.getTraceOffsets(), op.getTraceKinds())),
        emitU64Constant(plan, static_cast<uint32_t>(op.getKeyKind())),
        emitU64Constant(plan, op.getKeyWidth())};
    // An element-keyed array also carries its key's element descriptor and
    // equality plan.
    if (op.getKeyKind() == sim::AssocKeyKind::Element) {
      Type key = op.getResult().getType().getKeyType();
      std::optional<sim::ElementDescriptor> descriptor =
          sim::getElementDescriptor(key);
      std::optional<SmallVector<uint64_t>> keyPlan = sim::getAssocKeyPlan(key);
      if (!descriptor || !keyPlan)
        return op.emitOpError("element key has no runtime layout");
      SmallVector<uint8_t> planBytes;
      for (uint64_t word : *keyPlan)
        append64(planBytes, word);
      inputs.append(
          {emitU64Constant(plan, descriptor->typeID),
           emitU64Constant(plan, static_cast<uint32_t>(descriptor->kind)),
           emitU64Constant(plan, static_cast<uint32_t>(descriptor->flags)),
           emitU64Constant(plan, descriptor->valueSize),
           emitU64Constant(plan, descriptor->alignment),
           emitU64Constant(plan, descriptor->bitWidth),
           emitBytesConstant(plan, encodeTrace(descriptor->traceOffsets,
                                               descriptor->traceKinds)),
           emitBytesConstant(plan, planBytes)});
    }
    // Where %p needs them, the pattern plans of the elements and of an element
    // key follow; either can be empty.
    SmallVector<uint8_t> patterns[2];
    Type patternTypes[2] = {op.getResult().getType().getElementType(),
                            op.getKeyKind() == sim::AssocKeyKind::Element
                                ? op.getResult().getType().getKeyType()
                                : Type{}};
    for (auto [type, bytes] : llvm::zip_equal(patternTypes, patterns)) {
      if (!type)
        continue;
      std::optional<SmallVector<uint64_t>> pattern =
          sim::getFixedArrayPatternPlan(type);
      if (!pattern)
        return op.emitOpError("container pattern has no stable layout");
      for (uint64_t word : *pattern)
        append64(bytes, word);
    }
    if (!patterns[0].empty() || !patterns[1].empty())
      for (ArrayRef<uint8_t> bytes : patterns)
        inputs.push_back(emitBytesConstant(plan, bytes));
    return emitIntrinsicRegisters(plan, kIntrinsicAssocCreate, inputs,
                                  {reg(plan, op.getResult())});
  }
  if (isa<sim::SimAssocReadOp, sim::SimAssocTryReadOp>(operation)) {
    // Flags 0 and 1 mean an older read without a location (or with 2 outputs,
    // an entry-only quiet read) and a quiet read. A constant offset needs no
    // register or instruction at the read.
    uint32_t flags = 1;
    if (auto tryRead = dyn_cast<sim::SimAssocTryReadOp>(operation);
        tryRead && tryRead.getEntryOnly()) {
      flags = 0;
    } else if (!isQuietAssocRead(operation)) {
      // A leading zero distinguishes a numbered read from an older
      // file:line:column string. Synthesized reads have no source number.
      auto number = sim::get<sim::metadata::AssocReadSite>(operation);
      uint32_t id = number ? number.getValue().getZExtValue()
                           : nextSyntheticRead--;
      std::string site(5, '\0');
      llvm::support::endian::write32le(site.data() + 1, id);
      site += getAssocReadSite(operation->getLoc());
      uint64_t offset = addRawConstant(llvm::arrayRefFromStringRef(site));
      if (offset > UINT32_MAX - 2)
        return operation->emitOpError(
            "read location exceeds the bytecode offset limit");
      flags = offset + 2;
    }
    // A second result asks for the presence of an entry or default.
    return emitIntrinsic(plan, kIntrinsicAssocRead,
                         llvm::to_vector(operation->getOperands()),
                         SmallVector<Value>(operation->getResults()), flags);
  }
  if (auto op = dyn_cast<sim::SimAssocWriteOp>(operation))
    return emitIntrinsic(plan, kIntrinsicAssocWrite,
                         {op.getArray(), op.getKey(), op.getValue()}, {},
                         op.getOwned() ? 1u : 0u);
  if (auto op = dyn_cast<sim::SimAssocExistsOp>(operation))
    return emitIntrinsic(plan, kIntrinsicAssocExists,
                         {op.getArray(), op.getKey()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimAssocHasDefaultOp>(operation))
    return emitIntrinsic(plan, kIntrinsicAssocHasDefault, {op.getArray()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimAssocDeleteOp>(operation))
    return emitIntrinsic(plan, kIntrinsicAssocDelete,
                         {op.getArray(), op.getKey()}, {});
  if (auto op = dyn_cast<sim::SimAssocSetDefaultOp>(operation))
    return emitIntrinsic(plan, kIntrinsicAssocDefault,
                         {op.getArray(), op.getValue()}, {});
  if (auto op = dyn_cast<sim::SimAssocTraverseOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicAssocTraverse,
        {reg(plan, op.getArray()), reg(plan, op.getKey()),
         emitU64Constant(plan, static_cast<uint64_t>(static_cast<int64_t>(
                                   static_cast<int32_t>(op.getDirection())))),
         emitU64Constant(plan, op.getEndpoint() ? 1 : 0)},
        {reg(plan, op.getResultKey()), reg(plan, op.getSuccess())});
  return std::nullopt;
}

} // namespace talos::bytecode
