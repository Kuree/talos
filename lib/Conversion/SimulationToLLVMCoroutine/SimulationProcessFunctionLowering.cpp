//===- SimulationProcessFunctionLowering.cpp - Native function lowering ===//

#include "SimulationProcessFunctionLowering.h"
#include "SimulationProcessWrapperLowering.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Conversion/SimulationTimeLowering.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"

#include <limits>

using namespace mlir;

namespace talos::detail {

namespace {

// Process control in a zero-time callable completes synchronously when it
// targets another process. Suspending a dynamically selected current process
// would have to preserve and later reconstruct the native call stack; until
// that ABI is available, return a checked lifecycle failure instead of
// miscompiling the continuation (a function may not suspend its own process
// anyway, IEEE 1800-2023 9.7). Resuming the current process, which is running
// and so not suspended, has no effect (9.7). Killing the current process or an
// ancestor never resumes it: the callable returns
// TALOS_RT_PROCESS_KILLED_CURRENT and every caller unwinds to the process,
// which then terminates. Bytecode retains the complete callable-control
// behavior. As on a normal return, the callable first releases the argument
// `references` its caller passed on to it.
LogicalResult lowerCallableProcessControls(func::FuncOp function,
                                           ArrayRef<int64_t> references) {
  SmallVector<schedule::NativeProcessControlOp> controls;
  function.walk([&](schedule::NativeProcessControlOp control) {
    controls.push_back(control);
  });
  if (controls.empty())
    return success();
  if (function.getResultTypes().empty() ||
      function.getResultTypes().back() !=
          IntegerType::get(function.getContext(), 32))
    return function.emitError(
        "callable process control is missing its threaded status result");

  IRRewriter rewriter(function.getContext());
  Type i32 = rewriter.getI32Type();
  auto makeReturn = [&](Location location, Value status) -> LogicalResult {
    SmallVector<Value> results;
    for (Type type : function.getResultTypes().drop_back()) {
      Value zero = zeroNativeValue(rewriter, location, type);
      if (!zero)
        return function.emitError()
               << "cannot materialize callable-control result for " << type;
      results.push_back(zero);
    }
    results.push_back(status);
    emitManagedRootRangePop(rewriter, location, function);
    func::ReturnOp::create(rewriter, location, results);
    return success();
  };

  for (schedule::NativeProcessControlOp control : controls) {
    Location location = control.getLoc();
    Value controlledProcess = control.getProcess();
    sim::ProcessControlKind controlKind = control.getKind();
    Block *continuation = control.getContinuation();
    SmallVector<Value> continuationOperands(control.getContinuationOperands());
    Region *region = control->getParentRegion();
    Block *invokeControl = new Block;
    Block *dispatch = new Block;
    Block *continueAction = new Block;
    Block *killedAction = new Block;
    Block *unsupportedAction = new Block;
    Block *failureBlock = new Block;
    failureBlock->addArgument(i32, location);
    region->push_back(invokeControl);
    region->push_back(dispatch);
    region->push_back(continueAction);
    region->push_back(killedAction);
    region->push_back(unsupportedAction);
    region->push_back(failureBlock);

    rewriter.setInsertionPoint(control);
    Value disposition = entryAlloca(rewriter, location, i32, 1, 4);
    LLVM::StoreOp::create(rewriter, location,
                          llvmConstant(rewriter, location, i32,
                                       TALOS_RT_PROCESS_CONTROL_CONTINUE),
                          disposition, 4);
    Value context = managedContextAndLane(rewriter, location).first;
    if (controlKind == sim::ProcessControlKind::Kill) {
      cf::BranchOp::create(rewriter, location, invokeControl);
    } else {
      Value current =
          LLVM::CallOp::create(
              rewriter, location, TypeRange{rewriter.getI64Type()},
              getNativeRuntimeCallee(rewriter.getContext(),
                                     NativeRuntimeEntry::ProcessCurrent),
              ValueRange{context})
              .getResult();
      Value targetsCurrent =
          arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::eq,
                                current, controlledProcess);
      Block *self = controlKind == sim::ProcessControlKind::Resume
                        ? continueAction
                        : unsupportedAction;
      cf::CondBranchOp::create(rewriter, location, targetsCurrent, self,
                               ValueRange{}, invokeControl, ValueRange{});
    }
    rewriter.eraseOp(control);

    rewriter.setInsertionPointToStart(invokeControl);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ProcessControl),
            ValueRange{context, controlledProcess,
                       llvmConstant(rewriter, location, i32,
                                    static_cast<uint32_t>(controlKind)),
                       disposition})
            .getResult();
    Value succeeded = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(rewriter, location, succeeded, dispatch,
                             ValueRange{}, failureBlock, ValueRange{status});

