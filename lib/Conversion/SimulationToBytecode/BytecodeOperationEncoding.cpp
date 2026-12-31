#include "talos/Dialect/Schedule/ScheduleFields.h"
//===- BytecodeOperationEncoding.cpp - Bytecode instruction selection ----===//

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationSDF.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

using namespace mlir;

namespace talos::bytecode {

LogicalResult Encoder::encodeOperation(FunctionPlan &plan,
                                       Operation *operation) {
  if (std::optional<LogicalResult> encoded =
          encodeArithmeticOperation(plan, operation))
    return *encoded;
  if (auto op = dyn_cast<sim::SimVPIFrameBindOp>(operation)) {
    auto declaration =
        SymbolTable::lookupNearestSymbolFrom<sim::SimVPILocalDeclOp>(
            op, op.getDeclarationAttr());
    if (!declaration)
      return op.emitOpError("local declaration was not preserved");
    return emitIntrinsicRegisters(plan, kIntrinsicVPIFrameBind,
                                  {emitU64Constant(plan, declaration.getId()),
                                   reg(plan, op.getReference())},
                                  {});
  }
  auto binary = [&](uint16_t opcode, Value result, Value left, Value right) {
    emit({opcode, 0, reg(plan, result), reg(plan, left), reg(plan, right)});
    return success();
  };
  // A jump without block arguments to the block encoded next is a fall
  // through: that block's first instruction follows this one (two-tier B3).
  auto fallsThrough = [&](Block *destination) {
    return destination->getArguments().empty() &&
           operation->getBlock()->getNextNode() == destination;
  };
  if (auto branch = dyn_cast<cf::BranchOp>(operation)) {
    if (fallsThrough(branch.getDest()))
      return success();
    auto mapping = addMap(plan, branch.getDest()->getArguments(), plan,
                          branch.getDestOperands());
    uint64_t encoded = emit({Jump, 0, 0, static_cast<uint32_t>(mapping.first),
                             static_cast<uint32_t>(mapping.second)});
    plan.branches.push_back({encoded, branch.getDest()});
    return success();
  }
  if (auto branch = dyn_cast<cf::CondBranchOp>(operation)) {
    auto trueMap = addMap(plan, branch.getTrueDest()->getArguments(), plan,
                          branch.getTrueDestOperands());
    uint64_t conditional = emit({Branch, 0, reg(plan, branch.getCondition()),
                                 static_cast<uint32_t>(trueMap.first),
                                 static_cast<uint32_t>(trueMap.second)});
    plan.branches.push_back({conditional, branch.getTrueDest()});
    if (fallsThrough(branch.getFalseDest()))
      return success();
    auto falseMap = addMap(plan, branch.getFalseDest()->getArguments(), plan,
                           branch.getFalseDestOperands());
    uint64_t fallback = emit({Jump, 0, 0, static_cast<uint32_t>(falseMap.first),
                              static_cast<uint32_t>(falseMap.second)});
    plan.branches.push_back({fallback, branch.getFalseDest()});
    return success();
  }
  if (auto switchOp = dyn_cast<cf::SwitchOp>(operation)) {
    SmallVector<APInt> values;
    if (auto cases = switchOp.getCaseValues())
      llvm::append_range(values, cases->getValues<APInt>());
    auto destinations = switchOp.getCaseDestinations();
    auto caseOperands = switchOp.getCaseOperands();
    if (values.size() != destinations.size() ||
        values.size() != caseOperands.size())
      return switchOp.emitOpError("malformed bytecode switch cases");
    for (auto [value, destination, operands] :
         llvm::zip_equal(values, destinations, caseOperands)) {
      uint32_t caseValue = temporary(plan, switchOp.getFlag().getType());
      uint32_t match =
          temporary(plan, IntegerType::get(operation->getContext(), 1));
      if (caseValue == kInvalidRegister || match == kInvalidRegister)
        return failure();
      emit({Constant, 0, caseValue, 0, 0, 0, 0,
            addConstant(plan.layouts[caseValue], value)});
      emit({Compare, TALOS_RT_DB_CMP_EQ, match, reg(plan, switchOp.getFlag()),
            caseValue});
      auto mapping = addMap(plan, destination->getArguments(), plan, operands);
      uint64_t branch =
          emit({Branch, 0, match, static_cast<uint32_t>(mapping.first),
                static_cast<uint32_t>(mapping.second)});
      plan.branches.push_back({branch, destination});
    }
    auto mapping =
        addMap(plan, switchOp.getDefaultDestination()->getArguments(), plan,
               switchOp.getDefaultOperands());
    uint64_t fallback = emit({Jump, 0, 0, static_cast<uint32_t>(mapping.first),
                              static_cast<uint32_t>(mapping.second)});
    plan.branches.push_back({fallback, switchOp.getDefaultDestination()});
    return success();
  }
  // Calls and returns dominate non-arithmetic UVM code. Handle them before
  // probing the large families of less-common simulation intrinsics.
  if (auto call = dyn_cast<sim::SimCallOp>(operation))
    return encodeCall(plan, call);
  if (auto call = dyn_cast<sim::SimTaskCallOp>(operation))
    return encodeTaskCall(plan, call);
  if (auto call = dyn_cast<sim::SimDPICallOp>(operation))
    return encodeDPICall(plan, call);
  if (auto returnOp = dyn_cast<sim::SimReturnOp>(operation))
    return encodeReturn(plan, returnOp);
  if (std::optional<LogicalResult> encoded =
          encodeClassOperation(plan, operation))
    return *encoded;
  if (std::optional<LogicalResult> encoded =
          encodeManagedReferenceOperation(plan, operation))
    return *encoded;
  if (std::optional<LogicalResult> encoded =
          encodeStringOperation(plan, operation))
    return *encoded;
  if (auto constant = dyn_cast<sim::SimBytesConstantOp>(operation)) {
    ArrayRef<uint8_t> bytes(
        reinterpret_cast<const uint8_t *>(constant.getValue().data()),
        constant.getValue().size());
    emit({Constant, 0, reg(plan, constant.getResult()), 0, 0, 0, 0,
          addBytesConstant(bytes)});
    return success();
  }
  if (auto op = dyn_cast<sim::SimContextRuntimeOp>(operation)) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getExecutionContext())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimStatusCheckOp>(operation)) {
    emit({Fail, 0, 0, reg(plan, op.getStatus())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimFinishOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFinish, {op.getVerbosity()}, {});
  if (isa<sim::SimProgramExitOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProgramExit, {}, {});
  if (auto op = dyn_cast<sim::SimStopOp>(operation))
    return emitIntrinsic(plan, kIntrinsicStop, {op.getVerbosity()}, {});
  if (auto op = dyn_cast<sim::SimFatalOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFatal, {op.getVerbosity()}, {});
  if (isa<sim::SimErrorOp>(operation))
    return emitIntrinsic(plan, kIntrinsicError, {}, {});
  // The interpreter publishes each store itself; merging is optional.
  if (isa<sim::SimPublicationBatchBeginOp, sim::SimPublicationBatchEndOp>(
          operation))
    return success();
  if (auto op = dyn_cast<sim::SimTerminationRequestedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicTerminationRequested, {},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimProgramOwnedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProgramOwned, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimNetCountDriversOp>(operation))
    return emitIntrinsic(plan, kIntrinsicNetCountDrivers, {op.getNet()},
                         {op.getForced(), op.getTotal(), op.getZero(),
                          op.getOne(), op.getUnknown()});
  if (auto op = dyn_cast<sim::SimPassSwitchControlOp>(operation)) {
    if (op.getPassSwitchId() >= UINT32_MAX)
      return op.emitOpError("pass-switch ID exceeds bytecode range"), failure();
    return emitIntrinsic(plan, kIntrinsicPassSwitchControl, {op.getControl()},
                         {}, static_cast<uint32_t>(op.getPassSwitchId()));
  }
  if (auto op = dyn_cast<sim::SimPassSwitchControlDelayedOp>(operation)) {
    if (op.getPassSwitchId() >= UINT32_MAX)
      return op.emitOpError("pass-switch ID exceeds bytecode range"), failure();
    return emitIntrinsic(plan, kIntrinsicPassSwitchControlDelayed,
                         {op.getControl(), op.getTurnOnDelay(),
                          op.getTurnOffDelay(), op.getUnknownDelay()},
                         {}, static_cast<uint32_t>(op.getPassSwitchId()));
  }
  if (auto op = dyn_cast<sim::SimMosDriveDelayedOp>(operation)) {
    if (op.getPassSwitchId() >= UINT32_MAX)
      return op.emitOpError("cannot encode MOS edge identity");
    return emitIntrinsic(plan, kIntrinsicMosDriveDelayed,
                         {op.getControl(), op.getRiseDelay(), op.getFallDelay(),
                          op.getTurnoffDelay()},
                         {}, static_cast<uint32_t>(op.getPassSwitchId()));
  }
  if (auto op = dyn_cast<sim::SimTimeNowOp>(operation))
    return emitIntrinsic(plan, kIntrinsicTimeNow, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimSchedulerCohortOp>(operation))
    return emitIntrinsic(plan, kIntrinsicSchedulerCohort, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimStringOutputFormatOp>(operation))
    return encodeStringOutputFormat(plan, op);
  if (auto op = dyn_cast<sim::SimDisplayOp>(operation))
    return encodeDisplay(plan, op);
  if (auto op = dyn_cast<sim::SimFileOpenMCDOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileOpenMCD, {op.getPath()},
                         {op.getDescriptor()});
  if (auto op = dyn_cast<sim::SimFileOpenOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileOpen, {op.getPath(), op.getMode()},
                         {op.getDescriptor()});
  if (auto op = dyn_cast<sim::SimFileOpenStringMCDOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileOpenStringMCD, {op.getPath()},
                         {op.getDescriptor()});
  if (auto op = dyn_cast<sim::SimFileOpenStringOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileOpenString,
                         {op.getPath(), op.getMode()}, {op.getDescriptor()});
  if (auto op = dyn_cast<sim::SimFileGetlineStringOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileGetlineString,
                         {op.getDescriptor()}, {op.getData(), op.getCount()});
  if (auto op = dyn_cast<sim::SimTimeFormatOp>(operation))
    return emitIntrinsic(
        plan, kIntrinsicTimeFormat,
        {op.getUnits(), op.getFractionDigits(), op.getSuffix(), op.getWidth()},
        {});
  if (auto op = dyn_cast<sim::SimTimeScanScaleOp>(operation)) {
    uint32_t multiplier = emitU64Constant(plan, op.getTimeMultiplier());
    uint32_t precision =
        emitU64Constant(plan, static_cast<uint64_t>(op.getTimePrecision()));
    if (multiplier == kInvalidRegister || precision == kInvalidRegister)
      return op.emitOpError("cannot allocate time scan scale operands");
    return emitIntrinsicRegisters(
        plan, kIntrinsicTimeScanScale,
        {reg(plan, op.getInput()), multiplier, precision},
        {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimPlusargTestOp>(operation))
    return emitIntrinsic(plan, kIntrinsicPlusargTest, {op.getName()},
                         {op.getFound()});
  if (auto op = dyn_cast<sim::SimPlusargValueOp>(operation))
    return emitIntrinsic(plan, kIntrinsicPlusargValue, {op.getPrefix()},
                         {op.getTail(), op.getFound()});
  if (auto op = dyn_cast<sim::SimPlusargScanOp>(operation))
    return emitIntrinsic(plan, kIntrinsicPlusargScan, {op.getFormat()},
                         {op.getTail(), op.getConversion(), op.getFound()});
  if (auto op = dyn_cast<sim::SimSystemOp>(operation))
    return emitIntrinsic(plan, kIntrinsicSystem, {op.getCommand()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileErrorStringOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileErrorString, {op.getDescriptor()},
                         {op.getMessage(), op.getCode()});
  if (auto op = dyn_cast<sim::SimSDFAnnotateOp>(operation)) {
    auto table = sim::encodeSDFAnnotationTable(op, state.storageOffsets);
    if (failed(table))
      return failure();
    ArrayRef<uint8_t> data(reinterpret_cast<const uint8_t *>(table->data()),
                           table->size());
    uint32_t encodedTable = emitBytesConstant(plan, data);
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_SDF_ANNOTATE,
        {reg(plan, op.getPath()), reg(plan, op.getLogPath()), encodedTable},
        {});
  }
  if (auto op = dyn_cast<sim::SimSDFAnnotationLogOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_SDF_ANNOTATION_LOG,
                         {op.getPath(), op.getEntries()}, {});
  if (auto op = dyn_cast<sim::SimFileCloseOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileClose, {op.getDescriptor()}, {});
  if (auto op = dyn_cast<sim::SimFileFlushOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileFlush, {op.getDescriptor()}, {});
  if (auto op = dyn_cast<sim::SimFileGetcOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileGetc, {op.getDescriptor()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileUngetcOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileUngetc,
                         {op.getByte(), op.getDescriptor()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileGetlineOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileGetline, {op.getDescriptor()},
                         {op.getData(), op.getCount()});
  if (auto op = dyn_cast<sim::SimFileReadPackedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileReadPacked, {op.getDescriptor()},
                         {op.getData(), op.getCount()});
  if (auto op = dyn_cast<sim::SimFileReadMemTokenOp>(operation)) {
    uint32_t radix =
        emitU64Constant(plan, static_cast<uint32_t>(op.getRadix()));
    return emitIntrinsicRegisters(plan, kIntrinsicFileReadMemToken,
                                  {reg(plan, op.getDescriptor()), radix},
                                  {reg(plan, op.getData()),
                                   reg(plan, op.getKind()),
                                   reg(plan, op.getAddress())});
  }
  if (auto op = dyn_cast<sim::SimFileEofOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileEof, {op.getDescriptor()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileSeekOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileSeek,
                         {op.getDescriptor(), op.getOffset(), op.getOrigin()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileTellOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileTell, {op.getDescriptor()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileEpochOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileEpoch, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileBoundChannelsOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileBoundChannels,
                         {op.getDescriptor(), op.getEpoch()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimFileRewindOp>(operation))
    return emitIntrinsic(plan, kIntrinsicFileRewind, {op.getDescriptor()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimSpawnOp>(operation)) {
    auto found = indices.find(op.getCallee());
    if (found == indices.end())
      return op.emitOpError("spawn target has no bytecode body");
    FunctionPlan &callee = plans[found->second];
    if (!callee.frame ||
        callee.function.getEntryKind() == sim::EntryKind::Function)
      return op.emitOpError("spawn target is not a simulation process");
    SmallVector<Value> captures(op.getOperands());
    if (found->second > TALOS_RT_INTRINSIC_SPAWN_FUNCTION_MASK)
      return op.emitOpError("spawn target index exceeds bytecode encoding");
    sim::EntryKind entryKind = callee.function.getEntryKind();
    bool primeOnSpawn =
        ::talos::schedule::has<::talos::schedule::Field::PrimeOnSpawn>(
            callee.function);
    if (primeOnSpawn &&
        (!callee.function->hasAttr("internal") ||
         !::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
             callee.function) ||
         entryKind != sim::EntryKind::Fork))
      return op.emitOpError(
          "prime-on-spawn is reserved for internal detached waiters");
    bool startup =
        sim::isUrgentStartupActor(entryKind, callee.function.getHomeRegion());
    bool prioritySignalResume =
        ::talos::schedule::has<::talos::schedule::Field::PrioritySignalResume>(
            callee.function);
    if (prioritySignalResume &&
        !sim::isPrioritySignalResumeActor(callee.function))
      return op.emitOpError(
          "priority signal resume is reserved for internal concurrent "
          "cancellation or abort observers, or Active power observers");
    auto programOwner =
        ::talos::schedule::get<::talos::schedule::Field::ProgramOwnerId>(
            callee.function);
    uint32_t flags =
        found->second | (startup ? TALOS_RT_INTRINSIC_SPAWN_STARTUP : 0) |
        (::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
             callee.function)
             ? TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS
             : 0) |
        (primeOnSpawn ? TALOS_RT_INTRINSIC_SPAWN_PRIME : 0) |
        (prioritySignalResume ? TALOS_RT_INTRINSIC_SPAWN_PRIORITY_SIGNAL : 0) |
        (programOwner ? TALOS_RT_INTRINSIC_SPAWN_PROGRAM : 0);
    SmallVector<uint32_t> inputs;
    llvm::transform(captures, std::back_inserter(inputs),
                    [&](Value value) { return reg(plan, value); });
    if (programOwner) {
      uint32_t owner =
          emitU64Constant(plan, programOwner.getValue().getZExtValue());
      if (owner == kInvalidRegister)
        return op.emitOpError("cannot encode program instance identity");
      inputs.push_back(owner);
    }
    uint32_t intrinsic =
        entryKind == sim::EntryKind::Fork &&
                schedule::has<schedule::Field::InheritHome>(callee.function)
            ? TALOS_RT_INTRINSIC_V1_SPAWN_INHERIT_HOME
            : kIntrinsicSpawn;
    return emitIntrinsicRegisters(plan, intrinsic, inputs,
                                  {reg(plan, op.getProcess())}, flags);
  }
  if (auto op = dyn_cast<sim::SimEventSnapshotMaskOp>(operation)) {
    requiresEventSnapshotFeature = true;
    return emitIntrinsicRegisters(plan,
                                  TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_MASK, {},
                                  {reg(plan, op.getMask())});
  }
  if (isa<sim::SimEventSnapshotFlushOp>(operation)) {
    requiresEventSnapshotFeature = true;
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_FLUSH, {}, {});
  }
  if (auto op = dyn_cast<sim::SimMosAttachDelaySourceOp>(operation)) {
    Type type = op.getSource().getType();
    uint32_t width = emitU64Constant(plan, *sim::getProvenanceSpan(type));
    auto mode = getMosDelayFlags(type, op.getIsSigned(), op.getUnitDelay());
    uint32_t flags = emitU64Constant(plan, mode);
    uint32_t scale = emitU64Constant(plan, op.getScale());
    uint32_t quantum = emitU64Constant(plan, op.getQuantum());
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_MOS_ATTACH_DELAY_SOURCE,
        {reg(plan, op.getSource()), width, flags, scale, quantum}, {},
        op.getPassSwitchId());
  }
  if (auto op = dyn_cast<sim::SimNetAttachDelayEvaluatorOp>(operation)) {
    uint32_t code = emitU64Constant(plan, op.getCodeUnitId());
    if (auto mos = sim::get<sim::metadata::MosTopologyIds>(op)) {
      for (int64_t id : mos.asArrayRef())
        if (failed(emitIntrinsicRegisters(
                plan, TALOS_RT_INTRINSIC_V1_MOS_ATTACH_DELAY_EVALUATOR,
                {code}, {}, static_cast<uint32_t>(id))))
          return failure();
      return success();
    }
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_NET_ATTACH_DELAY_EVALUATOR,
        {reg(plan, op.getNet()), code}, {});
  }
  if (auto op = dyn_cast<sim::SimPowerNBAOp>(operation)) {
    auto binding = op.getGuard().getDefiningOp<sim::SimObserverBindOp>();
    auto found = indices.find(binding.getEvaluator());
    if (found == indices.end())
      return op.emitError("guard has no bytecode body");
    SmallVector<uint32_t> inputs;
    SmallVector<Value> values{op.getValue(),        op.getBacking(),
                              op.getVisible(),      op.getDomainEpochRef(),
                              op.getDomainEpoch(),  op.getStrategyEpochRef(),
                              op.getStrategyEpoch()};
    for (Value value : values)
      inputs.push_back(reg(plan, value));
    uint32_t identity = emitU64Constant(plan, plans[found->second].stableID);
    if (identity == kInvalidRegister)
      return op.emitError("cannot encode guard identity");
    inputs.push_back(identity);
    if (op.getDelay())
      inputs.push_back(reg(plan, op.getDelay()));
    return emitIntrinsicRegisters(plan, TALOS_RT_INTRINSIC_V1_POWER_NBA, inputs,
                                  {});
  }
  if (auto op = dyn_cast<sim::SimPowerNBAViewOp>(operation)) {
    auto binding = op.getGuard().getDefiningOp<sim::SimObserverBindOp>();
    auto found = indices.find(binding.getEvaluator());
    if (found == indices.end())
      return op.emitError("guard has no bytecode body");
    SmallVector<uint32_t> inputs;
    SmallVector<Value> values{
        op.getValue(),          op.getRoot(),        op.getStart(),
        op.getLower(),          op.getUpper(),       op.getValid(),
        op.getDomainEpochRef(), op.getDomainEpoch(), op.getStrategyEpochRef(),
        op.getStrategyEpoch()};
    for (Value value : values)
      inputs.push_back(reg(plan, value));
    uint32_t width =
        emitU64Constant(plan, *analysis::getSimulationStorageBitWidth(
                                  op.getRoot().getType().getElementType()));
    uint32_t identity = emitU64Constant(plan, plans[found->second].stableID);
    if (width == kInvalidRegister || identity == kInvalidRegister)
      return op.emitError("cannot encode view root width or guard identity");
    inputs.append({width, identity});
    if (op.getDelay())
      inputs.push_back(reg(plan, op.getDelay()));
    return emitIntrinsicRegisters(plan, TALOS_RT_INTRINSIC_V1_POWER_NBA_VIEW,
                                  inputs, {});
  }
  if (auto op = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
    SmallVector<Value> inputs{op.getValue(), op.getDestination()};
    if (op.getDelay())
      inputs.push_back(op.getDelay());
    Type valueType = op.getValue().getType();
    SmallVector<sim::RealFieldSpan, 4> realSpans;
    if (!sim::collectRealFieldSpans(valueType, realSpans))
      return op.emitOpError("cannot compute real-field layout for NBA");
    schedule::NBASiteAttr site = op.getSiteAttr();
    bool staticallyStaged =
        site && staticNBASites.contains(site.getId()) &&
        !op.getClockingOutputAttr() &&
        !isa<sim::StringType, FloatType>(valueType) &&
        !sim::isManagedHandleType(valueType) && !op.getDelay() &&
        !site.getTiming() &&
        site.getStorage() != schedule::ComputeNBAStorageKind::DynamicFrontier;
    if (!isa<FloatType>(valueType) && !realSpans.empty() &&
        !staticallyStaged) {
      uint32_t delayReg =
          op.getDelay() ? reg(plan, op.getDelay()) : emitU64Constant(plan, 0);
      uint64_t clockingID =
          op.getClockingOutputAttr()
              ? op.getClockingOutputAttr().getValue().getZExtValue()
              : UINT64_MAX;
      uint32_t clockingReg = emitU64Constant(plan, clockingID);
      if (delayReg == kInvalidRegister || clockingReg == kInvalidRegister)
        return op.emitOpError("cannot encode real-aggregate NBA header");
      SmallVector<uint32_t> inputRegisters{reg(plan, op.getValue()),
                                           reg(plan, op.getDestination()),
                                           delayReg, clockingReg};
      for (const sim::RealFieldSpan &span : realSpans) {
        uint64_t meta = (static_cast<uint64_t>(span.repeatCount) << 32) |
                        (static_cast<uint64_t>(span.flags) << 16) |
                        span.bitWidth;
        uint32_t offReg = emitU64Constant(plan, span.bitOffset);
        uint32_t strideReg = emitU64Constant(plan, span.bitStride);
        uint32_t metaReg = emitU64Constant(plan, meta);
        if (offReg == kInvalidRegister || strideReg == kInvalidRegister ||
            metaReg == kInvalidRegister)
          return op.emitOpError("cannot encode real-aggregate NBA span");
        inputRegisters.append({offReg, strideReg, metaReg});
      }
      return emitIntrinsicRegisters(plan, kIntrinsicRealAggregateNBA,
                                    inputRegisters, {});
    }
    if (auto clockingOutput = op.getClockingOutputAttr()) {
      uint32_t identity =
          emitU64Constant(plan, clockingOutput.getValue().getZExtValue());
      if (identity == kInvalidRegister)
        return op.emitOpError("cannot encode clocking output identity");
      SmallVector<uint32_t> inputRegisters;
      llvm::transform(inputs, std::back_inserter(inputRegisters),
                      [&](Value value) { return reg(plan, value); });
      inputRegisters.push_back(identity);
      return emitIntrinsicRegisters(plan, kIntrinsicClockingNBA, inputRegisters,
                                    {});
    }
    if (!staticallyStaged)
      return emitIntrinsic(plan, kIntrinsicNBA, inputs, {});
    uint32_t siteRegister = emitU64Constant(plan, site.getId());
    if (siteRegister == kInvalidRegister)
      return op.emitOpError("cannot encode static NBA site identity");
    SmallVector<uint32_t> inputRegisters;
    llvm::transform(inputs, std::back_inserter(inputRegisters),
                    [&](Value value) { return reg(plan, value); });
    inputRegisters.push_back(siteRegister);
    return emitIntrinsicRegisters(plan, kIntrinsicStaticNBA, inputRegisters,
                                  {});
  }
  if (auto op = dyn_cast<sim::SimContinuousUpdateOp>(operation)) {
    SmallVector<uint32_t> inputs{emitU64Constant(plan, op.getCodeUnitId()),
                                 emitU64Constant(plan, op.getComponent()),
                                 reg(plan, op.getDelay())};
    for (auto [target, value, raw] :
         llvm::zip_equal(op.getTargets(), op.getValues(), op.getRawDrivers())) {
      uint32_t flags =
          getContinuousLeafFlags(isa<sim::DriverType>(target.getType()), raw,
                                 op.getDeferResolution(), value.getType());
      inputs.append(
          {reg(plan, target), reg(plan, value), emitU64Constant(plan, flags)});
    }
    for (Value value : op.getIgnored())
      inputs.push_back(reg(plan, value));
    if (llvm::is_contained(inputs, kInvalidRegister))
      return op.emitOpError("cannot encode continuous update");
    return emitIntrinsicRegisters(plan, TALOS_RT_INTRINSIC_V1_CONTINUOUS_UPDATE,
                                  inputs, {});
  }
  if (auto op = dyn_cast<sim::SimDriverDriveInertialOp>(operation)) {
    uint32_t codeUnit = emitU64Constant(plan, op.getCodeUnitId());
    uint32_t component = emitU64Constant(plan, op.getComponent());
    uint32_t flags = emitU64Constant(
        plan,
        getInertialDriverFlags(op.getValue().getType(),
                               sim::has<sim::metadata::UserNetRawDrive>(op),
                               op.getDeferResolution(), op.getVectorDelay()));
    if (codeUnit == kInvalidRegister || component == kInvalidRegister ||
        flags == kInvalidRegister)
      return op.emitOpError("cannot encode inertial driver identity");
    return emitIntrinsicRegisters(
        plan, kIntrinsicInertialDriver,
        {reg(plan, op.getValue()), reg(plan, op.getDriver()),
         reg(plan, op.getRiseDelay()), reg(plan, op.getFallDelay()),
         reg(plan, op.getTurnoffDelay()), codeUnit, component, flags},
        {});
  }
  if (auto op = dyn_cast<sim::SimDriverDriveInertialPathOp>(operation)) {
    bool pulseControlled = static_cast<bool>(op.getPulseTransitionMasks());
    uint32_t codeUnit = emitU64Constant(plan, op.getCodeUnitId());
    uint32_t component = emitU64Constant(plan, op.getComponent());
    uint32_t group = emitU64Constant(plan, op.getGroup());
    uint32_t groupCount = emitU64Constant(plan, op.getGroupCount());
    uint32_t pulseReject =
        pulseControlled ? emitU64Constant(plan, op.getPulseReject()) : 0;
    uint32_t pulseError =
        pulseControlled ? emitU64Constant(plan, op.getPulseError()) : 0;
    uint32_t flags = emitU64Constant(
        plan,
        (op.getDeferResolution() ? TALOS_RT_INERTIAL_DRIVER_DEFER_RESOLUTION
                                 : 0) |
            (sim::has<sim::metadata::UserNetRawDrive>(op)
                 ? TALOS_RT_INERTIAL_DRIVER_PUBLISH_RAW
                 : 0) |
            (op.getPulseOnDetect() ? TALOS_RT_INERTIAL_PATH_ON_DETECT : 0) |
            (op.getPulseShowCancelled() ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                                        : 0) |
            (op.getPulseTransitionMasks()
                 ? TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS
                 : 0));
    if (codeUnit == kInvalidRegister || component == kInvalidRegister ||
        group == kInvalidRegister || groupCount == kInvalidRegister ||
        (pulseControlled &&
         (pulseReject == kInvalidRegister || pulseError == kInvalidRegister)) ||
        flags == kInvalidRegister)
      return op.emitOpError("cannot encode inertial path identity");
    if (!pulseControlled)
      return emitIntrinsicRegisters(
          plan, kIntrinsicInertialPathDriver,
          {reg(plan, op.getValue()), reg(plan, op.getDriver()),
           reg(plan, op.getActiveMask()), reg(plan, op.getRiseMask()),
           reg(plan, op.getFallMask()), reg(plan, op.getTurnoffMask()),
           reg(plan, op.getRiseDelay()), reg(plan, op.getFallDelay()),
           reg(plan, op.getTurnoffDelay()), codeUnit, component, group,
           groupCount, flags},
          {});
    return emitIntrinsicRegisters(
        plan, kIntrinsicInertialPathDriver,
        {reg(plan, op.getValue()), reg(plan, op.getDriver()),
         reg(plan, op.getActiveMask()), reg(plan, op.getRiseMask()),
         reg(plan, op.getFallMask()), reg(plan, op.getTurnoffMask()),
         reg(plan, op.getRiseDelay()), reg(plan, op.getFallDelay()),
         reg(plan, op.getTurnoffDelay()), codeUnit, component, group,
         groupCount, flags, pulseReject, pulseError,
         reg(plan, op.getPulseTransitionMasks() ? op.getPulseTransitionMasks()
                                                : op.getActiveMask())},
        {});
  }
  if (auto op = dyn_cast<sim::SimRefStoreInertialPathOp>(operation)) {
    bool pulseControlled = static_cast<bool>(op.getPulseTransitionMasks());
    uint32_t siteID = emitU64Constant(plan, op.getSiteId());
    uint32_t component = emitU64Constant(plan, op.getComponent());
    uint32_t group = emitU64Constant(plan, op.getGroup());
    uint32_t groupCount = emitU64Constant(plan, op.getGroupCount());
    uint32_t nonblocking = emitU64Constant(plan, op.getNonblocking());
    uint32_t pulseReject =
        pulseControlled ? emitU64Constant(plan, op.getPulseReject()) : 0;
    uint32_t pulseError =
        pulseControlled ? emitU64Constant(plan, op.getPulseError()) : 0;
    uint32_t pulseFlags = emitU64Constant(
        plan,
        (op.getPulseOnDetect() ? TALOS_RT_INERTIAL_PATH_ON_DETECT : 0) |
            (op.getPulseShowCancelled() ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                                        : 0) |
            (op.getPulseTransitionMasks()
                 ? TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS
                 : 0));
    if (siteID == kInvalidRegister || component == kInvalidRegister ||
        group == kInvalidRegister || groupCount == kInvalidRegister ||
        nonblocking == kInvalidRegister ||
        (pulseControlled &&
         (pulseReject == kInvalidRegister || pulseError == kInvalidRegister)) ||
        pulseFlags == kInvalidRegister)
      return op.emitOpError("cannot encode inertial path storage identity");
    if (!pulseControlled)
      return emitIntrinsicRegisters(
          plan, kIntrinsicInertialPathStorage,
          {reg(plan, op.getValue()), reg(plan, op.getReference()),
           reg(plan, op.getWriteMask()), reg(plan, op.getActiveMask()),
           reg(plan, op.getRiseMask()), reg(plan, op.getFallMask()),
           reg(plan, op.getTurnoffMask()), reg(plan, op.getRiseDelay()),
           reg(plan, op.getFallDelay()), reg(plan, op.getTurnoffDelay()),
           siteID, component, group, groupCount, nonblocking},
          {});
    return emitIntrinsicRegisters(
        plan, kIntrinsicInertialPathStorage,
        {reg(plan, op.getValue()), reg(plan, op.getReference()),
         reg(plan, op.getWriteMask()), reg(plan, op.getActiveMask()),
         reg(plan, op.getRiseMask()), reg(plan, op.getFallMask()),
         reg(plan, op.getTurnoffMask()), reg(plan, op.getRiseDelay()),
         reg(plan, op.getFallDelay()), reg(plan, op.getTurnoffDelay()), siteID,
         component, group, groupCount, nonblocking, pulseFlags, pulseReject,
         pulseError,
         reg(plan, op.getPulseTransitionMasks() ? op.getPulseTransitionMasks()
                                                : op.getActiveMask())},
        {});
  }
  if (auto op = dyn_cast<sim::SimProceduralPathRegisterOp>(operation)) {
    uint64_t conditionObserverID = 0;
    sim::SimObserverBindOp condBinding;
    if (Value cond = op.getCondition()) {
      condBinding = cond.getDefiningOp<sim::SimObserverBindOp>();
      auto evaluator =
          condBinding ? indices.find(condBinding.getEvaluator()) : indices.end();
      if (!condBinding || evaluator == indices.end() ||
          !condBinding.getDependencies().empty() ||
          condBinding.getCaptures().size() > UINT32_MAX)
        return op.emitOpError(
            "procedural path condition observer has malformed bytecode metadata");
      conditionObserverID = plans[evaluator->second].stableID;
    }
    bool pulseControlled = false;
    for (size_t i = 0; i != 12; ++i)
      if (op.getPulseReject()[i] != op.getDelays()[i] ||
          op.getPulseError()[i] != op.getDelays()[i])
        pulseControlled = true;
    uint32_t flags =
        (op.getSdfDelayCells().size() == 12
             ? TALOS_RT_PROCEDURAL_PATH_SDF_TRANSITIONS
             : 0) |
        (op.getFull() ? TALOS_RT_PROCEDURAL_PATH_FULL : 0) |
        (op.getEdgeSensitive() ? TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE : 0) |
        ((static_cast<uint32_t>(op.getEdgeIdentifier()) & 3u)
         << TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT) |
        ((static_cast<uint32_t>(op.getConditionKind()) & 3u)
         << TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT) |
        (op.getPulseOnDetect() ? TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT : 0) |
        (op.getPulseShowCancelled()
             ? TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED
             : 0) |
        (pulseControlled ? TALOS_RT_PROCEDURAL_PATH_PULSE_CONTROLLED : 0);
    SmallVector<uint32_t> inputs;
    inputs.push_back(reg(plan, op.getDestination()));
    inputs.push_back(emitU64Constant(plan, op.getOutputRootWidth()));
    inputs.push_back(emitU64Constant(plan, op.getSiteId()));
    inputs.push_back(emitU64Constant(plan, op.getOutputLow()));
    inputs.push_back(emitU64Constant(plan, op.getOutputWidth()));
    inputs.push_back(emitU64Constant(plan, flags));
    inputs.push_back(emitU64Constant(
        plan, static_cast<uint64_t>(static_cast<int64_t>(op.getConditionGroup()))));
    inputs.push_back(emitU64Constant(plan, conditionObserverID));
    inputs.push_back(emitU64Constant(
        plan, condBinding ? condBinding.getCaptures().size() : 0));
    inputs.push_back(emitU64Constant(plan, op.getInputs().size()));
    for (int64_t d : op.getDelays())
      inputs.push_back(emitU64Constant(plan, static_cast<uint64_t>(d)));
    for (int64_t r : op.getPulseReject())
      inputs.push_back(emitU64Constant(plan, static_cast<uint64_t>(r)));
    for (int64_t e : op.getPulseError())
      inputs.push_back(emitU64Constant(plan, static_cast<uint64_t>(e)));
    for (size_t i = 0; i != op.getInputs().size(); ++i) {
      inputs.push_back(reg(plan, op.getInputs()[i]));
      inputs.push_back(
          emitU64Constant(plan, static_cast<uint64_t>(op.getInputLows()[i])));
      inputs.push_back(
          emitU64Constant(plan, static_cast<uint64_t>(op.getInputWidths()[i])));
      inputs.push_back(
          emitU64Constant(plan, static_cast<uint64_t>(op.getInputLsbs()[i])));
    }
    if (condBinding)
      for (Value capture : condBinding.getCaptures())
        inputs.push_back(reg(plan, capture));
    for (Value cell : op.getSdfDelayCells())
      inputs.push_back(reg(plan, cell));
    return emitIntrinsicRegisters(plan, kIntrinsicProceduralPathRegister,
                                  inputs, {});
  }
  if (auto op = dyn_cast<sim::SimRefStoreProceduralPathOp>(operation)) {
    uint32_t siteID = emitU64Constant(plan, op.getSiteId());
    uint32_t nonblocking = emitU64Constant(plan, op.getNonblocking() ? 1 : 0);
    uint32_t delay =
        op.getDelay() ? reg(plan, op.getDelay()) : emitU64Constant(plan, 0);
    if (siteID == kInvalidRegister || nonblocking == kInvalidRegister ||
        delay == kInvalidRegister)
      return op.emitOpError("cannot encode procedural path store identity");
    return emitIntrinsicRegisters(
        plan, kIntrinsicProceduralPathStore,
        {reg(plan, op.getValue()), reg(plan, op.getReference()), siteID,
         nonblocking, delay},
        {});
  }
  if (auto op =
          dyn_cast<sim::SimDriverDriveInertialStrengthPairOp>(operation)) {
    uint32_t codeUnit = emitU64Constant(plan, op.getCodeUnitId());
    uint32_t component = emitU64Constant(plan, op.getComponent());
    if (codeUnit == kInvalidRegister || component == kInvalidRegister)
      return op.emitOpError("cannot encode inertial strength-pair identity");
    return emitIntrinsicRegisters(
        plan, kIntrinsicInertialDriverStrengthPair,
        {reg(plan, op.getLowValue()), reg(plan, op.getLowDriver()),
         reg(plan, op.getHighValue()), reg(plan, op.getHighDriver()),
         reg(plan, op.getTransitionValue()), reg(plan, op.getRiseDelay()),
         reg(plan, op.getFallDelay()), reg(plan, op.getTurnoffDelay()),
         codeUnit, component},
        {});
  }
  if (auto op =
          dyn_cast<sim::SimDriverDriveInertialPathStrengthPairOp>(operation)) {
    uint32_t codeUnit = emitU64Constant(plan, op.getCodeUnitId());
    uint32_t component = emitU64Constant(plan, op.getComponent());
    uint32_t group = emitU64Constant(plan, op.getGroup());
    uint32_t groupCount = emitU64Constant(plan, op.getGroupCount());
    bool pulseControlled = static_cast<bool>(op.getPulseTransitionMasks());
    uint32_t pulseFlags =
        pulseControlled
            ? emitU64Constant(plan,
                              TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS |
                                  (op.getPulseOnDetect()
                                       ? TALOS_RT_INERTIAL_PATH_ON_DETECT
                                       : 0) |
                                  (op.getPulseShowCancelled()
                                       ? TALOS_RT_INERTIAL_PATH_SHOW_CANCELLED
                                       : 0))
            : 0;
    uint32_t pulseReject =
        pulseControlled ? emitU64Constant(plan, op.getPulseReject()) : 0;
    uint32_t pulseError =
        pulseControlled ? emitU64Constant(plan, op.getPulseError()) : 0;
    if (codeUnit == kInvalidRegister || component == kInvalidRegister ||
        group == kInvalidRegister || groupCount == kInvalidRegister ||
        (pulseControlled &&
         (pulseFlags == kInvalidRegister || pulseReject == kInvalidRegister ||
          pulseError == kInvalidRegister)))
      return op.emitOpError("cannot encode inertial strength-path identity");
    SmallVector<uint32_t> inputs{reg(plan, op.getLowValue()),
                                 reg(plan, op.getLowDriver()),
                                 reg(plan, op.getHighValue()),
                                 reg(plan, op.getHighDriver()),
                                 reg(plan, op.getTransitionValue()),
                                 reg(plan, op.getActiveMask()),
                                 reg(plan, op.getRiseMask()),
                                 reg(plan, op.getFallMask()),
                                 reg(plan, op.getTurnoffMask()),
                                 reg(plan, op.getRiseDelay()),
                                 reg(plan, op.getFallDelay()),
                                 reg(plan, op.getTurnoffDelay()),
                                 codeUnit,
                                 component,
                                 group,
                                 groupCount};
    if (pulseControlled) {
      inputs.push_back(pulseFlags);
      inputs.push_back(pulseReject);
      inputs.push_back(pulseError);
      inputs.push_back(reg(plan, op.getPulseTransitionMasks()));
    }
    return emitIntrinsicRegisters(plan, kIntrinsicInertialPathStrengthPair,
                                  inputs, {});
  }
  if (auto op = dyn_cast<sim::SimEventTriggerOp>(operation)) {
    SmallVector<Value> inputs{op.getEvent()};
    if (op.getDelay())
      inputs.push_back(op.getDelay());
    if (op.getReplaceable())
      return emitIntrinsic(plan, kIntrinsicEventReplaceAfter, inputs, {});
    return emitIntrinsic(plan, kIntrinsicEventTrigger, inputs, {},
                         op.getNonblocking() ? 1 : 0);
  }
  if (auto op = dyn_cast<sim::SimEventTriggeredOp>(operation))
    return emitIntrinsic(plan, kIntrinsicEventTriggered, {op.getEvent()},
                         {op.getResult()});
  if (auto op = dyn_cast<sim::SimWaitOrderFailedOp>(operation))
    return emitIntrinsic(plan, kIntrinsicWaitOrderFailed, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimClockOccurrenceConsumeOp>(operation))
    return emitIntrinsic(plan, kIntrinsicClockOccurrenceConsume, {},
                         {op.getMask()},
                         static_cast<uint32_t>(op.getOccurrenceSite()));
  if (auto op = dyn_cast<sim::SimTimeStepNotifyOp>(operation))
    return emitIntrinsic(plan, kIntrinsicTimeStepNotify, {op.getStep()}, {},
                         op.getOnce());
  if (auto op = dyn_cast<sim::SimClockingOutputTrackOp>(operation)) {
    uint32_t width = emitU64Constant(plan, op.getWidth());
    if (width == kInvalidRegister)
      return op.emitOpError("cannot encode clocking output width");
    return emitIntrinsicRegisters(plan, kIntrinsicClockingOutputTrack,
                                  {reg(plan, op.getClock()), width}, {},
                                  static_cast<uint32_t>(op.getEdge()));
  }
  if (auto op = dyn_cast<sim::SimClockingOutputCurrentOp>(operation)) {
    uint32_t width = emitU64Constant(plan, op.getWidth());
    if (width == kInvalidRegister)
      return op.emitOpError("cannot encode clocking output width");
    return emitIntrinsicRegisters(plan, kIntrinsicClockingOutputCurrent,
                                  {reg(plan, op.getClock()), width},
                                  {reg(plan, op.getCurrent())},
                                  static_cast<uint32_t>(op.getEdge()));
  }
  if (auto op = dyn_cast<sim::SimClockingBlockEventPendingOp>(operation)) {
    uint32_t width = emitU64Constant(plan, op.getWidth());
    if (width == kInvalidRegister)
      return op.emitOpError("cannot encode clocking block event width");
    return emitIntrinsicRegisters(plan, kIntrinsicClockingBlockEventPending,
                                  {reg(plan, op.getClock()), width},
                                  {reg(plan, op.getPending())},
                                  static_cast<uint32_t>(op.getEdge()));
  }
  if (auto op = dyn_cast<sim::SimClockingBlockEventOccurredOp>(operation)) {
    uint32_t width = emitU64Constant(plan, op.getWidth());
    if (width == kInvalidRegister)
      return op.emitOpError("cannot encode clocking block event width");
    return emitIntrinsicRegisters(plan, kIntrinsicClockingBlockEventOccurred,
                                  {reg(plan, op.getClock()), width},
                                  {reg(plan, op.getOccurred())},
                                  static_cast<uint32_t>(op.getEdge()));
  }
  if (auto op = dyn_cast<sim::SimNoChangeUpdateOp>(operation)) {
    return emitIntrinsic(plan, kIntrinsicNoChangeUpdate,
                         {op.getMask(), op.getStartOffset(), op.getEndOffset()},
                         {op.getReports()},
                         static_cast<uint32_t>(op.getOccurrenceSite()));
  }
  if (auto op = dyn_cast<sim::SimEventEqualOp>(operation)) {
    // Event equality compares the shared synchronization identity. Record
    // bounds vary with the way a handle entered a frame or reference cell.
    Type word = IntegerType::get(op.getContext(), 64);
    uint32_t left = temporary(plan, word), right = temporary(plan, word);
    if (left == kInvalidRegister || right == kInvalidRegister)
      return op.emitOpError("cannot allocate event identity registers");
    emit({HandleID, 0, left, reg(plan, op.getLhs())});
    emit({HandleID, 0, right, reg(plan, op.getRhs())});
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getResult()), left, right});
    return success();
  }
  if (auto op = dyn_cast<sim::SimProcessNullOp>(operation)) {
    Layout layout = plan.layouts[reg(plan, op.getResult())];
    emit({Constant, 0, reg(plan, op.getResult()), 0, 0, 0, 0,
          addConstant(layout, APInt(64, 0))});
    return success();
  }
  if (auto op = dyn_cast<sim::SimVirtualInterfaceNullOp>(operation)) {
    Layout layout = plan.layouts[reg(plan, op.getResult())];
    emit({Constant, 0, reg(plan, op.getResult()), 0, 0, 0, 0,
          addConstant(layout, APInt(64, 0))});
    return success();
  }
  if (auto op = dyn_cast<sim::SimChandleNullOp>(operation)) {
    Layout layout = plan.layouts[reg(plan, op.getResult())];
    emit({Constant, 0, reg(plan, op.getResult()), 0, 0, 0, 0,
          addConstant(layout, APInt(64, 0))});
    return success();
  }
  if (auto op = dyn_cast<sim::SimVirtualInterfaceBindOp>(operation)) {
    Layout layout = plan.layouts[reg(plan, op.getResult())];
    emit({Constant, 0, reg(plan, op.getResult()), 0, 0, 0, 0,
          addConstant(layout, APInt(64, op.getScopeId()))});
    return success();
  }
  if (auto op = dyn_cast<sim::SimVirtualInterfaceCastOp>(operation)) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimVirtualInterfaceScopeOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getInput()), kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<sim::SimVirtualInterfaceEqualOp>(operation)) {
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getEqual()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimChandleEqualOp>(operation)) {
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getEqual()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimProcessCurrentOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProcessCurrent, {}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimProcessEqualOp>(operation)) {
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getEqual()),
          reg(plan, op.getLhs()), reg(plan, op.getRhs())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimProcessStatusOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProcessStatus, {op.getProcess()},
                         {op.getStatus()});
  if (auto op = dyn_cast<sim::SimProcessEventPendingOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_PROCESS_EVENT_PENDING,
                         {op.getProcess()}, {op.getPending()});
  if (auto op = dyn_cast<sim::SimProcessRandomStateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProcessRandomGet, {op.getProcess()},
                         {op.getState(), op.getIncrement()});
  if (auto op = dyn_cast<sim::SimProcessSetRandomStateOp>(operation))
    return emitIntrinsic(plan, kIntrinsicProcessRandomSet,
                         {op.getProcess(), op.getState(), op.getIncrement()},
                         {});
  if (std::optional<LogicalResult> encoded =
          encodeContainerOperation(plan, operation))
    return *encoded;
  if (std::optional<LogicalResult> encoded =
          encodeCoverageOperation(plan, operation))
    return *encoded;
  if (auto constant = dyn_cast<sim::SimLogicConstantOp>(operation)) {
    APInt unknown = constant.getUnknown();
    return emitConstant(plan, constant.getResult(), constant.getValue(),
                        &unknown);
  }
  if (auto op = dyn_cast<sim::SimLogicCountBitsOp>(operation)) {
    uint32_t input = reg(plan, op.getInput());
    if (auto stream = sim::getFixedBitStreamPlan(op.getInput().getType());
        stream && (*stream)[2] != (*stream)[3]) {
      uint32_t packed =
          temporary(plan, sim::LogicType::get(op.getContext(), (*stream)[3]));
      if (packed == kInvalidRegister)
        return failure();
      SmallVector<uint8_t> bytes;
      for (uint64_t word : *stream)
        append64(bytes, word);
      requiresContainerBitstreamFeature = true;
      if (failed(emitIntrinsicRegisters(
              plan, kIntrinsicAggregateExportBitstream,
              {input, emitBytesConstant(plan, bytes)}, {packed})))
        return failure();
      input = packed;
    }
    SmallVector<uint32_t> inputs{input};
    for (Value control : op.getControls())
      inputs.push_back(reg(plan, control));
    return emitIntrinsicRegisters(plan, kIntrinsicCountBits, inputs,
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimLogicClog2Op>(operation))
    return emitIntrinsic(plan, kIntrinsicClog2, {op.getInput()},
                         {op.getResult()});
  if (auto constant = dyn_cast<sim::SimTimeConstantOp>(operation)) {
    APInt value(64, constant.getValue());
    return emitConstant(plan, constant.getResult(), value);
  }
  if (auto add = dyn_cast<sim::SimTimeAddOp>(operation))
    return binary(Add, add.getResult(), add.getLhs(), add.getRhs());
  if (auto min = dyn_cast<sim::SimTimeMinOp>(operation)) {
    uint32_t less = temporary(plan, IntegerType::get(min.getContext(), 1));
    if (less == kInvalidRegister)
      return failure();
    uint32_t left = reg(plan, min.getLhs());
    uint32_t right = reg(plan, min.getRhs());
    emit({Compare, TALOS_RT_DB_CMP_ULT, less, left, right});
    emit({Select, TALOS_RT_DB_SELECT_BINARY, reg(plan, min.getResult()), left,
          right, less});
    return success();
  }
  if (auto ticks = dyn_cast<sim::SimTimeTicksOp>(operation)) {
    emit({Move, 0, reg(plan, ticks.getResult()), reg(plan, ticks.getDelay())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimTimeIsZeroOp>(operation)) {
    uint32_t zero = temporary(plan, IntegerType::get(op.getContext(), 64));
    if (zero == kInvalidRegister)
      return failure();
    emit({Constant, 0, zero, 0, 0, 0, 0,
          addConstant(plan.layouts[zero], APInt(64, 0))});
    emit({Compare, TALOS_RT_DB_CMP_EQ, reg(plan, op.getResult()),
          reg(plan, op.getInput()), zero});
    return success();
  }
  if (auto op = dyn_cast<sim::SimTimeToRealOp>(operation)) {
    uint32_t scale = temporary(plan, IntegerType::get(op.getContext(), 64));
    if (scale == kInvalidRegister)
      return failure();
    emit({Constant, 0, scale, 0, 0, 0, 0,
          addConstant(plan.layouts[scale], APInt(64, op.getScale()))});
    return emitIntrinsicRegisters(plan, kIntrinsicTimeToReal,
                                  {reg(plan, op.getInput()), scale},
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimTimeFromRealOp>(operation)) {
    Type i64 = IntegerType::get(op.getContext(), 64);
    uint32_t scale = temporary(plan, i64);
    uint32_t quantum = temporary(plan, i64);
    if (scale == kInvalidRegister || quantum == kInvalidRegister)
      return failure();
    emit({Constant, 0, scale, 0, 0, 0, 0,
          addConstant(plan.layouts[scale], APInt(64, op.getScale()))});
    emit({Constant, 0, quantum, 0, 0, 0, 0,
          addConstant(plan.layouts[quantum], APInt(64, op.getQuantum()))});
    return emitIntrinsicRegisters(plan, kIntrinsicTimeFromReal,
                                  {reg(plan, op.getInput()), scale, quantum},
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimRealFromIntegerOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRealFromInteger, {op.getInput()},
                         {op.getResult()}, op.getIsSigned() ? 1 : 0);
  if (auto op = dyn_cast<sim::SimRealToIntegerOp>(operation))
    return emitIntrinsic(plan, kIntrinsicRealToInteger, {op.getInput()},
                         {op.getResult()}, op.getIsSigned() ? 1 : 0);
  if (auto scale = dyn_cast<sim::SimTimeScaleOp>(operation)) {
    if (scale.getScale() == 1)
      return success();
    uint32_t multiplier = temporary(plan, scale.getResult().getType());
    if (multiplier == kInvalidRegister)
      return failure();
    APInt value(64, scale.getScale());
    emit({Constant, 0, multiplier, 0, 0, 0, 0,
          addConstant(plan.layouts[multiplier], value)});
    emit({Mul, 0, reg(plan, scale.getResult()), reg(plan, scale.getInput()),
          multiplier});
    return success();
  }
  if (isa<sim::SimLogicFromBitsOp, sim::SimLogicToBitsOp,
          sim::SimAggregateBitsOp, sim::SimPackedFlattenOp,
          sim::SimPackedUnflattenOp, sim::SimLogicResizeOp>(operation) &&
      reg(plan, operation->getResult(0)) == reg(plan, operation->getOperand(0)))
    // The planner gave the result its operand's register (equal layouts).
    return success();
  if (isa<sim::SimLogicFromBitsOp, sim::SimLogicToBitsOp,
          sim::SimAggregateBitsOp, sim::SimPackedFlattenOp,
          sim::SimPackedUnflattenOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND,
          reg(plan, operation->getResult(0)),
          reg(plan, operation->getOperand(0)), kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicResizeOp>(operation)) {
    emit({Extract,
          static_cast<uint16_t>(op.getIsSigned()
                                    ? TALOS_RT_DB_EXTRACT_SIGN_EXTEND
                                    : TALOS_RT_DB_EXTRACT_ZERO_EXTEND),
          reg(plan, op.getResult()), reg(plan, op.getInput()),
          kInvalidRegister});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicIsTrueOp>(operation)) {
    emit({Reduce, TALOS_RT_DB_REDUCE_IS_TRUE, reg(plan, op.getResult()),
          reg(plan, op.getInput())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicMuxOp>(operation)) {
    // An unknown condition merges the arms bitwise, which writes X into the
    // destination. That is only encodable while the value registers keep a
    // four-state plane; two-state ones were proven X-free, and because the
    // result's proof folds in the condition, the merge is then unreachable.
    uint32_t result = reg(plan, op.getResult());
    bool fourState =
        result == kInvalidRegister || plan.layouts[result].kind == Logic;
    emit({Select,
          static_cast<uint16_t>(fourState ? TALOS_RT_DB_SELECT_FOUR_STATE
                                          : TALOS_RT_DB_SELECT_BINARY),
          result, reg(plan, op.getTrueValue()), reg(plan, op.getFalseValue()),
          reg(plan, op.getCondition())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicBitwiseMuxOp>(operation)) {
    // Per-bit selection; X/Z condition bits merge the operand bits as an
    // unknown logic.mux condition does (Table 11-20).
    emit({Select, TALOS_RT_DB_SELECT_BITWISE, reg(plan, op.getResult()),
          reg(plan, op.getTrueValue()), reg(plan, op.getFalseValue()),
          reg(plan, op.getCondition())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicUnaryOp>(operation)) {
    switch (op.getKind()) {
    case sim::UnaryKind::Plus:
      emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
      break;
    case sim::UnaryKind::BitNot:
      emit({Not, 0, reg(plan, op.getResult()), reg(plan, op.getInput())});
      break;
    case sim::UnaryKind::LogicalNot:
      emit({Reduce, TALOS_RT_DB_REDUCE_LOGICAL_NOT, reg(plan, op.getResult()),
            reg(plan, op.getInput())});
      break;
    case sim::UnaryKind::Negate: {
      uint32_t zero =
          temporaryLike(plan, op.getInput().getType(), op.getResult());
      if (zero == kInvalidRegister)
        return failure();
      emit(
          {Constant, 0, zero, 0, 0, 0, 0, addZeroConstant(plan.layouts[zero])});
      emit({Sub, 0, reg(plan, op.getResult()), zero, reg(plan, op.getInput())});
      break;
    }
    }
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicReductionOp>(operation)) {
    emit({Reduce, static_cast<uint16_t>(op.getKind()),
          reg(plan, op.getResult()), reg(plan, op.getInput())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicBinaryOp>(operation))
    return encodeLogicBinary(plan, op);
  if (auto op = dyn_cast<sim::SimLogicPowerOp>(operation))
    return encodeLogicPower(plan, op);
  if (auto op = dyn_cast<sim::SimLogicLogicalOp>(operation)) {
    Type truthType = sim::LogicType::get(op.getContext(), 1);
    uint32_t leftTruth = temporaryLike(plan, truthType, op.getResult());
    uint32_t rightTruth = temporaryLike(plan, truthType, op.getResult());
    if (leftTruth == kInvalidRegister || rightTruth == kInvalidRegister)
      return failure();
    emit({Reduce, TALOS_RT_DB_REDUCE_LOGICAL_VALUE, leftTruth,
          reg(plan, op.getLhs())});
    emit({Reduce, TALOS_RT_DB_REDUCE_LOGICAL_VALUE, rightTruth,
          reg(plan, op.getRhs())});
    emit({op.getKind() == sim::LogicalKind::And ? And : Or, 0,
          reg(plan, op.getResult()), leftTruth, rightTruth});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicShiftOp>(operation)) {
    uint16_t opcode = op.getKind() == sim::ShiftKind::Left    ? Shl
                      : op.getKind() == sim::ShiftKind::Right ? LShr
                                                              : AShr;
    return binary(opcode, op.getResult(), op.getInput(), op.getAmount());
  }
  if (auto op = dyn_cast<sim::SimLogicCompareOp>(operation))
    return encodeLogicCompare(plan, op);
  if (auto op = dyn_cast<sim::SimLogicCaseDifferenceMaskOp>(operation))
    return emitIntrinsic(plan, kIntrinsicLogicCaseDifferenceMask,
                         {op.getLhs(), op.getRhs()}, {op.getResult()});
  if (auto op = dyn_cast<sim::SimLogicExtractOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getInput()), kInvalidRegister, 0, 0, op.getLowBit()});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicDynExtractOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getInput()), reg(plan, op.getLowBit())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimBitsDynExtractOp>(operation)) {
    emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, reg(plan, op.getResult()),
          reg(plan, op.getInput()), reg(plan, op.getLowBit())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicDynInsertOp>(operation)) {
    emit({Insert, TALOS_RT_DB_INSERT_DYNAMIC, reg(plan, op.getResult()),
          reg(plan, op.getInput()), reg(plan, op.getReplacement()),
          reg(plan, op.getLowBit())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimBitsDynInsertOp>(operation)) {
    emit({Insert, TALOS_RT_DB_INSERT_DYNAMIC, reg(plan, op.getResult()),
          reg(plan, op.getInput()), reg(plan, op.getReplacement()),
          reg(plan, op.getLowBit())});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicInsertOp>(operation)) {
    emit({Insert, 0, reg(plan, op.getResult()), reg(plan, op.getInput()),
          reg(plan, op.getReplacement()), 0, 0, op.getLowBit()});
    return success();
  }
  if (auto op = dyn_cast<sim::SimLogicConcatOp>(operation))
    return encodeConcat(plan, op);
  if (auto op = dyn_cast<sim::SimLogicReplicateOp>(operation))
    return encodeReplicate(plan, op);
  if (auto op = dyn_cast<sim::SimAggregateSplatOp>(operation))
    return encodeAggregateSplat(plan, op);
  if (auto op = dyn_cast<sim::SimArrayCompareOp>(operation))
    return encodeArrayCompare(plan, op);
  if (auto op = dyn_cast<sim::SimAggregateDefaultOp>(operation)) {
    uint32_t destination = reg(plan, op.getResult());
    Layout layout = plan.layouts[destination];
    analysis::DefaultStoragePlanes defaults =
        analysis::getDefaultStoragePlanes(op.getType());
    APInt value = defaults.value.zextOrTrunc(layout.width);
    APInt unknown = layout.kind == Logic
                        ? defaults.unknown.zextOrTrunc(layout.width)
                        : APInt::getZero(layout.width);
    return emitConstant(plan, op.getResult(), value,
                        layout.kind == Logic ? &unknown : nullptr);
  }
  if (auto op = dyn_cast<sim::SimAggregateConstructOp>(operation)) {
    uint32_t destination = reg(plan, op.getResult());
    emit({Constant, 0, destination, 0, 0, 0, 0,
          addZeroConstant(plan.layouts[destination])});
    for (auto [index, element] : llvm::enumerate(op.getElements())) {
      auto subelement = sim::getAggregateProvenanceSubelement(
          op.getResult().getType(), index);
      if (!subelement)
        return op.emitOpError("aggregate element has no packed provenance");
      uint32_t elementRegister = aggregateInputRegister(plan, element);
      if (elementRegister == kInvalidRegister)
        return op.emitOpError(
            "aggregate element has no bytecode word representation");
      uint16_t flags = isAggregateHandleWord(plan.layouts[elementRegister])
                           ? TALOS_RT_DB_AGGREGATE_MANAGED
                           : 0;
      emit({Insert, flags, destination, destination, elementRegister, 0, 0,
            subelement->first});
    }
    return success();
  }
  if (auto op = dyn_cast<sim::SimAggregateExtractOp>(operation)) {
    auto subelement = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    if (!subelement)
      return op.emitOpError("aggregate element has no packed provenance");
    return encodeAggregateExtractTo(plan, op.getResult(), op.getInput(),
                                    kInvalidRegister, subelement->first,
                                    op.getOperation());
  }
  if (auto op = dyn_cast<sim::SimAggregateInsertOp>(operation)) {
    auto subelement = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    if (!subelement)
      return op.emitOpError("aggregate element has no packed provenance");
    uint32_t replacement = aggregateInputRegister(plan, op.getReplacement());
    if (replacement == kInvalidRegister)
      return op.emitOpError(
          "aggregate replacement has no bytecode word representation");
    uint16_t flags = isAggregateHandleWord(plan.layouts[replacement])
                         ? TALOS_RT_DB_AGGREGATE_MANAGED
                         : 0;
    emit({Insert, flags, reg(plan, op.getResult()), reg(plan, op.getInput()),
          replacement, 0, 0, subelement->first});
    return success();
  }
  if (auto op = dyn_cast<sim::SimArrayDynExtractOp>(operation))
    return encodeArrayExtract(plan, op);
  if (auto op = dyn_cast<sim::SimArrayDynInsertOp>(operation))
    return encodeArrayInsert(plan, op);
  if (auto op = dyn_cast<sim::SimUnionConstructOp>(operation))
    return encodeUnionConstruct(plan, op);
  if (auto op = dyn_cast<sim::SimUnionExtractOp>(operation)) {
    auto subelement = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    if (!subelement)
      return op.emitOpError("union member has no packed provenance");
    return encodeAggregateExtractTo(plan, op.getResult(), op.getInput(),
                                    kInvalidRegister, subelement->first,
                                    op.getOperation());
  }
  if (auto op = dyn_cast<sim::SimUnionIsActiveOp>(operation))
    return encodeUnionIsActive(plan, op);
  if (auto op = dyn_cast<sim::SimRefAllocOp>(operation)) {
    std::optional<uint32_t> width =
        simulationWidth(op.getInitialValue().getType());
    if (!width)
      return op.emitOpError("automatic storage has no fixed width");
    SmallVector<uint32_t> inputs{reg(plan, op.getInitialValue())};
    SmallVector<sim::ManagedHandleSlot, 2> rootSlots;
    if (!sim::getManagedHandleSlots(op.getInitialValue().getType(), rootSlots))
      return op.emitOpError("automatic storage has no managed root layout");
    uint32_t intrinsic = kIntrinsicStateAlloc;
    if (plan.layouts[inputs.front()].kind != Managed && !rootSlots.empty()) {
      intrinsic = kIntrinsicStateAllocTyped;
      for (const sim::ManagedHandleSlot &slot : rootSlots) {
        inputs.push_back(emitU64Constant(plan, slot.bitOffset));
        inputs.push_back(emitU64Constant(plan, slot.kindMask));
        inputs.push_back(emitU64Constant(
            plan, slot.conditional ? TALOS_RT_MANAGED_ROOT_SLOT_CANDIDATE : 0));
      }
    }
    return emitIntrinsicRegisters(plan, intrinsic, inputs,
                                  {reg(plan, op.getResult())});
  }
  if (auto op = dyn_cast<sim::SimRefReleaseOwnerOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicStateReleaseOwner,
                                  {reg(plan, op.getReference())}, {});
  if (isa<sim::SimVPIFrameObservationEndOp>(operation))
    return success();
  if (auto op = dyn_cast<sim::SimVPICallPrepareOp>(operation)) {
    auto call = SymbolTable::lookupNearestSymbolFrom<sim::SimVPICallDeclOp>(
        op, op.getCallAttr());
    if (!call)
      return op.emitOpError("missing verified VPI call declaration");
    return emitIntrinsicRegisters(plan, TALOS_RT_INTRINSIC_V1_VPI_CALL_PREPARE,
                                  {emitU64Constant(plan, call.getId())},
                                  {reg(plan, op.getTicket())});
  }
  if (auto op = dyn_cast<sim::SimVPIFrameEnterForeignOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_VPI_FRAME_ENTER_PREPARED,
        {emitU64Constant(plan, op.getCodeUnitId()), emitU64Constant(plan, 0)},
        {reg(plan, op.getActivation())});
  if (auto op = dyn_cast<sim::SimVPIResolutionPrepareOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_VPI_RESOLUTION_PREPARE,
        {emitU64Constant(plan, op.getNetId())}, {reg(plan, op.getTicket())});
  if (auto op = dyn_cast<sim::SimVPIFrameEnterPreparedOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_VPI_FRAME_ENTER_PREPARED,
        {emitU64Constant(plan, op.getCodeUnitId()),
         emitU64Constant(plan, op.getIsTask())},
        {reg(plan, op.getActivation())});
  if (auto op = dyn_cast<sim::SimVPIFrameEnterOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_VPI_FRAME_ENTER,
        {emitU64Constant(plan, op.getCodeUnitId()),
         emitU64Constant(plan, op.getStatementId() ? 2 : 0),
         emitU64Constant(plan,
                         op.getStatementId().value_or(op.getCodeUnitId()))},
        {reg(plan, op.getActivation())});
  if (auto op = dyn_cast<sim::SimVPIFrameCheckpointOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_VPI_FRAME_CHECKPOINT,
        {emitU64Constant(plan, op.getStatementId())}, {});
  if (auto op = dyn_cast<sim::SimVPIFrameLeaveOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_VPI_FRAME_LEAVE,
                         {op.getActivation()}, {});
  if (auto op = dyn_cast<sim::SimVPICallFinishOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_VPI_CALL_FINISH,
                         {op.getTicket()}, {});
  if (auto op = dyn_cast<sim::SimVPIUserSystemTaskOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_VPI_USER_SYSTEM_TASK, {},
                         {}, op.getSlot());
  if (isa<sim::SimDisableChildrenOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDisableChildren, {}, {});
  if (auto op = dyn_cast<sim::SimControlEnterOp>(operation)) {
    if (op.getTargetId() == 0 || op.getTargetId() > UINT32_MAX)
      return op.emitOpError("control target ID does not fit bytecode");
    return emitIntrinsic(plan, kIntrinsicControlEnter, {}, {op.getControl()},
                         static_cast<uint32_t>(op.getTargetId()));
  }
  if (auto op = dyn_cast<sim::SimControlLeaveOp>(operation))
    return emitIntrinsic(plan, kIntrinsicControlLeave, {op.getControl()}, {});
  if (auto op = dyn_cast<sim::SimControlDisableOp>(operation)) {
    // Bit 31 selects every activation and bit 30 an outermost procedure scope
    // (TALOS_RT_CONTROL_DISABLE_*); the target ID takes the low 30 bits.
    if (op.getTargetId() == 0 || op.getTargetId() >= (UINT64_C(1) << 30))
      return op.emitOpError("control target ID does not fit bytecode");
    SmallVector<Value> inputs;
    if (op.getActivation())
      inputs.push_back(op.getActivation());
    uint32_t flags = static_cast<uint32_t>(op.getTargetId());
    if (op.getHierarchical())
      flags |= UINT32_C(1) << 31;
    if (op.getOutermostScope())
      flags |= UINT32_C(1) << 30;
    return emitIntrinsic(plan, kIntrinsicControlDisable, inputs, {}, flags);
  }
  if (auto op = dyn_cast<sim::SimControlMatchOp>(operation))
    return binary(Compare, op.getMatches(), op.getSelected(),
                  op.getActivation());
  if (auto op = dyn_cast<sim::SimControlDisableSelectedOp>(operation))
    return emitIntrinsicRegisters(
        plan, TALOS_RT_INTRINSIC_V1_CONTROL_DISABLE_SELECTED,
        {emitU64Constant(plan, op.getTargetId()),
         op.getActivation() ? reg(plan, op.getActivation())
                            : emitU64Constant(plan, 0),
         emitU64Constant(plan,
                         (op.getHierarchical() ? TALOS_RT_CONTROL_DISABLE_ALL
                                               : 0) |
                             (op.getOutermostScope()
                                  ? TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE
                                  : 0))},
        {reg(plan, op.getSelected())});
  if (auto op = dyn_cast<sim::SimControlEscapePendingOp>(operation))
    return emitIntrinsic(plan, kIntrinsicControlEscapePending, {},
                         {op.getPending()});
  if (auto op = dyn_cast<sim::SimStaticOnceOp>(operation)) {
    if (op.getId() == 0 || op.getId() > UINT32_MAX)
      return op.emitOpError("static initialization ID does not fit bytecode");
    return emitIntrinsic(plan, kIntrinsicStaticOnce, {}, {op.getFirst()},
                         static_cast<uint32_t>(op.getId()));
  }
  if (auto op = dyn_cast<sim::SimDeferredOnceOp>(operation)) {
    if (op.getId() == 0)
      return op.emitOpError("deferred assertion ID must be positive");
    return emitIntrinsicRegisters(
        plan, kIntrinsicDeferredOnce,
        {emitU64Constant(plan, static_cast<uint64_t>(op.getId()))},
        {reg(plan, op.getFirst())});
  }
  if (auto op = dyn_cast<sim::SimDeferredEnqueueOp>(operation)) {
    if (op.getId() == 0)
      return op.emitOpError("deferred assertion ID must be positive");
    SmallVector<uint32_t> inputs{
        emitU64Constant(plan, static_cast<uint64_t>(op.getId()))};
    if (auto assertionID =
            sim::get<sim::metadata::AssertionControlTargetId>(op))
      inputs.push_back(
          emitU64Constant(plan, assertionID.getValue().getZExtValue()));
    return emitIntrinsicRegisters(plan, kIntrinsicDeferredEnqueue, inputs,
                                  {reg(plan, op.getTicket())});
  }
  if (isa<sim::SimDeferredFlushOp>(operation))
    return emitIntrinsicRegisters(plan, TALOS_RT_INTRINSIC_V1_DEFERRED_FLUSH,
                                  {}, {});
  if (auto op = dyn_cast<sim::SimDeferredMatureOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicDeferredMature,
                                  {reg(plan, op.getTicket())},
                                  {reg(plan, op.getCurrent())});
  if (auto op = dyn_cast<sim::SimAssertionControlOp>(operation)) {
    bool upf = op.getAction() >= sim::AssertionControlAction::UPFResume;
    uint32_t intrinsic = upf ? TALOS_RT_INTRINSIC_V1_UPF_ASSERTION_CONTROL
                             : kIntrinsicAssertionControl;
    return emitIntrinsicRegisters(
        plan, intrinsic,
        {emitU64Constant(plan, static_cast<uint64_t>(op.getAssertionId()))}, {},
        static_cast<uint32_t>(op.getAction()));
  }
  if (auto op = dyn_cast<sim::SimAssertionControlDynamicOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicAssertionControl,
        {reg(plan, op.getAction()),
         emitU64Constant(plan, static_cast<uint64_t>(op.getAssertionId()))},
        {});
  if (auto op = dyn_cast<sim::SimAssertionEnabledOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicAssertionEnabled,
        {emitU64Constant(plan, static_cast<uint64_t>(op.getAssertionId()))},
        {reg(plan, op.getEnabled())});
  if (auto op = dyn_cast<sim::SimAssertionActionStateOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicAssertionActionState,
        {emitU64Constant(plan, static_cast<uint64_t>(op.getAssertionId()))},
        {reg(plan, op.getState())});
  if (auto op = dyn_cast<sim::SimAssertionKillEpochOp>(operation))
    return emitIntrinsicRegisters(
        plan, kIntrinsicAssertionKillEpoch,
        {emitU64Constant(plan, static_cast<uint64_t>(op.getAssertionId()))},
        {reg(plan, op.getEpoch())});
  if (auto op = dyn_cast<sim::SimDumpOpenOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpOpen, {op.getPath()}, {});
  if (auto op = dyn_cast<sim::SimDumpOpenStringOp>(operation))
    return emitIntrinsicRegisters(plan, kIntrinsicDumpOpenString,
                                  {reg(plan, op.getPath())}, {});
  if (auto op = dyn_cast<sim::SimDumpTimescaleOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpTimescale, {op.getExponent()}, {});
  if (auto op = dyn_cast<sim::SimDumpVarsOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpVars,
                         {op.getLevels(), op.getScope()}, {});
  if (isa<sim::SimDumpAllOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpAll, {}, {});
  if (auto op = dyn_cast<sim::SimDumpControlOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpControl, {}, {},
                         op.getEnabled() ? 1 : 0);
  if (auto op = dyn_cast<sim::SimDumpLimitOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpLimit, {op.getBytes()}, {});
  if (isa<sim::SimDumpFlushOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpFlush, {}, {});
  if (auto op = dyn_cast<sim::SimDumpPortsOp>(operation)) {
    // The path and exponent come first, then every scope of the call.
    SmallVector<Value> inputs{op.getPath(), op.getTimescaleExponent()};
    llvm::append_range(inputs, op.getScopes());
    return emitIntrinsic(plan, kIntrinsicDumpPorts, inputs, {});
  }
  if (auto op = dyn_cast<sim::SimDumpPortsControlOp>(operation))
    return emitIntrinsic(plan, kIntrinsicDumpPortsControl,
                         {op.getPath(), op.getValue()}, {},
                         static_cast<uint32_t>(op.getAction()));
  if (auto op = dyn_cast<sim::SimMonitorRegisterOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMonitorRegister,
                         SmallVector<Value>(op.getOperands()), {},
                         op.getDescriptor() ? 1 : 0);
  if (auto op = dyn_cast<sim::SimMonitorControlOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMonitorControl, {}, {},
                         op.getEnabled() ? 1 : 0);
  if (auto op = dyn_cast<sim::SimMonitorSampledOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_MONITOR_SAMPLED, {},
                         {op.getSampled()});
  if (auto op = dyn_cast<sim::SimMonitorCurrentOp>(operation))
    return emitIntrinsic(plan, kIntrinsicMonitorCurrent, {}, {op.getCurrent()});
  if (auto op = dyn_cast<sim::SimMonitorEnabledOp>(operation))
    return emitIntrinsic(plan, TALOS_RT_INTRINSIC_V1_MONITOR_ENABLED, {},
                         {op.getEnabled()});
  if (std::optional<LogicalResult> encoded =
          encodeStateOperation(plan, operation))
    return *encoded;
  if (std::optional<LogicalResult> encoded =
          encodeSuspensionOperation(plan, operation))
    return *encoded;
  return operation->emitOpError()
         << "has no design-bytecode semantics (the normalized legality set "
            "is closed, so executable fallback is forbidden)";
}

} // namespace talos::bytecode
