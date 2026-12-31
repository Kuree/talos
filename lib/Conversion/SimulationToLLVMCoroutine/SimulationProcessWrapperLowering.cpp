//===- SimulationProcessWrapperLowering.cpp - Native process wrappers -===//

#include "SimulationProcessWrapperLowering.h"
#include "NativeRuntimeCalls.h"
#include "SimulationProcessRuntimeABI.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"

#include "llvm/ADT/DepthFirstIterator.h"
#include "llvm/ADT/SmallPtrSet.h"

using namespace mlir;

namespace talos::detail {

LogicalResult materializeEvalCheckpointHandoffGlobals(ModuleOp module) {
  OpBuilder builder(module.getContext());
  Location location = module.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(module.getContext());
  Type i32 = builder.getI32Type();
  auto ensureInteger = [&](StringRef name, IntegerAttr initial) {
    if (LLVM::GlobalOp global = module.lookupSymbol<LLVM::GlobalOp>(name))
      return global.getGlobalType() == i32;
    builder.setInsertionPointToStart(module.getBody());
    LLVM::GlobalOp::create(builder, location, i32, false,
                           LLVM::Linkage::Internal, name, initial, 4);
    return true;
  };
  auto ensurePointer = [&](StringRef name) {
    if (LLVM::GlobalOp global = module.lookupSymbol<LLVM::GlobalOp>(name))
      return global.getGlobalType() == pointer;
    builder.setInsertionPointToStart(module.getBody());
    auto global =
        LLVM::GlobalOp::create(builder, location, pointer, false,
                               LLVM::Linkage::Internal, name, Attribute{}, 8);
    Block *initializer = new Block;
    global.getInitializerRegion().push_back(initializer);
    builder.setInsertionPointToStart(initializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, pointer));
    return true;
  };
  if (!ensureInteger(evalCheckpointActorName,
                     builder.getI32IntegerAttr(UINT32_MAX)) ||
      !ensureInteger(evalCheckpointContinuationName,
                     builder.getI32IntegerAttr(0)) ||
      !ensurePointer(evalCheckpointCallbackName) ||
      !ensurePointer(evalCheckpointMutableStateName))
    return module.emitError("eval checkpoint handoff symbol has wrong type");
  return success();
}

void publishAction(OpBuilder &builder, Location location, Value instance,
                   uint32_t actionKind, uint32_t suspendKind,
                   uint32_t continuation, uint32_t flags, Value payload,
                   uint64_t auxiliary) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  Value action =
      loadAt(builder, location, instance, kInstanceActionField, pointer, 0);
  storeAt(builder, location, action, kActionKindField,
          llvmConstant(builder, location, i32, actionKind), 4);
  storeAt(builder, location, action, kActionSuspendKindField,
          llvmConstant(builder, location, i32, suspendKind), 4);
  storeAt(builder, location, action, kActionContinuationField,
          llvmConstant(builder, location, i32, continuation), 4);
  storeAt(builder, location, action, kActionFlagsField,
          llvmConstant(builder, location, i32, flags), 4);
  storeAt(builder, location, action, kActionPayloadField, payload, 8);
  storeAt(builder, location, action, kActionAuxiliaryField,
          llvmConstant(builder, location, i64, auxiliary), 8);
}