    rewriter.setInsertionPointToStart(dispatch);
    Value selected =
        LLVM::LoadOp::create(rewriter, location, i32, disposition, 4);
    cf::SwitchOp::create(
        rewriter, location, selected, unsupportedAction, ValueRange{},
        ArrayRef<APInt>{APInt(32, TALOS_RT_PROCESS_CONTROL_CONTINUE),
                        APInt(32, TALOS_RT_PROCESS_CONTROL_KILL_CURRENT)},
        BlockRange{continueAction, killedAction},
        ArrayRef<ValueRange>{ValueRange{}, ValueRange{}});

    rewriter.setInsertionPointToStart(continueAction);
    cf::BranchOp::create(rewriter, location, continuation,
                         continuationOperands);

    rewriter.setInsertionPointToStart(killedAction);
    for (int64_t index : references)
      emitNativeStateRelease(rewriter, location, function.getArgument(index),
                             /*ownerReference=*/false);
    if (failed(makeReturn(location,
                          llvmConstant(rewriter, location, i32,
                                       TALOS_RT_PROCESS_KILLED_CURRENT))))
      return failure();

    rewriter.setInsertionPointToStart(unsupportedAction);
    if (failed(makeReturn(location, llvmConstant(rewriter, location, i32,
                                                 TALOS_RT_INVALID_LIFECYCLE))))
      return failure();

    rewriter.setInsertionPointToStart(failureBlock);
    if (failed(makeReturn(location, failureBlock->getArgument(0))))
      return failure();
  }
  return success();
}

} // namespace