LogicalResult materializeSharedNativeWrappers(ModuleOp module,
                                              bool needsCoroutine) {
  OpBuilder builder(module.getContext());
  Location location = module.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(module.getContext());
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  Type voidType = LLVM::LLVMVoidType::get(module.getContext());
  auto make = [&](StringRef name, LLVM::LLVMFunctionType type,
                  auto emit) -> LogicalResult {
    if (Operation *existing = module.lookupSymbol(name)) {
      auto function = dyn_cast<LLVM::LLVMFuncOp>(existing);
      if (!function || function.getFunctionType() != type ||
          !native::has<native::SharedCallback>(function))
        return existing->emitError("incompatible shared native callback");
      return success();
    }
    builder.setInsertionPointToStart(module.getBody());
    auto function = LLVM::LLVMFuncOp::create(builder, location, name, type,
                                             LLVM::Linkage::Internal);
    native::mark<native::SharedCallback>(function);
    Block *entry = function.addEntryBlock(builder);
    builder.setInsertionPointToStart(entry);
    emit(function, entry);
    return success();
  };
  if (failed(make(
          nativeZeroRequirementsName,
          LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false),
          [&](LLVM::LLVMFuncOp, Block *entry) {
            LLVM::StoreOp::create(builder, location,
                                  llvmConstant(builder, location, i64, 0),
                                  entry->getArgument(0), 8);
            LLVM::StoreOp::create(builder, location,
                                  llvmConstant(builder, location, i64, 1),
                                  entry->getArgument(1), 8);
            LLVM::ReturnOp::create(builder, location,
                                   llvmConstant(builder, location, i32, 0));
          })) ||
      failed(make(nativeNoopDestroyName,
                  LLVM::LLVMFunctionType::get(voidType, {pointer}, false),
                  [&](LLVM::LLVMFuncOp, Block *) {
                    LLVM::ReturnOp::create(builder, location, ValueRange{});
                  })))
    return failure();
  if (!needsCoroutine)
    return success();
  if (failed(make(
          nativeCoroutineDestroyName,
          LLVM::LLVMFunctionType::get(voidType, {pointer}, false),
          [&](LLVM::LLVMFuncOp function, Block *entry) {
            Block *destroy = new Block;
            Block *done = new Block;
            function.getBody().push_back(destroy);
            function.getBody().push_back(done);
            Value instance = entry->getArgument(0);
            Value handle = loadAt(builder, location, instance,
                                  kInstanceNativeHandleField, pointer, 0);
            Value null = LLVM::ZeroOp::create(builder, location, pointer);
            Value isNull = LLVM::ICmpOp::create(
                builder, location, LLVM::ICmpPredicate::eq, handle, null);
            LLVM::CondBrOp::create(builder, location, isNull, done, destroy);
            builder.setInsertionPointToStart(destroy);
            // Let LLVM lower its coroutine ABI; never inspect a private
            // frame header in the portable C++ runtime.
            LLVM::CallIntrinsicOp::create(
                builder, location, builder.getStringAttr("llvm.coro.destroy"),
                handle);
            storeAt(builder, location, instance, kInstanceNativeHandleField,
                    null, 0);
            LLVM::BrOp::create(builder, location, done);
            builder.setInsertionPointToStart(done);
            LLVM::ReturnOp::create(builder, location, ValueRange{});
          })))
    return failure();
  return make(
      nativeCoroutineExecuteName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false),
      [&](LLVM::LLVMFuncOp function, Block *entry) {
        // Keep one copy even when the forwarding wrapper and this
        // function are optimized together in the primary partition.
        function->setAttr(
            "passthrough",
            builder.getArrayAttr({builder.getStringAttr("noinline")}));
        Block *start = new Block;
        Block *resume = new Block;
        resume->addArgument(pointer, location);
        function.getBody().push_back(start);
        function.getBody().push_back(resume);
        Value instance = entry->getArgument(0);
        Value runtimeContext = loadAt(builder, location, instance,
                                      kInstanceContextField, pointer, 0);
        Value currentContext = LLVM::AddressOfOp::create(
            builder, location, pointer, "__talos_current_context");
        LLVM::StoreOp::create(builder, location, runtimeContext, currentContext,
                              8);
        Value handle = loadAt(builder, location, instance,
                              kInstanceNativeHandleField, pointer, 0);
        Value null = LLVM::ZeroOp::create(builder, location, pointer);
        Value isNull = LLVM::ICmpOp::create(
            builder, location, LLVM::ICmpPredicate::eq, handle, null);
        cf::CondBranchOp::create(builder, location, isNull, start, ValueRange{},
                                 resume, ValueRange{handle});
        builder.setInsertionPointToStart(start);
        auto rampType = LLVM::LLVMFunctionType::get(
            voidType, {pointer, i32, pointer, pointer}, false);
        LLVM::CallOp::create(builder, location, rampType,
                             ValueRange{entry->getArgument(1), instance,
                                        llvmConstant(builder, location, i32, 1),
                                        null, null});
        Value startedHandle = loadAt(builder, location, instance,
                                     kInstanceNativeHandleField, pointer, 0);
        cf::BranchOp::create(builder, location, resume,
                             ValueRange{startedHandle});
        builder.setInsertionPointToStart(resume);
        LLVM::CoroResumeOp::create(builder, location, resume->getArgument(0));
        LLVM::ReturnOp::create(
            builder, location,
            loadAt(builder, location, instance, kInstanceStatusField, i32, 4));
      });
}

LogicalResult makeNativeWrappers(ModuleOp module, LLVM::LLVMFuncOp ramp,
                                 StringRef baseName, bool directActivation) {
  OpBuilder builder(ramp);
  builder.setInsertionPointAfter(ramp);
  Location location = ramp.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(module.getContext());
  Type i32 = builder.getI32Type();
  if (!directActivation) {
    // This ABI has no descriptor argument, so a coroutine still needs a small
    // per-process requirements callback. LLVM folds the ramp's size query.
    auto requirements = LLVM::LLVMFuncOp::create(
        builder, location, (baseName + ".__talos_native_requirements").str(),
        LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
    copyNativePartition(ramp, requirements);
    schedule::inheritEvalRoles(ramp, requirements);
    Block *entry = requirements.addEntryBlock(builder);
    builder.setInsertionPointToStart(entry);
    Value null = LLVM::ZeroOp::create(builder, location, pointer);
    LLVM::CallOp::create(
        builder, location, TypeRange{}, SymbolRefAttr::get(ramp),
        ValueRange{null, llvmConstant(builder, location, i32, 0),
                   entry->getArgument(0), entry->getArgument(1)});
    LLVM::ReturnOp::create(builder, location,
                           llvmConstant(builder, location, i32, 0));
    builder.setInsertionPointAfter(requirements);
  }
  auto execute = LLVM::LLVMFuncOp::create(
      builder, location, (baseName + ".__talos_native_execute").str(),
      LLVM::LLVMFunctionType::get(i32, {pointer}, false));
  copyNativePartition(ramp, execute);
  schedule::inheritEvalRoles(ramp, execute);
  Block *entry = execute.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  Value instance = entry->getArgument(0);
  if (!directActivation) {
    Value rampAddress = LLVM::AddressOfOp::create(builder, location, pointer,
                                                  ramp.getSymName());
    auto call = LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        SymbolRefAttr::get(module.getContext(), nativeCoroutineExecuteName),
        ValueRange{instance, rampAddress});
    call.setTailCallKind(LLVM::TailCallKind::Tail);
    LLVM::ReturnOp::create(builder, location, call.getResult());
    return success();
  }
  // Direct activation keeps its direct call, so tiny hot bodies can still be
  // inlined without adding a second indirect dispatch.
  Value runtimeContext =
      loadAt(builder, location, instance, kInstanceContextField, pointer, 0);
  Value currentContext = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   "__talos_current_context");
  LLVM::StoreOp::create(builder, location, runtimeContext, currentContext, 8);
  Value null = LLVM::ZeroOp::create(builder, location, pointer);
  SmallVector<Value> arguments{
      instance, llvmConstant(builder, location, i32, 1), null, null};
  LLVM::CallOp::create(builder, location, TypeRange{}, SymbolRefAttr::get(ramp),
                       arguments);
  LLVM::ReturnOp::create(
      builder, location,
      loadAt(builder, location, instance, kInstanceStatusField, i32, 4));
  return success();
}

LogicalResult
makePlainNativeWrappers(ModuleOp module, func::FuncOp body, StringRef baseName,
                        const SimulationProcessFrameAnalysis &analysis) {
  OpBuilder builder(body);
  builder.setInsertionPointAfter(body);
  Location location = body.getLoc();
  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  auto execute = LLVM::LLVMFuncOp::create(
      builder, location, (baseName + ".__talos_native_execute").str(),
      LLVM::LLVMFunctionType::get(i32, {pointer}, false));
  copyNativePartition(body, execute);
  schedule::inheritEvalRoles(body, execute);
  Block *executeEntry = execute.addEntryBlock(builder);
  builder.setInsertionPointToStart(executeEntry);
  Value instance = executeEntry->getArgument(0);
  Value runtimeContext =
      loadAt(builder, location, instance, kInstanceContextField, pointer, 0);
  Value currentContext = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   "__talos_current_context");
  LLVM::StoreOp::create(builder, location, runtimeContext, currentContext, 8);
  Value frame =
      loadAt(builder, location, instance, kInstanceFrameField, pointer, 0);
  SmallVector<Value> arguments;
  size_t physicalArgument = 0;
  Block &bodyEntry = body.getBody().front();
  for (const ProcessFrameValue &slot : analysis.getEntryCaptureLayout()) {
    if (!slot.hasValueStorage()) {
      arguments.push_back(loadAt(builder, location, instance,
                                 kInstanceContextField, pointer, 0));
      ++physicalArgument;
      continue;
    }
    Type valueType = bodyEntry.getArgument(physicalArgument++).getType();
    arguments.push_back(loadAt(builder, location, frame, slot.valueOffset,
                               valueType, slot.alignment));
    if (slot.hasSecondaryStorage()) {
      Type secondaryType = bodyEntry.getArgument(physicalArgument++).getType();
      arguments.push_back(loadAt(builder, location, frame,
                                 slot.getSecondaryOffset(), secondaryType,
                                 slot.alignment));
    }
  }
  if (arguments.size() != bodyEntry.getNumArguments())
    return body.emitError(
        "converted entry arity disagrees with canonical capture layout");
  auto call = func::CallOp::create(builder, location, body.getSymName(),
                                   TypeRange{i32}, arguments);
  storeAt(builder, location, instance, kInstanceContinuationField,
          llvmConstant(builder, location, i32, 0), 4);
  publishAction(builder, location, instance, TALOS_RT_FRAGMENT_TERMINATE,
                TALOS_RT_SUSPEND_NONE, 0, TALOS_RT_FRAGMENT_FLAGS_NONE,
                llvmConstant(builder, location, i64, 0), 0);
  LLVM::ReturnOp::create(builder, location, call.getResult(0));

  return success();
}