FailureOr<PreparedPlainNativeProcess>
preparePlainNativeProcess(sim::SimFuncOp function,
                          const SimulationProcessFrameAnalysis &analysis) {
  if (!function.getResultTypes().empty())
    return function.emitError("simulation process cannot return values");
  if (failed(lowerSimulationTimeOperations(function)))
    return failure();
  ModuleOp module = function->getParentOfType<ModuleOp>();
  Location location = function.getLoc();
  MLIRContext *context = function.getContext();
  std::string baseName = function.getSymName().str();
  uint64_t stableID = function.getCodeUnitId().value_or(
      stableProcessID(baseName) &
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
  context->getOrLoadDialect<func::FuncDialect>();
  SmallVector<Type> inputTypes;
  for (BlockArgument argument : function.getBody().front().getArguments())
    inputTypes.push_back(convertProcessType(argument.getType(), context));
  OpBuilder builder(function);
  auto body = func::FuncOp::create(
      builder, location, baseName,
      FunctionType::get(context, inputTypes, TypeRange{builder.getI32Type()}));
  native::set<native::EntryKind>(
      body, builder.getI32IntegerAttr(
                static_cast<uint32_t>(function.getEntryKind())));
  native::set<native::ScratchSize>(body, builder.getI64IntegerAttr(0));
  copyNativePartition(function, body);
  if (auto roles = ::talos::schedule::get<schedule::Field::EvalRole>(function))
    ::talos::schedule::set<schedule::Field::EvalRole>(body, roles);
  bool unmanagedNative = native::has<native::Unmanaged>(function);
  bool virtualOwner = native::has<native::VirtualOwner>(function);
  body.getBody().takeBody(function.getBody());
  function.erase();
  for (Block &block : body.getBody())
    for (BlockArgument argument : block.getArguments())
      argument.setType(convertProcessType(argument.getType(), context));
  return PreparedPlainNativeProcess{
      module,   body,      location,        std::move(baseName),
      stableID, &analysis, unmanagedNative, virtualOwner};
}

LogicalResult
lowerPreparedPlainNativeProcess(PreparedPlainNativeProcess &process) {
  func::FuncOp body = process.body;
  MLIRContext *context = body.getContext();
  if (failed(lowerNativeDPICalls(body)))
    return failure();

  IRRewriter rewriter(context);
  if (failed(lowerNativeFunctionBody(body, NativeReturnLowering::SuccessStatus,
                                     NativeCallResultLowering::Preserve)))
    return failure();

  SmallVector<sim::SimStatusCheckOp> checks;
  body.walk([&](sim::SimStatusCheckOp check) { checks.push_back(check); });
  // Split from the last check backwards so each operation moves once, and
  // find the managed-root record once rather than at every failure exit.
  DenseMap<Operation *, Block *> continuations;
  for (sim::SimStatusCheckOp check : llvm::reverse(checks))
    continuations[check] =
        check->getBlock()->splitBlock(std::next(check->getIterator()));
  Value rootRecord =
      checks.empty() ? Value() : findManagedRootRangeRecord(body);
  for (sim::SimStatusCheckOp check : checks) {
    Block *continuation = continuations.lookup(check);
    Block *failure = new Block;
    body.getBody().push_back(failure);
    rewriter.setInsertionPoint(check);
    Value ok = runtime::RTStatusIsOp::create(
        rewriter, check.getLoc(), rewriter.getI1Type(), check.getStatus(),
        runtime::StatusCode::Ok);
    cf::CondBranchOp::create(rewriter, check.getLoc(), ok, continuation,
                             ValueRange{}, failure, ValueRange{});
    Value status = check.getStatus();
    bool pushFailure = check.getRootRangePush();
    bool callerKill = check.getCallerKill();
    rewriter.eraseOp(check);
    rewriter.setInsertionPointToStart(failure);
    Value bits = runtime::RTStatusToBitsOp::create(
        rewriter, body.getLoc(), rewriter.getI32Type(), status);
    // A called subroutine that killed this process (IEEE 1800-2023 9.7)
    // ends it like a kill in its own body: return without a failure.
    if (callerKill) {
      Value killed = runtime::RTStatusIsOp::create(
          rewriter, body.getLoc(), rewriter.getI1Type(), status,
          runtime::StatusCode::ProcessKilledCurrent);
      bits = arith::SelectOp::create(
          rewriter, body.getLoc(), killed,
          llvmConstant(rewriter, body.getLoc(), rewriter.getI32Type(),
                       TALOS_RT_OK),
          bits);
    }
    if (!pushFailure)
      emitManagedRootRangePop(rewriter, body.getLoc(), body, rootRecord);
    func::ReturnOp::create(rewriter, body.getLoc(), bits);
  }

  return success();
}

LogicalResult
finishPreparedPlainNativeProcess(PreparedPlainNativeProcess &process,
                                 SymbolTable &embeddedSymbols) {
  if (failed(makePlainNativeWrappers(process.module, process.body,
                                     process.baseName, *process.analysis)))
    return failure();
  return makeProcessDescriptor(
      process.module, embeddedSymbols, process.location, process.baseName,
      process.stableID, *process.analysis, process.unmanagedNative,
      /*usesCoroutine=*/false, /*tableProcess=*/false, process.virtualOwner);
}

LogicalResult
lowerPlainNativeProcess(sim::SimFuncOp function,
                        const SimulationProcessFrameAnalysis &analysis) {
  FailureOr<PreparedPlainNativeProcess> prepared =
      preparePlainNativeProcess(function, analysis);
  if (failed(prepared))
    return failure();
  materializeNativeSpawnBatches(prepared->body);
  if (failed(materializeSharedNativeWrappers(prepared->module, false)) ||
      failed(lowerPreparedPlainNativeProcess(*prepared)))
    return failure();
  SymbolTable embeddedSymbols(prepared->module);
  return finishPreparedPlainNativeProcess(*prepared, embeddedSymbols);
}

FailureOr<PreparedOrdinaryNativeFunction>
prepareOrdinaryFunction(sim::SimFuncOp function) {
  if (failed(lowerSimulationTimeOperations(function)))
    return failure();
  auto visibility = SymbolTable::getSymbolVisibility(function);
  Location location = function.getLoc();
  std::string symbolName = function.getSymName().str();
  FunctionType functionType = function.getFunctionType();
  SmallVector<Type> inputTypes;
  SmallVector<Type> resultTypes;
  for (Type type : functionType.getInputs())
    inputTypes.push_back(convertProcessType(type, function.getContext()));
  for (Type type : functionType.getResults())
    resultTypes.push_back(convertProcessType(type, function.getContext()));
  uint32_t entryKind = static_cast<uint32_t>(function.getEntryKind());
  bool observer =
      function.getEntryKind() == sim::EntryKind::Observer &&
      !::talos::schedule::has<::talos::schedule::Field::OverrideEvaluator>(
          function);
  auto observerWidth =
      ::talos::schedule::get<::talos::schedule::Field::ObserverWidth>(function);
  auto observerFourState =
      ::talos::schedule::get<::talos::schedule::Field::ObserverFourState>(
          function);
  auto evalFourStateSource =
      ::talos::schedule::get<::talos::schedule::Field::EvalFourStateSource>(
          function);
  auto evalPromotionRanges = ::talos::schedule::get<
      ::talos::schedule::Field::EvalLocalPromotionRanges>(function);
  auto conditionalPromotionProbe = ::talos::schedule::get<
      ::talos::schedule::Field::EvalConditionalPromotionProbe>(function);
  auto conditionalPromotionRanges = ::talos::schedule::get<
      ::talos::schedule::Field::EvalConditionalPromotionRanges>(function);
  auto evalConditionallyTwoState = ::talos::schedule::get<
      ::talos::schedule::Field::EvalConditionallyTwoState>(function);
  auto evalPathKnownProbe =
      ::talos::schedule::get<::talos::schedule::Field::EvalPathKnownProbe>(
          function);
  auto evalPathKnownPredicate =
      ::talos::schedule::get<::talos::schedule::Field::EvalPathKnownPredicate>(
          function);
  auto evalInfallible =
      ::talos::schedule::get<schedule::Field::EvalInfallible>(function);
  auto evalRawCaptures =
      ::talos::schedule::get<schedule::Field::EvalRawCaptures>(function);
  auto evalSelectedTwoState =
      ::talos::schedule::get<::talos::schedule::Field::EvalSelectedTwoState>(
          function);
  auto evalRole = ::talos::schedule::get<schedule::Field::EvalRole>(function);
  auto transferredReferences =
      native::get<native::TransferredReferences>(function);
  ArrayAttr outlinedPassthrough;
  if (::talos::schedule::has<::talos::schedule::Field::OutlinedPrimitiveMember>(
          function)) {
    outlinedPassthrough = function->getAttrOfType<ArrayAttr>("passthrough");
    if (!outlinedPassthrough || outlinedPassthrough.size() != 1 ||
        outlinedPassthrough[0] !=
            StringAttr::get(function.getContext(), "noinline"))
      return function.emitError(
                 "outlined primitive member must be marked noinline"),
             failure();
  }
  function.getContext()->getOrLoadDialect<func::FuncDialect>();
  OpBuilder builder(function.getContext());
  builder.setInsertionPoint(function);
  auto replacement =
      func::FuncOp::create(builder, location, builder.getStringAttr(symbolName),
                           TypeAttr::get(FunctionType::get(
                               function.getContext(), inputTypes, resultTypes)),
                           StringAttr{}, ArrayAttr{}, ArrayAttr{}, UnitAttr{});
  SymbolTable::setSymbolVisibility(replacement, visibility);
  native::set<native::EntryKind>(replacement,
                                 builder.getI32IntegerAttr(entryKind));
  native::set<native::ScratchSize>(replacement, builder.getI64IntegerAttr(0));
  copyNativePartition(function, replacement);
  if (outlinedPassthrough)
    replacement->setAttr("llvm.no_inline", builder.getUnitAttr());
  if (evalFourStateSource)
    ::talos::schedule::set<::talos::schedule::Field::EvalFourStateSource>(
        replacement, evalFourStateSource);
  if (evalPromotionRanges)
    ::talos::schedule::set<::talos::schedule::Field::EvalLocalPromotionRanges>(
        replacement, evalPromotionRanges);
  if (conditionalPromotionProbe)
    ::talos::schedule::set<
        ::talos::schedule::Field::EvalConditionalPromotionProbe>(
        replacement, conditionalPromotionProbe);
  if (conditionalPromotionRanges)
    ::talos::schedule::set<
        ::talos::schedule::Field::EvalConditionalPromotionRanges>(
        replacement, conditionalPromotionRanges);
  if (evalConditionallyTwoState)
    ::talos::schedule::set<::talos::schedule::Field::EvalConditionallyTwoState>(
        replacement, evalConditionallyTwoState);
  if (discardable::has<schedule::ProcessCheckpoint>(function))
    discardable::mark<schedule::ProcessCheckpoint>(replacement);
  if (evalPathKnownProbe)
    ::talos::schedule::set<::talos::schedule::Field::EvalPathKnownProbe>(
        replacement, evalPathKnownProbe);
  if (evalPathKnownPredicate)
    ::talos::schedule::set<::talos::schedule::Field::EvalPathKnownPredicate>(
        replacement, evalPathKnownPredicate);
  if (evalInfallible)
    ::talos::schedule::set<schedule::Field::EvalInfallible>(replacement,
                                                            evalInfallible);
  if (evalRawCaptures)
    ::talos::schedule::set<schedule::Field::EvalRawCaptures>(replacement,
                                                             evalRawCaptures);
  if (evalSelectedTwoState)
    ::talos::schedule::set<::talos::schedule::Field::EvalSelectedTwoState>(
        replacement, evalSelectedTwoState);
  if (evalRole)
    ::talos::schedule::set<schedule::Field::EvalRole>(replacement, evalRole);
  replacement.getBody().takeBody(function.getBody());
  function.erase();
  for (Block &block : replacement.getBody())
    for (BlockArgument argument : block.getArguments())
      argument.setType(
          convertProcessType(argument.getType(), replacement.getContext()));
  return PreparedOrdinaryNativeFunction{replacement, observer, observerWidth,
                                        observerFourState,
                                        transferredReferences};
}

LogicalResult
lowerPreparedOrdinaryFunction(PreparedOrdinaryNativeFunction &function) {
  func::FuncOp replacement = function.body;
  if (failed(lowerNativeDPICalls(replacement)))
    return failure();
  if (failed(lowerNativeFunctionBody(
          replacement, NativeReturnLowering::Preserve,
          NativeCallResultLowering::ConvertProcessTypes)))
    return failure();
  if (failed(lowerCallableProcessControls(
          replacement, function.transferredReferences
                           ? function.transferredReferences.asArrayRef()
                           : ArrayRef<int64_t>{})))
    return failure();
  if (function.observer) {
    if (!function.observerWidth || !function.observerFourState)
      return replacement.emitError(
          "observer entry is missing native descriptor metadata");
    OpBuilder builder(replacement.getContext());
    native::set<native::ObserverWidth>(
        replacement, builder.getI32IntegerAttr(
                         function.observerWidth.getValue().getZExtValue()));
    native::set<native::ObserverFourState>(
        replacement,
        builder.getBoolAttr(function.observerFourState.getValue()));
  }
  return success();
}

LogicalResult lowerOrdinaryFunction(sim::SimFuncOp function) {
  FailureOr<PreparedOrdinaryNativeFunction> prepared =
      prepareOrdinaryFunction(function);
  if (failed(prepared))
    return failure();
  materializeNativeSpawnBatches(prepared->body);
  return lowerPreparedOrdinaryFunction(*prepared);
}

} // namespace talos::detail