FailureOr<LLVM::LLVMFuncOp> makeDirectFragmentWrapper(
    ModuleOp module, sim::SimFuncOp body, sim::SimFuncOp actor,
    StringRef wrapperName, uint32_t actorSlot, uint32_t continuation,
    const SimulationProcessFrameAnalysis &analysis, bool materializeBody,
    DirectFragmentTerminationCache *cache) {
  // The module-level wrapper calls through the enclosing design symbol.
  if (body.isPrivate())
    body.setNested();
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToEnd(module.getBody());
  Location location = body.getLoc();
  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();

  auto wrapper = LLVM::LLVMFuncOp::create(
      builder, location, wrapperName,
      LLVM::LLVMFunctionType::get(i32, {pointer}, false));
  copyNativePartition(body, wrapper);
  if (::talos::schedule::has<::talos::schedule::Field::EvalInductiveTwoState>(
          body) ||
      ::talos::schedule::has<::talos::schedule::Field::EvalSelectedTwoState>(
          body) ||
      ::talos::schedule::has<::talos::schedule::Field::EvalFourStateSource>(
          body))
    ::talos::schedule::set<schedule::Field::EvalTwoStateWrapper>(
        wrapper, builder.getUnitAttr());
  if (::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(body))
    ::talos::schedule::set<schedule::metadata::evalPathGuardedTwoState>(
        wrapper, builder.getUnitAttr());
  if (::talos::schedule::has<
          schedule::metadata::evalPathGuardedKnownPreserving>(body))
    ::talos::schedule::set<schedule::metadata::evalPathGuardedKnownPreserving>(
        wrapper, builder.getUnitAttr());
  if (auto unsupportedOwner = ::talos::schedule::get<
          schedule::metadata::evalUnsupportedCheckpointOwner>(body))
    ::talos::schedule::set<schedule::metadata::evalUnsupportedCheckpointOwner>(
        wrapper, unsupportedOwner);
  auto design = body->getParentOfType<sim::SimDesignOp>();
  // Whether `function` itself may terminate, and the functions it calls.
  auto scan = [&](sim::SimFuncOp function) {
    DirectFragmentTerminationCache::Facts facts;
    bool &mayTerminate = facts.mayTerminate;
    function.walk([&](Operation *operation) {
      // Direct-fragment materialization runs after Simulation-to-Runtime
      // conversion, so checkpoint-producing operations may already have
      // crossed the typed runtime dialect boundary.  Treat any such operation
      // conservatively: a generated hot owner must have a closed, runtime-free
      // call graph before it can bypass coordinator status handling.
      mayTerminate |= isa_and_nonnull<runtime::TalosRuntimeDialect>(
          operation->getDialect());
      mayTerminate |= isa<
          sim::SimFinishOp, sim::SimStopOp, sim::SimFatalOp,
          sim::SimProgramExitOp, sim::SimErrorOp, sim::SimCheckPostponedOp,
          sim::SimArgumentRefFrameRetainOp, sim::SimArgumentRefFrameReleaseOp,
          sim::SimPublicationBatchBeginOp, sim::SimPublicationBatchEndOp,
          sim::SimTerminationRequestedOp, sim::SimProgramOwnedOp,
          sim::SimStatusCheckOp, sim::SimDisplayOp, sim::SimFileOpenMCDOp,
          sim::SimFileOpenOp, sim::SimFileCloseOp, sim::SimFileFlushOp,
          sim::SimSDFAnnotateOp, sim::SimSDFAnnotationLogOp, sim::SimFileGetcOp,
          sim::SimFileUngetcOp, sim::SimFileGetlineOp, sim::SimFileReadPackedOp,
          sim::SimFileEofOp, sim::SimFileSeekOp, sim::SimFileTellOp,
          sim::SimFileRewindOp, sim::SimDumpOpenOp, sim::SimDumpOpenStringOp,
          sim::SimDumpTimescaleOp, sim::SimDumpVarsOp, sim::SimDumpAllOp,
          sim::SimDumpControlOp, sim::SimDumpLimitOp, sim::SimDumpFlushOp,
          sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>(operation);
      // A pending deferred assertion report (IEEE 1800-2023 16.4.1) is a
      // cold runtime exit too, or an inline call of a generated activation
      // (analysis::isDirectOutput); its enqueue may already be an ABI call.
      mayTerminate |= sim::isColdRuntimeCheckpoint(operation);
      mayTerminate |=
          hasNativeRuntimeEffect(operation, native_runtime::ReportsStatus);
      // So is the start of a $strobe display (21.2.2), a schedule.spawn or
      // its call by now.
      mayTerminate |= sim::has<sim::metadata::PostponedDisplay>(operation);
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        facts.callees.push_back(
            cache
                ? cache->designSymbols.lookup<sim::SimFuncOp>(call.getCallee())
                : design.lookupSymbol<sim::SimFuncOp>(call.getCallee()));
    });
    return facts;
  };
  bool mayTerminate = false;
  llvm::SmallPtrSet<Operation *, 8> visited;
  SmallVector<sim::SimFuncOp> pending{body, actor};
  while (!pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!function || !visited.insert(function.getOperation()).second)
      continue;
    DirectFragmentTerminationCache::Facts local;
    const DirectFragmentTerminationCache::Facts *facts = &local;
    if (cache) {
      auto [found, inserted] = cache->facts.try_emplace(function);
      if (inserted)
        found->second = scan(function);
      facts = &found->second;
    } else {
      local = scan(function);
    }
    mayTerminate |= facts->mayTerminate;
    llvm::append_range(pending, facts->callees);
  }
  if (mayTerminate) {
    ::talos::schedule::set<schedule::metadata::evalMayTerminate>(
        wrapper, builder.getUnitAttr());
    if (::talos::schedule::has<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(body) ||
        ::talos::schedule::has<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(actor))
      ::talos::schedule::set<schedule::metadata::evalCheckpointSafe>(
          wrapper, builder.getUnitAttr());
  }
  if (::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(body)) {
    if (!mayTerminate)
      ::talos::schedule::set<schedule::metadata::evalInfallible>(
          wrapper, builder.getUnitAttr());
    wrapper->setAttr(
        "passthrough",
        builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  }
  if (materializeBody &&
      failed(makeDirectFragmentBody(wrapper, body, actor, actorSlot,
                                    continuation, analysis)))
    return failure();
  return wrapper;
}

LogicalResult
makeDirectFragmentBody(LLVM::LLVMFuncOp wrapper, sim::SimFuncOp body,
                       sim::SimFuncOp actor, uint32_t actorSlot,
                       uint32_t continuation,
                       const SimulationProcessFrameAnalysis &analysis) {
  OpBuilder builder(wrapper.getContext());
  Location location = wrapper.getLoc();
  MLIRContext *context = wrapper.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  Block *entry = wrapper.addEntryBlock(builder);
  if (::talos::schedule::has<schedule::Field::EvalRawCaptures>(body)) {
    builder.setInsertionPointToStart(entry);
    SmallVector<Value> arguments;
    for (Type input : body.getFunctionType().getInputs()) {
      Type converted = convertProcessType(input, context);
      arguments.push_back(
          isa<sim::ContextType>(input)
              ? entry->getArgument(0)
              : LLVM::PoisonOp::create(builder, location, converted)
                    .getResult());
    }
    bool returnsStatus = body.getFunctionType().getNumResults() != 0;
    body.walk([&](sim::SimStatusCheckOp) { returnsStatus = true; });
    auto call = schedule::NativeExecuteOp::create(
        builder, location, returnsStatus ? TypeRange{i32} : TypeRange{},
        SymbolRefAttr::get(
            body->getParentOfType<sim::SimDesignOp>().getSymNameAttr(),
            {FlatSymbolRefAttr::get(context, body.getSymName())}),
        arguments, returnsStatus ? builder.getUnitAttr() : UnitAttr{});
    ::talos::schedule::set<::talos::schedule::Field::EvalDirectCall>(
        call, builder.getUnitAttr());
    LLVM::ReturnOp::create(
        builder, location,
        returnsStatus ? call.getResult(0)
                      : llvmConstant(builder, location, i32, TALOS_RT_OK));
    return success();
  }
  Block *invoke = new Block;
  Block *failed = new Block;
  wrapper.getBody().push_back(invoke);
  wrapper.getBody().push_back(failed);
  builder.setInsertionPointToStart(entry);
  Value instanceAddress = entryAlloca(builder, location, pointer, 1, 8);
  Value enterStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(
              context, NativeRuntimeEntry::SchedulerDirectFragmentEnter),
          ValueRange{entry->getArgument(0),
                     llvmConstant(builder, location, i32, actorSlot),
                     llvmConstant(builder, location, i32, continuation),
                     instanceAddress})
          .getResult();
  Value entered = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, enterStatus,
      llvmConstant(builder, location, i32, TALOS_RT_OK));
  cf::CondBranchOp::create(builder, location, entered, invoke, ValueRange{},
                           failed, ValueRange{});

  builder.setInsertionPointToStart(failed);
  LLVM::ReturnOp::create(builder, location, enterStatus);

  builder.setInsertionPointToStart(invoke);
  Value instance =
      LLVM::LoadOp::create(builder, location, pointer, instanceAddress, 8);
  Value currentContext = LLVM::AddressOfOp::create(builder, location, pointer,
                                                   "__talos_current_context");
  LLVM::StoreOp::create(builder, location, entry->getArgument(0),
                        currentContext, 8);
  Value frame =
      loadAt(builder, location, instance, kInstanceFrameField, pointer, 0);
  SmallVector<Value> arguments;
  size_t physicalArgument = 0;
  Block &actorEntry = actor.getBody().front();
  for (const ProcessFrameValue &slot : analysis.getEntryCaptureLayout()) {
    if (!slot.hasValueStorage()) {
      arguments.push_back(entry->getArgument(0));
      ++physicalArgument;
      continue;
    }
    if (physicalArgument >= actorEntry.getNumArguments())
      return actor.emitError("direct fragment capture layout is truncated");
    Type valueType = convertProcessType(
        actorEntry.getArgument(physicalArgument++).getType(), context);
    arguments.push_back(loadAt(builder, location, frame, slot.valueOffset,
                               valueType, slot.alignment));
    if (slot.hasSecondaryStorage()) {
      if (physicalArgument >= actorEntry.getNumArguments())
        return actor.emitError(
            "direct fragment secondary capture layout is truncated");
      Type secondaryType = convertProcessType(
          actorEntry.getArgument(physicalArgument++).getType(), context);
      arguments.push_back(loadAt(builder, location, frame,
                                 slot.getSecondaryOffset(), secondaryType,
                                 slot.alignment));
    }
  }
  if (physicalArgument != actorEntry.getNumArguments())
    return actor.emitError(
        "direct fragment capture layout disagrees with actor entry");
  if (arguments.size() != body.getFunctionType().getNumInputs()) {
    const ProcessSuspension *selected = nullptr;
    for (const ProcessSuspension &suspension : analysis.getSuspensions())
      if (suspension.continuationID == continuation) {
        selected = &suspension;
        break;
      }
    if (!selected)
      return actor.emitError("direct fragment continuation is unknown");
    physicalArgument = 0;
    for (const ProcessFrameValue &slot :
         analysis.getContinuationLayout(continuation)) {
      if (physicalArgument >= selected->continuation->getNumArguments())
        return actor.emitError(
            "direct fragment continuation layout is truncated");
      Type valueType = convertProcessType(
          selected->continuation->getArgument(physicalArgument++).getType(),
          context);
      arguments.push_back(loadAt(builder, location, frame, slot.valueOffset,
                                 valueType, slot.alignment));
      if (slot.hasSecondaryStorage()) {
        if (physicalArgument >= selected->continuation->getNumArguments())
          return actor.emitError(
              "direct fragment continuation secondary layout is truncated");
        Type secondaryType = convertProcessType(
            selected->continuation->getArgument(physicalArgument++).getType(),
            context);
        arguments.push_back(loadAt(builder, location, frame,
                                   slot.getSecondaryOffset(), secondaryType,
                                   slot.alignment));
      }
    }
    if (physicalArgument != selected->continuation->getNumArguments())
      return actor.emitError(
          "direct fragment continuation layout disagrees with actor entry");
  }
  if (arguments.size() != body.getFunctionType().getNumInputs())
    return actor.emitError(
        "direct fragment continuation layout disagrees with body entry");
  schedule::NativeExecuteOp::create(
      builder, location, TypeRange{},
      SymbolRefAttr::get(
          body->getParentOfType<sim::SimDesignOp>().getSymNameAttr(),
          {FlatSymbolRefAttr::get(context, body.getSymName())}),
      arguments, UnitAttr{});
  Value leaveStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(
              context, NativeRuntimeEntry::SchedulerDirectFragmentLeave),
          ValueRange{entry->getArgument(0),
                     llvmConstant(builder, location, i32, actorSlot)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, leaveStatus);
  return success();
}

// The generated edge has already selected this stateless, repeating
// activation. Follow its original read-only CFG up to the first block that
// might do work. On such a path the original process still executes the
// entire activation, including its NBA prefix. An idle path can simply
// return to the evaluator at this same edge (IEEE 1800-2023 4.5, 9.4.2).
static bool guardIdleCheckpoint(sim::SimFuncOp body, LLVM::LLVMFuncOp wrapper,
                                OpBuilder &builder, uint32_t actorSlot,
                                uint32_t continuation) {
  Region &source = body.getBody();
  Block *first = &source.front();
  DenseSet<Value> emptyRootRecords;
  for (auto store : first->getOps<LLVM::StoreOp>())
    if (native::has<native::ManagedRootActivationPrologue>(store) &&
        store.getAddr().getDefiningOp<LLVM::AllocaOp>() &&
        store.getValue().getDefiningOp<LLVM::ZeroOp>())
      emptyRootRecords.insert(store.getAddr());
  auto rootScaffolding = [&](Operation *op) {
    if (auto store = dyn_cast<LLVM::StoreOp>(op))
      return op->getBlock() == first &&
             emptyRootRecords.contains(store.getAddr()) &&
             native::has<native::ManagedRootActivationPrologue>(op) &&
             store.getValue().getDefiningOp<LLVM::ZeroOp>();
    if (auto pop = dyn_cast<schedule::NativeManagedRootPopOp>(op))
      return emptyRootRecords.contains(pop.getRecord());
    return false;
  };
  DenseMap<Block *, unsigned> order;
  for (auto [i, block] : llvm::enumerate(source))
    order[&block] = i;
  DenseSet<Block *> visited, pure;
  SmallVector<Block *> work{first};
  bool idle = false, checkpoint = false;
  while (!work.empty()) {
    Block *block = work.pop_back_val();
    if (!visited.insert(block).second)
      continue;
    Operation *term = block->getTerminator();
    bool forward = isa<cf::BranchOp, cf::CondBranchOp>(term);
    auto ret = dyn_cast<sim::SimReturnOp>(term);
    auto rearm =
        ret ? schedule::get<schedule::Field::EvalRearmContinuation>(ret)
            : IntegerAttr{};
    bool returnsIdle = rearm && rearm.getUInt() == continuation &&
                       (ret.getNumOperands() == 0 ||
                        (ret.getNumOperands() == 1 &&
                         matchPattern(ret.getOperand(0), m_Zero())));
    bool safe = forward || returnsIdle;
    for (Operation &op : block->getOperations()) {
      if (llvm::any_of(op.getOperands(), [&](Value value) {
            auto arg = dyn_cast<BlockArgument>(value);
            return arg && arg.getOwner() == first;
          })) {
        safe = false;
        break;
      }
      if (&op == term || rootScaffolding(&op))
        continue;
      // No generic loads, calls, GC polls, stores or NBA stages may be
      // replayed. A lazy root record is still empty on every admitted path:
      // all pushes and every store except its own initialization stop here.
      if (auto alloc = dyn_cast<LLVM::AllocaOp>(op)) {
        if (block == first &&
            alloc.getArraySize().getDefiningOp<LLVM::ConstantOp>())
          continue;
        safe = false;
        break;
      }
      if (op.getNumRegions() ||
          !(isa<schedule::NativeStateLoadOp, LLVM::ConstantOp, LLVM::ZeroOp,
                LLVM::GEPOp, LLVM::TruncOp, schedule::NativeHandleOffsetOp>(
                op) ||
            (isa<arith::ArithDialect>(op.getDialect()) &&
             isMemoryEffectFree(&op)))) {
        safe = false;
        break;
      }
    }
    if (!safe) {
      checkpoint = true;
      continue;
    }
    for (Block *succ : term->getSuccessors())
      if (order[succ] <= order[block] &&
          !schedule::has<schedule::Field::BoundedLoopLatch>(term))
        return false;
    pure.insert(block);
    idle |= returnsIdle;
    llvm::append_range(work, term->getSuccessors());
  }
  if (!idle || !checkpoint || !pure.contains(first))
    return false;

  IRMapping mapping;
  Region &region = wrapper.getBody();
  Block *handoff = new Block;
  region.push_back(handoff);
  for (Block &block : source) {
    if (!pure.contains(&block))
      continue;
    Block *dest = &block == first ? &region.front() : new Block;
    if (&block != first)
      region.push_back(dest);
    mapping.map(&block, dest);
    if (&block != first)
      for (BlockArgument arg : block.getArguments())
        mapping.map(arg, dest->addArgument(arg.getType(), arg.getLoc()));
  }
  auto edgeArgs = [&](Block *dest, ValueRange args) {
    SmallVector<Value> values;
    if (pure.contains(dest))
      for (Value v : args)
        values.push_back(mapping.lookup(v));
    return values;
  };
  auto target = [&](Block *b) {
    return pure.contains(b) ? mapping.lookup(b) : handoff;
  };
  DominanceInfo dominance(body);
  for (auto *node : llvm::depth_first(dominance.getRootNode(&source))) {
    Block *block = node->getBlock();
    if (!pure.contains(block))
      continue;
    builder.setInsertionPointToEnd(mapping.lookup(block));
    for (Operation &op : block->without_terminator())
      if (!rootScaffolding(&op))
        builder.clone(op, mapping);
    Operation *term = block->getTerminator();
    Location loc = term->getLoc();
    if (auto br = dyn_cast<cf::BranchOp>(term)) {
      cf::BranchOp::create(builder, loc, target(br.getDest()),
                           edgeArgs(br.getDest(), br.getDestOperands()));
    } else if (auto br = dyn_cast<cf::CondBranchOp>(term)) {
      cf::CondBranchOp::create(
          builder, loc, mapping.lookup(br.getCondition()),
          target(br.getTrueDest()),
          edgeArgs(br.getTrueDest(), br.getTrueDestOperands()),
          target(br.getFalseDest()),
          edgeArgs(br.getFalseDest(), br.getFalseDestOperands()));
    } else {
      if (auto module = wrapper->getParentOfType<ModuleOp>();
          native::has<native::CheckWakeups>(module))
        createSleepNote(module, builder, loc, wrapper.getArgument(0), actorSlot,
                        continuation, /*asleep=*/true);
      LLVM::ReturnOp::create(
          builder, loc,
          llvmConstant(builder, loc, builder.getI32Type(), TALOS_RT_OK));
    }
  }
  builder.setInsertionPointToEnd(handoff);
  return true;
}

LogicalResult makeRuntimeCheckpointWrapper(
    ModuleOp module, sim::SimFuncOp actor, sim::SimFuncOp idleCandidate,
    StringRef wrapperName, uint32_t actorSlot, uint32_t continuation) {
  OpBuilder builder(module.getContext());
  builder.setInsertionPointToEnd(module.getBody());
  Location location = actor.getLoc();
  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  auto functionType = LLVM::LLVMFunctionType::get(i32, {pointer}, false);

  if (failed(materializeEvalCheckpointHandoffGlobals(module)))
    return failure();

  // This wrapper can survive a conservative late handoff from Eval to the
  // legacy AOT scheduler.  Declare its runtime dependency at the point where
  // the reference is created instead of relying on accepted-Eval plan
  // materialization to do so later.
  declareNativeRuntime(module, NativeRuntimeEntry::SchedulerExecuteAotActor);

  std::string callbackName = (Twine(wrapperName) + ".checkpoint").str();
  auto callback =
      LLVM::LLVMFuncOp::create(builder, location, callbackName, functionType);
  copyNativePartition(actor, callback);
  callback.setPrivate();
  Block *callbackEntry = callback.addEntryBlock(builder);
  builder.setInsertionPointToStart(callbackEntry);
  Value callbackStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::SchedulerExecuteAotActor),
          ValueRange{callbackEntry->getArgument(0),
                     llvmConstant(builder, location, i32, actorSlot)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, callbackStatus);

  builder.setInsertionPointAfter(callback);
  auto wrapper =
      LLVM::LLVMFuncOp::create(builder, location, wrapperName, functionType);
  copyNativePartition(actor, wrapper);
  wrapper.setPrivate();
  // IEEE 1800-2017 Clauses 31.7 and 31.9.1 require the generic coordinator to
  // observe a primary publication and a transport monitor to register its
  // delayed commit before generated periodic execution can advance time.
  // Publish an exact cold checkpoint without placing process creation or
  // scheduler calls in the generated evaluator's hot closure.
  ::talos::schedule::set<schedule::metadata::evalMayTerminate>(
      wrapper, builder.getUnitAttr());
  ::talos::schedule::set<schedule::metadata::evalCheckpointSafe>(
      wrapper, builder.getUnitAttr());
  wrapper->setAttr("passthrough", builder.getArrayAttr(
                                      {builder.getStringAttr("alwaysinline")}));
  Block *entry = wrapper.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  if (idleCandidate &&
      guardIdleCheckpoint(idleCandidate, wrapper, builder, actorSlot,
                          continuation) &&
      native::has<native::DebugTiming>(module))
    llvm::errs() << "talos idle checkpoint guard: "
                 << idleCandidate.getSymName() << '\n';
  LLVM::StoreOp::create(builder, location,
                        llvmConstant(builder, location, i32, actorSlot),
                        LLVM::AddressOfOp::create(builder, location, pointer,
                                                  evalCheckpointActorName),
                        4);
  LLVM::StoreOp::create(
      builder, location, llvmConstant(builder, location, i32, continuation),
      LLVM::AddressOfOp::create(builder, location, pointer,
                                evalCheckpointContinuationName),
      4);
  LLVM::StoreOp::create(
      builder, location,
      LLVM::AddressOfOp::create(builder, location, pointer, callbackName),
      LLVM::AddressOfOp::create(builder, location, pointer,
                                evalCheckpointCallbackName),
      8);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, i32, TALOS_RT_AOT_GENERATED_CHECKPOINT));
  return success();
}

} // namespace talos::detail
