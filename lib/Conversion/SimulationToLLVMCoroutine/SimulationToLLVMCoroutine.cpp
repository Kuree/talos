//===- SimulationToLLVMCoroutine.cpp - Native process coroutines ---------===//

#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "../SimulationToSchedule/NativePipeline.h"
#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Schedule/Transforms/NativeTransforms.h"

#include "NativeSymbolUses.h"
#include "SimulationAOTPlanning.h"
#include "SimulationNBALowering.h"
#include "SimulationPackedLowering.h"
#include "SimulationProcessActivationLowering.h"
#include "SimulationProcessCoroutineLowering.h"
#include "SimulationProcessFunctionLowering.h"
#include "SimulationProcessWrapperLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/IntegerRangeIPO.h"
#include "talos/Analysis/ManagedCollectionAnalysis.h"

#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationCopyProcessAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Analysis/StaticSpecializationAnalysis.h"
#include "talos/Conversion/FunctionalCoverageSchemaVerification.h"
#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Conversion/ArithToLLVM/ArithToLLVM.h"
#include "mlir/Conversion/ControlFlowToLLVM/ControlFlowToLLVM.h"
#include "mlir/Conversion/FuncToLLVM/ConvertFuncToLLVM.h"
#include "mlir/Conversion/LLVMCommon/LoweringOptions.h"
#include "mlir/Conversion/LLVMCommon/Pattern.h"
#include "mlir/Conversion/LLVMCommon/TypeConverter.h"
#include "mlir/Conversion/MathToLLVM/MathToLLVM.h"
#include "mlir/Conversion/SCFToControlFlow/SCFToControlFlow.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/Dialect/UB/IR/UBOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Target/LLVMIR/Dialect/Builtin/BuiltinToLLVMIRTranslation.h"
#include "mlir/Target/LLVMIR/Dialect/LLVMIR/LLVMToLLVMIRTranslation.h"
#include "mlir/Transforms/DialectConversion.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"
#include "mlir/Transforms/Mem2Reg.h"
#include "mlir/Transforms/Passes.h"
#include "mlir/Transforms/RegionUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/Support/Error.h"

#include <algorithm>
#include <chrono>
#include <limits>

using namespace mlir;

namespace talos {

static void populateNativeBodyPatterns(const LLVMTypeConverter &converter,
                                       RewritePatternSet &patterns);
static void populateSimulationCoroutineBodyToLLVMPatterns(
    const LLVMTypeConverter &converter, RewritePatternSet &patterns,
    SymbolTableCollection *symbolTables = nullptr);

#define GEN_PASS_DEF_CONVERTPREPAREDSIMPROCESSESTOLLVMCOROUTINESPASS
#define GEN_PASS_DEF_PREPARENATIVELLVMFUNCTIONSPASS
#define GEN_PASS_DEF_CONVERTNATIVEFUNCTIONBODYPASS
#define GEN_PASS_DEF_FINALIZENATIVELLVMPASS
#define GEN_PASS_DEF_FINALIZENATIVELLVMWRAPPERSPASS
#define GEN_PASS_DEF_MATERIALIZENATIVEEVALROUTESPASS
#define GEN_PASS_DEF_PUBLISHNATIVEPROOFSPASS
#define GEN_PASS_DEF_MATERIALIZENATIVEEVALGROUPBODIESPASS
#define GEN_PASS_DEF_MATERIALIZENATIVEEVALTRANSACTIONSPASS
#define GEN_PASS_DEF_FINALIZENATIVEFUNCTIONSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

class ExpandIntegerPower final : public OpRewritePattern<math::IPowIOp> {
public:
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(math::IPowIOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto type = cast<IntegerType>(op.getType());
    Value one = arith::ConstantOp::create(rewriter, loc, type,
                                          rewriter.getIntegerAttr(type, 1));
    SmallVector<Type> loopTypes{type, type, type};
    SmallVector<Value> initial{one, op.getLhs(), op.getRhs()};
    auto loop = scf::WhileOp::create(
        rewriter, loc, loopTypes, initial,
        [&](OpBuilder &nested, Location nestedLoc, ValueRange arguments) {
          Value zero = arith::ConstantOp::create(
              nested, nestedLoc, type, nested.getIntegerAttr(type, 0));
          Value keepGoing = arith::CmpIOp::create(
              nested, nestedLoc, arith::CmpIPredicate::ne, arguments[2], zero);
          scf::ConditionOp::create(nested, nestedLoc, keepGoing, arguments);
        },
        [&](OpBuilder &nested, Location nestedLoc, ValueRange arguments) {
          Value lowBit = arguments[2];
          if (type.getWidth() != 1)
            lowBit = arith::TruncIOp::create(nested, nestedLoc,
                                             nested.getI1Type(), lowBit);
          Value multiplied = arith::MulIOp::create(nested, nestedLoc,
                                                   arguments[0], arguments[1]);
          Value selected = arith::SelectOp::create(nested, nestedLoc, lowBit,
                                                   multiplied, arguments[0]);
          Value squared = arith::MulIOp::create(nested, nestedLoc, arguments[1],
                                                arguments[1]);
          Value one = arith::ConstantOp::create(nested, nestedLoc, type,
                                                nested.getIntegerAttr(type, 1));
          Value remaining =
              arith::ShRUIOp::create(nested, nestedLoc, arguments[2], one);
          scf::YieldOp::create(nested, nestedLoc,
                               ValueRange{selected, squared, remaining});
        });
    if (!loop || loop->getNumResults() != loopTypes.size())
      return rewriter.notifyMatchFailure(op,
                                         "failed to build power loop results");
    SmallVector<Value> replacement{loop.getResult(0)};
    rewriter.replaceOp(op, replacement);
    return success();
  }
};

using detail::buildNativeStateLayout;
using detail::callsNativeRuntime;
using detail::convertProcessType;
using detail::declareNativeRuntimeABI;
using detail::declareTableProcessRuntimeABI;
using detail::evalRuntimeNBAFallbackAttr;
using detail::evalRuntimeNBARequiredAttr;
using detail::finishPreparedPlainNativeProcess;
using detail::finishPreparedSuspendableProcess;
using detail::insertAutomaticOwnerReleases;
using detail::lowerPackedSimulationOperations;
using detail::lowerPreparedOrdinaryFunction;
using detail::lowerPreparedPlainNativeProcess;
using detail::lowerPreparedSuspendableProcess;
using detail::makeDirectFragmentWrapper;
using detail::makeNativeAOTPlanLegacy;
using detail::makeNativeEvalPlan;
using detail::makeProcessActivationHelper;
using detail::makeProcessDescriptor;
using detail::makeProcessSpawnHelper;
using detail::makeRuntimeCheckpointWrapper;
using detail::makeSchedulerMain;
using detail::materializeDPIThunks;
using detail::materializeGeneratedNBAAccumulators;
using detail::materializeManagedMethodThunks;
using detail::materializeNativeDPIExportThunks;
using detail::materializeNativeObserverThunks;
using detail::materializeNativePeriodicClockPlan;
using detail::materializeNativeSchedulerGlobals;
using detail::materializeNativeStatePlanes;
using detail::materializeVPIDelayCells;
using detail::NativeDirectFragment;
using detail::NativeEvalFanoutOwner;
using detail::NativeEvalFanoutOwnerKind;
using detail::NativePeriodicAlias;
using detail::NativePeriodicClock;
using detail::NativePromotionRange;
using detail::NativeSchedulePlan;
using detail::NativeStateLayout;
using detail::NativeStaticFanoutPlan;
using detail::NativeStaticNBAPlan;
using detail::NativeThreeTierKernelPlan;
using detail::NativeThreeTierPlan;
using detail::populateContextRuntimeToLLVMConversionPattern;
using detail::PreparedOrdinaryNativeFunction;
using detail::PreparedPlainNativeProcess;
using detail::PreparedSuspendableProcess;
using detail::prepareManagedLowering;
using detail::prepareOrdinaryFunction;
using detail::preparePlainNativeProcess;
using detail::prepareSuspendableProcess;
using detail::stableProcessID;
using detail::threadProcessStateThroughCFG;

// An outlined checkpoint is called with a context and returns a status.
// Unlike the source actor, it has no executing process (9.7, 16.9.3).
bool hasCheckpointABI(LLVM::LLVMFuncOp function) {
  auto type = function.getFunctionType();
  return !type.isVarArg() && type.getReturnType().isInteger(32) &&
         type.getParams().size() == 1 &&
         type.getParams().front() ==
             LLVM::LLVMPointerType::get(function.getContext());
}

// Whether a function reports a runtime status to its caller. The status
// follows the values of the function (threadRuntimeStatuses), so a function
// with values returns a struct with the status last.
bool returnsRuntimeStatus(LLVM::LLVMFuncOp function) {
  Type result = function.getFunctionType().getReturnType();
  if (auto results = dyn_cast<LLVM::LLVMStructType>(result))
    return !results.getBody().empty() &&
           results.getBody().back().isInteger(32);
  return result.isInteger(32);
}

// Calls intercepted by a path probe and executed only by its cold copy.
// The same list controls the cut and verification of the complete copy.
bool isEvalCallbackCall(LLVM::CallOp call, const SymbolTable &symbols) {
  auto name = call.getCallee();
  auto entry = name ? getNativeRuntimeEntry(*name) : std::nullopt;
  if (!entry)
    return false;
  using Entry = NativeRuntimeEntry;
  switch (*entry) {
  case Entry::Display:
  case Entry::FileEpoch:
  case Entry::SchedulerStop:
  case Entry::DeferredEnqueue:
  case Entry::DeferredEnqueueForAssertion:
  case Entry::ImportCallNoncontext:
  case Entry::ImportCallNoncontextGuarded:
    return true;
  case Entry::StringOutputFields:
  case Entry::StringOutputFormat:
  case Entry::StringScanField: {
    auto args = call.getArgOperands();
    if (args.size() + 1 != getNativeRuntimeSignature(*entry).size())
      return false;
    if (*entry == Entry::StringScanField) {
      // Field extraction (21.3.4.3) takes the lane explicitly. The
      // owner's query becomes an acquisition after the direct copies split.
      Operation *lane = args.front().getDefiningOp();
      if (!callsNativeRuntime(lane, Entry::GcCurrentLane) &&
          !callsNativeRuntime(lane, Entry::GcEvalLaneAcquire))
        return false;
    } else {
      // ProcessAOT enters a ManagedExecutionScope around the checkpoint
      // callback. Both formatters (21.3.3) use that context's current lane.
      auto body = call->getParentOfType<LLVM::LLVMFuncOp>();
      if (!hasCheckpointABI(body) || args.front() != body.getArgument(0))
        return false;
    }
    // The failure exit propagates the status to the scheduler (4.6).
    return llvm::any_of(call->getUsers(), [](Operation *user) {
      return isa<LLVM::ReturnOp>(user);
    });
  }
  case Entry::ClockedSampleRead:
    // A separate clocked sampler maintains this ring (16.9.3). Reading
    // it needs a checked status but no current process. SampledHistory
    // also updates the calling process's ring and cannot run here.
    return !call->use_empty();
  case Entry::ImportCallWords: {
    // Only materializeDPIWordAdapters supplies a closed executable with
    // these noncontext function adapters (IEEE 1800-2023 35.5.1.3).
    // Require the actual adapter and its word signature. An inline call
    // retains its own site permission and is never a cut.
    auto args = call.getArgOperands();
    if (!native::has<native::ClosedExecutable>(
            call->getParentOfType<ModuleOp>()) ||
        schedule::has<schedule::Field::EvalInlineWordImport>(call) ||
        args.size() != 5 || call->use_empty())
      return false;
    auto address = args[3].getDefiningOp<LLVM::AddressOfOp>();
    auto adapter =
        address ? symbols.lookup<LLVM::LLVMFuncOp>(address.getGlobalName())
                : LLVM::LLVMFuncOp{};
    if (!adapter || adapter.isExternal() || dpi::has<dpi::Context>(adapter) ||
        dpi::has<dpi::Task>(adapter))
      return false;
    auto signature = dpi::get<dpi::ABISignature>(adapter);
    auto inputs = dpi::get<dpi::LogicalInputs>(adapter);
    APInt hash;
    return signature && inputs && dpi::isWordSignature(signature) &&
           matchPattern(args[2], m_ConstantInt(&hash)) &&
           hash == dpi::getSignatureHash(signature, inputs.getUInt());
  }
  default:
    return false;
  }
}

// No rejected module is emitted. A fresh plan excludes the original body,
// also when it was a two-state or a checkpoint copy that failed the check.
LogicalResult rejectEvalBody(ModuleOp module, LLVM::LLVMFuncOp function,
                             Operation *where, StringRef reason) {
  if (!schedule::has<schedule::Field::EvalClosureRetryAllowed>(module))
    return where->emitError(reason);
  auto mark = UnitAttr::get(module.getContext());
  schedule::set<schedule::Field::EvalClosureRejected>(module, mark);
  schedule::set<schedule::Field::EvalClosureRejected>(function, mark);
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos native eval closure rejection: " << reason << '\n';
  native::reportFallback(module, {"checkpoint",
                                  "eval-closure-rejected",
                                  {},
                                  where->getLoc(),
                                  std::nullopt,
                                  reason.str()});
  return failure();
}

// Runtime calls admitted to a generated eval activation's call closure.
// A call needs an unconditional permission or a proof for its actual
// arguments, caller and calendar. Unproved calls reject the activation.
bool isEvalClosureRuntimeCall(LLVM::CallOp call, LLVM::LLVMFuncOp function,
                              ModuleOp module, const SymbolTable &symbols) {
  std::optional<StringRef> callee = call.getCallee();
  std::optional<NativeRuntimeEntry> entry =
      callee ? getNativeRuntimeEntry(*callee) : std::nullopt;
  if (!entry)
    return false;
  if (isEvalInline(*entry))
    return true;
  if (schedule::has<schedule::Field::EvalCheckpointOnly>(function) &&
      hasCheckpointABI(function) && isEvalCallbackCall(call, symbols))
    return true;
  bool runtimeCalendar =
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  bool genericQueue = schedule::has<schedule::Field::ForceGenericNBA>(module) &&
                      runtimeCalendar;
  auto arguments = call.getArgOperands();
  auto constant = [&](unsigned index) {
    return static_cast<bool>(
        arguments[index].getDefiningOp<LLVM::ConstantOp>());
  };
  // IEEE 1800-2023 4.5, 9.4.2: a root whose runtime observers are all
  // runtime-routed static fanout waits keeps the same bridge in any
  // calendar. Periodic handoff declines while such a wait is live and a
  // shared calendar drains it in every slot, so a delivered waiter always
  // runs in this time slot. The NBA barrier hands the same runtime-routed
  // waits to the runtime as node activations (4.5, 10.4.2).
  bool runtimeRouted =
      schedule::has<schedule::Field::EvalRuntimeRoutedPublication>(call);
  using Entry = NativeRuntimeEntry;
  switch (*entry) {
  case Entry::SchedulerPrioritySignalFlag:
    return runtimeCalendar &&
           schedule::has<schedule::Field::EvalAssertionObservers>(module) &&
           schedule::hasEvalRoles(function, schedule::EvalRole::Dispatch);
  case Entry::SchedulerPrepareEvalNba:
  case Entry::SchedulerPrepareEvalNbaLocal:
  case Entry::SchedulerPrepareEvalNbaLocalWrite:
  case Entry::SchedulerPrepareQuietEvalNba:
  case Entry::SchedulerDrainClockedActive:
  case Entry::SchedulerClockedNbaRegion:
  case Entry::SchedulerCompleteEvalNba:
    // Only the shared calendar dispatcher arbitrates regions, also after
    // the NBA transaction pass gives it a private pending frame (4.5).
    return runtimeCalendar &&
           schedule::hasEvalRoles(function, schedule::EvalRole::Dispatch) &&
           schedule::has<schedule::metadata::evalCallClosureRoot>(function);
  case Entry::StaticNbaSpecializationGuard:
  case Entry::StaticNbaSpecializationGuardWrite: {
    // A local NBA transaction re-imports only its certified roots at a
    // cut. The write guard belongs only to a writable VPI plan (38.34).
    auto roots = schedule::get<schedule::Field::EvalTransactionRoots>(module);
    APInt id;
    if (!runtimeCalendar || !roots || arguments.size() != 2 ||
        (*entry == Entry::StaticNbaSpecializationGuardWrite) !=
            schedule::has<schedule::Field::EvalWritableVpi>(module) ||
        !matchPattern(arguments[1], m_ConstantInt(&id)))
      return false;
    return llvm::any_of(roots, [&](Attribute row) {
      auto record = dyn_cast<DictionaryAttr>(row);
      auto root = record ? record.getAs<DenseI64ArrayAttr>("root")
                         : DenseI64ArrayAttr{};
      return root && root.size() == 8 && !record.get("pre_arming") &&
             root[1] == id.getSExtValue();
    });
  }
  case Entry::SchedulerFinish:
  case Entry::SchedulerFatal:
    // IEEE 1800-2023 20.2, 20.10: a direct $finish or $fatal only records the
    // request, and the activation returns right after it. Its owner's wrapper
    // may terminate, so the coordinator tests for termination after the
    // owner: no further owner runs, the slot's NBAs stay uncommitted, and the
    // runtime runs the final procedures (9.2.3).
    // A function that also returns values passes the status on after them, and
    // its caller checks it.
    return returnsRuntimeStatus(function) && !call->use_empty();
  case Entry::GcCurrentLane:
    // The owner has already replaced its own queries with acquisitions.
    // Only helpers reached under that acquisition can use a current lane.
    return schedule::has<schedule::Field::EvalLaneHeld>(call);
  case Entry::ImportCallWords:
    return native::has<native::ClosedExecutable>(module) &&
           schedule::has<schedule::Field::EvalInlineWordImport>(call);
  case Entry::StaticSpecializationGuard:
  case Entry::ObservedWriterGuardCached:
  case Entry::ObservedWriterGuard:
  case Entry::StaticSpecializationGuardRoots:
    // Only a coordinator guard may query a scoped write or observation route.
    return schedule::hasEvalRoles(function, schedule::EvalRole::WriteGuard);
  case Entry::DeferredEnqueue:
  case Entry::DeferredEnqueueForAssertion:
    // An epoch-armed deferred report (IEEE 1800-2023 12.4.2.1, 12.5.3.1,
    // 16.4.1) only queues its ticket, outside any runtime process; its flush
    // point is the compiler-maintained epoch (16.4.2). A pending generated
    // report makes the runtime take its region handoff before the Observed
    // region, where the report's evaluator runs.
    return schedule::has<schedule::Field::EvalDirectOutput>(call) &&
           returnsRuntimeStatus(function);
  case Entry::SchedulerGenericNbaPending:
  case Entry::SchedulerGenericNbaWords:
    // The generic queue captures the RHS and destination here. Its barrier
    // belongs to the shared runtime calendar, which applies updates in
    // enqueue order after Active/Inactive quiesce (1800-2023 4.5, 4.6(b),
    // 10.4.2).
    return genericQueue && arguments.size() == 2 && constant(1);
  case Entry::SchedulerNba:
  case Entry::SchedulerNbaIfChanged: {
    APInt delay;
    return genericQueue && arguments.size() == 9 &&
           matchPattern(arguments[6], m_ConstantInt(&delay)) && delay.isZero();
  }
  case Entry::SchedulerNbaScalar: {
    APInt width;
    return genericQueue && arguments.size() == 8 &&
           matchPattern(arguments[5], m_ConstantInt(&width)) &&
           width.getLimitedValue() != 0 && width.getLimitedValue() <= 64;
  }
  case Entry::SchedulerPackedSliceNba: {
    // IEEE 1800-2023 10.4.2, 11.5.1. Clipping the selected portion and
    // capturing both planes only appends an ordinary NBA. A static site,
    // delayed capture or clocking output has a different scheduling owner.
    APInt delay, site, clocking;
    return genericQueue && arguments.size() == 14 &&
           matchPattern(arguments[9], m_ConstantInt(&delay)) &&
           delay.isZero() &&
           matchPattern(arguments[10], m_ConstantInt(&site)) &&
           site.isAllOnes() &&
           matchPattern(arguments[11], m_ConstantInt(&clocking)) &&
           clocking.isAllOnes();
  }
  case Entry::SchedulerWideTransitionOwned:
  case Entry::SchedulerWideTransitionProjected:
    // LRM 4.6(a), 9.4.2: the hybrid calendar's bounded publication bridge
    // preserves the source actor identity and delivers waits without
    // executing actors or advancing time. Its actor/root are fixed by the
    // installed generated plan; scheduling stays outside this non-suspending
    // activation.
    return arguments.size() == 8 && constant(1) && constant(2) && constant(3) &&
           runtimeCalendar;
  case Entry::SchedulerStaticTransitionOwned:
  case Entry::SchedulerStaticTransitionProjected:
    return (runtimeCalendar && arguments.size() == 9 && constant(1) &&
            constant(2)) ||
           runtimeRouted;
  case Entry::SchedulerStaticTransition:
  case Entry::SchedulerActivateStaticNodes:
    return runtimeRouted;
  default:
    return false;
  }
}

/// IEEE 1800-2023 6.16: a generated eval activation runs string operators
/// inline, but the runtime enters no managed scope around generated eval
/// code. An eval body therefore enters the GC lane itself at its first use:
/// where its own code asks for the current lane (an allocation, a root range or
/// a polled collection) and before it calls a helper that does. It leaves the
/// lane on every return. Helpers keep asking for the current lane, which the
/// eval body entered; paths that never use it fold the release away.
LogicalResult materializeEvalGcLanes(ModuleOp module) {
  if (!::talos::schedule::has<::talos::schedule::Field::EvalGenerated>(module))
    return success();
  StringRef currentLane =
      getNativeRuntimeSymbol(NativeRuntimeEntry::GcCurrentLane);
  SymbolTable symbols(module);
  auto owner = [](LLVM::LLVMFuncOp function) {
    return schedule::hasEvalRoles(function, schedule::EvalRole::EvalBody) ||
           schedule::has<schedule::Field::EvalCheckpointOnly>(function);
  };
  // An indirect call needs the lane if any of its targets needs it.
  // The verifier rejects missing or malformed target sets.
  auto visitHelpers = [&](LLVM::CallOp call, auto visit) {
    auto follow = [&](StringRef name) {
      auto target = symbols.lookup<LLVM::LLVMFuncOp>(name);
      if (target && !target.isExternal() && !owner(target))
        visit(target);
    };
    if (auto name = call.getCallee())
      follow(*name);
    else if (auto allowed =
                 schedule::get<schedule::Field::EvalAllowedCallees>(call))
      for (Attribute attr : allowed)
        if (auto target = dyn_cast<FlatSymbolRefAttr>(attr))
          follow(target.getValue());
  };
  // Helpers, called from eval bodies, that use the current lane themselves
  // or through another helper: reachability over the call graph, stopping at
  // eval bodies, which enter the lane on their own.
  DenseSet<Operation *> laneHelpers;
  DenseMap<Operation *, SmallVector<LLVM::LLVMFuncOp>> helperCallers;
  SmallVector<LLVM::LLVMFuncOp> reached;
  for (auto function : module.getOps<LLVM::LLVMFuncOp>()) {
    if (function.isExternal() || owner(function))
      continue;
    function.walk([&](LLVM::CallOp call) {
      if (call.getCallee() == currentLane) {
        if (laneHelpers.insert(function).second)
          reached.push_back(function);
        return;
      }
      visitHelpers(call, [&](LLVM::LLVMFuncOp target) {
        helperCallers[target].push_back(function);
      });
    });
  }
  while (!reached.empty())
    for (LLVM::LLVMFuncOp caller : helperCallers.lookup(reached.pop_back_val()))
      if (laneHelpers.insert(caller).second)
        reached.push_back(caller);
  // A closure root outside an eval body that reaches a lane helper enters no
  // lane: leave the lane queries of every helper it reaches unmarked, so the
  // closure check rejects them. All others run under an eval body's lane.
  DenseSet<Operation *> unheld;
  for (auto function : module.getOps<LLVM::LLVMFuncOp>())
    if (laneHelpers.contains(function) &&
        ::talos::schedule::has<schedule::metadata::evalCallClosureRoot>(
            function) &&
        unheld.insert(function).second)
      reached.push_back(function);
  while (!reached.empty())
    reached.pop_back_val().walk([&](LLVM::CallOp call) {
      visitHelpers(call, [&](LLVM::LLVMFuncOp target) {
        if (laneHelpers.contains(target) && unheld.insert(target).second)
          reached.push_back(target);
      });
    });
  for (auto function : module.getOps<LLVM::LLVMFuncOp>())
    if (laneHelpers.contains(function) && !unheld.contains(function))
      function.walk([&](LLVM::CallOp call) {
        if (call.getCallee() == currentLane)
          ::talos::schedule::set<schedule::Field::EvalLaneHeld>(
              call, UnitAttr::get(module.getContext()));
      });

  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i8 = IntegerType::get(context, 8);
  for (auto function : module.getOps<LLVM::LLVMFuncOp>()) {
    if (function.isExternal() || !owner(function))
      continue;
    SmallVector<LLVM::CallOp> laneCalls, helperCalls;
    function.walk([&](LLVM::CallOp call) {
      if (call.getCallee() == currentLane) {
        laneCalls.push_back(call);
        return;
      }
      bool needsLane = false;
      visitHelpers(call, [&](LLVM::LLVMFuncOp target) {
        needsLane |= laneHelpers.contains(target);
      });
      if (needsLane)
        helperCalls.push_back(call);
    });
    if (laneCalls.empty() && helperCalls.empty())
      continue;
    Location location = function.getLoc();
    OpBuilder builder = OpBuilder::atBlockBegin(&function.getBody().front());
    Value one = detail::llvmConstant(builder, location, builder.getI64Type(), 1);
    Value laneSlot =
        LLVM::AllocaOp::create(builder, location, pointer, pointer, one, 8);
    Value enteredSlot =
        LLVM::AllocaOp::create(builder, location, pointer, i8, one, 1);
    LLVM::StoreOp::create(builder, location,
                          LLVM::ZeroOp::create(builder, location, pointer),
                          laneSlot, 8);
    LLVM::StoreOp::create(builder, location,
                          detail::llvmConstant(builder, location, i8, 0), enteredSlot,
                          1);
    LLVM::LLVMFuncOp acquire =
        declareNativeRuntime(module, NativeRuntimeEntry::GcEvalLaneAcquire);
    LLVM::LLVMFuncOp release =
        declareNativeRuntime(module, NativeRuntimeEntry::GcEvalLaneRelease);
    auto acquireLane = [&](OpBuilder &at, Location where, Value runtimeContext) {
      return LLVM::CallOp::create(at, where, acquire,
                                  ValueRange{runtimeContext, laneSlot,
                                             enteredSlot})
          .getResult();
    };
    for (LLVM::CallOp call : laneCalls) {
      OpBuilder at(call);
      call.getResult().replaceAllUsesWith(
          acquireLane(at, call.getLoc(), call.getArgOperands()[0]));
      call.erase();
    }
    for (LLVM::CallOp call : helperCalls) {
      OpBuilder at(call);
      Value runtimeContext = LLVM::LoadOp::create(
          at, call.getLoc(), pointer,
          LLVM::AddressOfOp::create(at, call.getLoc(), pointer,
                                    "__talos_current_context"),
          8);
      acquireLane(at, call.getLoc(), runtimeContext);
    }
    SmallVector<LLVM::ReturnOp> returns;
    function.walk([&](LLVM::ReturnOp ret) { returns.push_back(ret); });
    for (LLVM::ReturnOp ret : returns) {
      Block *body = ret->getBlock();
      Block *exit = body->splitBlock(ret);
      Block *leave = new Block;
      function.getBody().getBlocks().insert(exit->getIterator(), leave);
      OpBuilder at = OpBuilder::atBlockEnd(body);
      Value lane =
          LLVM::LoadOp::create(at, ret.getLoc(), pointer, laneSlot, 8);
      Value unused = LLVM::ICmpOp::create(
          at, ret.getLoc(), LLVM::ICmpPredicate::eq, lane,
          LLVM::ZeroOp::create(at, ret.getLoc(), pointer));
      LLVM::CondBrOp::create(at, ret.getLoc(), unused, exit, leave);
      at.setInsertionPointToStart(leave);
      LLVM::CallOp::create(
          at, ret.getLoc(), release,
          ValueRange{lane, LLVM::LoadOp::create(at, ret.getLoc(), i8,
                                                enteredSlot, 1)});
      LLVM::BrOp::create(at, ret.getLoc(), exit);
    }
  }
  return success();
}

// A closed set is the contract for an indirect function parameter. For
// pointers built locally, every address selected or forwarded by the CFG
// must also be present. An unknown pointer producer has no such proof.
static bool coversIndirectCallees(Value callee,
                                  ArrayRef<FlatSymbolRefAttr> targets) {
  SmallVector<Value> pending{callee};
  DenseSet<Value> seen;
  while (!pending.empty()) {
    Value value = pending.pop_back_val();
    if (!seen.insert(value).second)
      continue;
    if (auto address = value.getDefiningOp<LLVM::AddressOfOp>()) {
      if (!llvm::is_contained(targets, address.getGlobalNameAttr()))
        return false;
    } else if (auto select = value.getDefiningOp<LLVM::SelectOp>()) {
      pending.push_back(select.getTrueValue());
      pending.push_back(select.getFalseValue());
    } else if (auto arg = dyn_cast<BlockArgument>(value)) {
      Block *block = arg.getOwner();
      if (block->isEntryBlock())
        continue;
      for (auto it = block->pred_begin(); it != block->pred_end(); ++it) {
        auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
        if (!branch)
          return false;
        auto inputs = branch.getSuccessorOperands(it.getSuccessorIndex());
        unsigned index = arg.getArgNumber();
        if (index >= inputs.size() || inputs.isOperandProduced(index))
          return false;
        pending.push_back(inputs[index]);
      }
    } else {
      return false;
    }
  }
  return true;
}

LogicalResult verifyGeneratedEvalCallClosures(ModuleOp module) {
  if (!::talos::schedule::has<::talos::schedule::Field::EvalGenerated>(module))
    return success();
  // Build the index once for all edges in the generated call closure.
  SymbolTable symbols(module);
  bool writableEval = schedule::has<schedule::Field::EvalWritableVpi>(module);
  bool runtimeCalendar =
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  constexpr auto allowedCalleesAttr =
      ::talos::schedule::Field::EvalAllowedCallees;
  // Whether a call is admitted depends only on the call and its function;
  // only membership in the closure is global. Check every definition on its
  // own, concurrently, then follow the edges each check found from the
  // closure roots.
  struct CallSummary {
    // The first call the closure does not admit, and why.
    Operation *violation = nullptr;
    std::string message;
    // The defined and intrinsic callees of the calls before it.
    SmallVector<LLVM::LLVMFuncOp> callees;
  };
  SmallVector<LLVM::LLVMFuncOp> definitions;
  DenseMap<Operation *, unsigned> definitionIndex;
  SmallVector<LLVM::LLVMFuncOp> pending;
  for (LLVM::LLVMFuncOp function : module.getOps<LLVM::LLVMFuncOp>()) {
    if (function.isExternal())
      continue;
    definitionIndex.try_emplace(function, definitions.size());
    definitions.push_back(function);
    // A callback is entered by address from the runtime, so no call
    // from a dispatcher leads to it.
    if (schedule::has<schedule::metadata::evalCallClosureRoot>(function) ||
        schedule::has<schedule::Field::EvalCheckpointOnly>(function))
      pending.push_back(function);
  }
  SmallVector<CallSummary> summaries(definitions.size());
  auto summarize = [&](size_t index) {
    LLVM::LLVMFuncOp function = definitions[index];
    CallSummary &summary = summaries[index];
    auto reject = [&](Operation *call, const Twine &message) {
      summary.violation = call;
      summary.message = message.str();
      return WalkResult::interrupt();
    };
    bool callback =
        schedule::has<schedule::Field::EvalCheckpointOnly>(function);
    if (callback &&
        schedule::has<schedule::metadata::evalCallClosureRoot>(function)) {
      reject(function, "generated eval root cannot be a cold callback");
      return;
    }
    if (callback && !hasCheckpointABI(function)) {
      reject(function, "checkpoint callback body must have type i32 (ptr)");
      return;
    }
    function.walk([&](Operation *operation) {
      if (isa<LLVM::InvokeOp>(operation))
        return reject(operation, "generated eval closure contains an invoke");
      auto call = dyn_cast<LLVM::CallOp>(operation);
      if (!call)
        return WalkResult::advance();
      SmallVector<FlatSymbolRefAttr> targets;
      if (std::optional<StringRef> callee = call.getCallee()) {
        // Owner code may sit in a coordinator segment function.
        if (writableEval &&
            schedule::hasEvalRoles(function, schedule::EvalRole::Dispatch) &&
            (*callee == getNativeRuntimeSymbol(
                            NativeRuntimeEntry::SchedulerExecuteAotActor) ||
             *callee == getNativeRuntimeSymbol(
                            NativeRuntimeEntry::SchedulerExecuteReadGuardedActor)) &&
            call.getArgOperands().size() == 2 &&
            call.getArgOperands()[1].getDefiningOp<LLVM::ConstantOp>())
          return WalkResult::advance();
        // The runtime NBA barrier is a separate executor (4.5, 10.4.2).
        // Its private implementations take a periodic grant or pending
        // frame as an additional argument.
        if (runtimeCalendar &&
            schedule::hasEvalRoles(function, schedule::EvalRole::Dispatch) &&
            schedule::has<schedule::metadata::evalCallClosureRoot>(function)) {
          StringRef name = *callee;
          if (name.consume_front("__talos_aot_runtime_nba_commit_v1")) {
            unsigned arity = 4;
            arity += name.consume_front(".__talos_periodic");
            arity += name.consume_front(".__talos_pending");
            auto barrier = symbols.lookup<LLVM::LLVMFuncOp>(*callee);
            if (name.empty() && call.getArgOperands().size() == arity &&
                barrier && !barrier.isExternal())
              return WalkResult::advance();
          }
        }
        if (isNativeRuntimeSymbol(*callee)) {
          if (isEvalClosureRuntimeCall(call, function, module, symbols))
            return WalkResult::advance();
          return reject(call, "generated eval hot closure calls runtime "
                              "symbol " +
                                  *callee + " in " + function.getSymName());
        }
        // Starting an epoch-armed report's evaluator only queues that
        // Observed-region process (IEEE 1800-2023 16.4.1); its spawn helper
        // is not part of the activation's call closure.
        if (schedule::has<schedule::Field::EvalDirectOutput>(call) ||
            (callback && (sim::has<sim::metadata::PostponedDisplay>(call) ||
                          llvm::any_of(call.getArgOperands(), [](Value value) {
                            auto ticket = value.getDefiningOp<LLVM::CallOp>();
                            return ticket &&
                                   detail::hasNativeRuntimeEffect(
                                       ticket, native_runtime::ReportsStatus);
                          })))) {
          auto target = symbols.lookup<LLVM::LLVMFuncOp>(*callee);
          if (target &&
              schedule::hasEvalRoles(target, schedule::EvalRole::SpawnHelper))
            return WalkResult::advance();
        }
        targets.push_back(call.getCalleeAttr());
      } else if (auto allowed =
                     ::talos::schedule::get<allowedCalleesAttr>(call)) {
        if (allowed.empty())
          return reject(call, "generated eval indirect call has no targets");
        for (Attribute attribute : allowed) {
          auto target = dyn_cast<FlatSymbolRefAttr>(attribute);
          if (!target)
            return reject(call, "generated eval indirect call has malformed "
                                "allowed-callee metadata");
          targets.push_back(target);
        }
        if (!coversIndirectCallees(call.getCalleeOperands().front(), targets))
          return reject(call, "generated eval indirect call target set does "
                              "not cover its operand");
      } else {
        return reject(call,
                      "generated eval indirect call has no closed target set "
                      "in " +
                          function.getSymName());
      }
      for (FlatSymbolRefAttr target : targets) {
        if (isNativeRuntimeSymbol(target.getValue()))
          return reject(call, "generated eval indirect route targets runtime "
                              "symbol " +
                                  target.getValue());
        LLVM::LLVMFuncOp callee =
            symbols.lookup<LLVM::LLVMFuncOp>(target.getAttr());
        if (!callee) {
          if (!target.getValue().starts_with("llvm."))
            return reject(call, "generated eval hot closure calls unresolved "
                                "external symbol " +
                                    target.getValue());
          continue;
        }
        if (schedule::has<schedule::Field::EvalCheckpointOnly>(callee))
          return reject(call, "generated eval closure enters a cold callback");
        if (callee.isExternal() && !callee.getSymName().starts_with("llvm."))
          return reject(call,
                        "generated eval hot closure calls external symbol " +
                            callee.getSymName());
        if (!callee.isExternal())
          summary.callees.push_back(callee);
      }
      return WalkResult::advance();
    });
  };
  parallelFor(module.getContext(), 0, definitions.size(), summarize);
  // Report the first violation of every function in the closure, not only
  // of the first one.
  SmallVector<LLVM::LLVMFuncOp> rejected;
  llvm::SmallPtrSet<Operation *, 32> visited;
  while (!pending.empty()) {
    LLVM::LLVMFuncOp function = pending.pop_back_val();
    if (!visited.insert(function.getOperation()).second)
      continue;
    auto index = definitionIndex.find(function);
    if (index == definitionIndex.end())
      continue;
    const CallSummary &summary = summaries[index->second];
    if (summary.violation) {
      rejected.push_back(function);
      (void)rejectEvalBody(module, function, summary.violation,
                           summary.message);
    }
    llvm::append_range(pending, summary.callees);
  }
  if (rejected.empty())
    return success();
  if (!schedule::has<schedule::Field::EvalClosureRetryAllowed>(module))
    return failure();

  // A private helper may have no symbol on a fresh plan. Walk back to
  // every activation that calls it. Copies identify their source by
  // symbol, never by stripping a suffix from a generated name.
  DenseMap<Operation *, SmallVector<LLVM::LLVMFuncOp>> callers;
  for (Operation *op : visited)
    for (auto callee : summaries[definitionIndex.lookup(op)].callees)
      callers[callee].push_back(cast<LLVM::LLVMFuncOp>(op));
  auto mark = UnitAttr::get(module.getContext());
  while (!rejected.empty()) {
    auto function = rejected.pop_back_val();
    if (!visited.erase(function))
      continue;
    if (auto source =
            schedule::get<schedule::Field::EvalFourStateSource>(function))
      if (auto body = symbols.lookup<LLVM::LLVMFuncOp>(source.getAttr()))
        schedule::set<schedule::Field::EvalClosureRejected>(body, mark);
    if (schedule::hasEvalRoles(function, schedule::EvalRole::EvalBody))
      schedule::set<schedule::Field::EvalClosureRejected>(function, mark);
    llvm::append_range(rejected, callers.lookup(function));
  }
  return failure();
}

/// The (actor, continuation) pairs whose wait schedules the resumption into
/// the Inactive region (IEEE 1800-2023 4.4.2.3).
DenseSet<std::pair<Operation *, uint32_t>>
collectInactiveResumptions(ModuleOp module) {
  DenseSet<std::pair<Operation *, uint32_t>> resumptions;
  module.walk([&](Operation *operation) {
    auto site =
        operation->getAttrOfType<schedule::ContinuationSiteAttr>("site");
    auto region =
        operation->getAttrOfType<sim::EventRegionAttr>("resume_region");
    if (site && region && region.getValue() == sim::EventRegion::Inactive &&
        sim::isSuspensionOp(operation))
      if (auto actor = operation->getParentOfType<sim::SimFuncOp>())
        resumptions.insert({actor.getOperation(), site.getId()});
  });
  return resumptions;
}

/// See NativePipelineAnalysis::continuationFragments. A function without
/// fragments has no entry: its body stays with the runtime.
detail::ContinuationFragments collectContinuationFragments(ModuleOp module) {
  detail::ContinuationFragments result;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
    if (!graph)
      return;
    SymbolTable symbols(design);
    analysis::ComputeGraphBlockIndex graphBlocks;
    DenseMap<Block *, uint32_t> fragments;
    for (Attribute node : graph.getNodes())
      if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node))
        if (auto function = symbols.lookup<sim::SimFuncOp>(
                fragment.getFunction().getValue()))
          if (Block *block = graphBlocks.lookup(function, fragment.getBlock()))
            fragments.try_emplace(block, fragment.getId());
    for (auto [wait, id] : fragments) {
      Operation *suspension = wait->getTerminator();
      if (!isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
               sim::SimSuspendAnyOp, sim::SimSuspendObserveOp,
               schedule::NativeSuspendChangeOp, schedule::NativeSuspendEdgeOp,
               schedule::NativeSuspendAnyOp, schedule::NativeSuspendObserveOp>(
              suspension))
        continue;
      auto site =
          suspension->getAttrOfType<schedule::ContinuationSiteAttr>("site");
      if (!site)
        continue;
      auto function = cast<sim::SimFuncOp>(wait->getParentOp());
      SmallVector<uint32_t> &members =
          result[{function.getSymNameAttr(), site.getId()}];
      members.push_back(id);
      SmallVector<Block *> pending(wait->getSuccessors());
      DenseSet<Block *> visited{wait};
      while (!pending.empty()) {
        Block *block = pending.pop_back_val();
        if (!visited.insert(block).second)
          continue;
        if (auto found = fragments.find(block); found != fragments.end())
          members.push_back(found->second);
        if (!sim::isSuspensionOp(block->getTerminator()))
          llvm::append_range(pending, block->getSuccessors());
      }
    }
  });
  // Several suspensions of a function may share one continuation.
  for (auto &[continuation, members] : result) {
    llvm::sort(members);
    members.erase(std::unique(members.begin(), members.end()), members.end());
  }
  return result;
}

FailureOr<SmallVector<NativeDirectFragment>> materializeDirectFragments(
    ModuleOp module, sim::SimDesignOp design,
    const DenseMap<uint64_t, uint32_t> &actorSlotsByCodeUnit,
    const llvm::MapVector<
        Operation *, std::unique_ptr<SimulationProcessFrameAnalysis>> &analyses,
    const DenseMap<Operation *, SmallVector<uint32_t>> &bytecodeContinuations,
    const DenseSet<uint64_t> &generatedRegionCodeUnits,
    const DenseSet<std::pair<uint64_t, uint32_t>>
        &runtimeCheckpointContinuations,
    const detail::ContinuationFragments &continuationFragments,
    SmallVectorImpl<detail::DeferredDirectFragmentWrapper> &deferredWrappers,
    bool enabled) {
  SmallVector<NativeDirectFragment> result;
  DenseSet<std::pair<Operation *, uint32_t>> inactiveResumptions =
      collectInactiveResumptions(module);
  struct PendingEvalWrapper {
    sim::SimFuncOp body;
    sim::SimFuncOp twoStateBody;
    sim::SimFuncOp actor;
    std::string wrapper;
    std::string twoStateWrapper;
    uint32_t actorSlot;
    uint32_t continuation;
    const SimulationProcessFrameAnalysis *analysis;
    std::optional<bool> initialActivation;
    SmallVector<uint32_t> fragmentIDs;
    bool runtimeCheckpoint = false;
    sim::SimFuncOp idleCandidate = {};
  };
  SmallVector<PendingEvalWrapper> pendingEvalWrappers;
  // The peer actor slots of each actor with Active handoffs.
  DenseMap<Operation *, SmallVector<uint32_t>> handoffPeerSlots;
  SmallVector<Attribute> checkpointRoutes;
  if (!enabled || !design)
    return result;
  // Keep new direct bodies in this index so later name checks and closure
  // lookups see them without rescanning the design for every call.
  SymbolTable designSymbols(design);
  MLIRContext *context = module.getContext();
  auto isGeneratedRegionActor = [&](sim::SimFuncOp actor) {
    IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
    return codeUnit && generatedRegionCodeUnits.contains(codeUnit.getUInt());
  };
  auto actorSlotFor = [&](sim::SimFuncOp actor) -> std::optional<uint32_t> {
    IntegerAttr codeUnit = actor ? actor.getCodeUnitIdAttr() : IntegerAttr{};
    if (!codeUnit)
      return std::nullopt;
    auto found = actorSlotsByCodeUnit.find(codeUnit.getUInt());
    if (found == actorSlotsByCodeUnit.end())
      return std::nullopt;
    return found->second;
  };
  // Compute-graph rebuilding may renumber suspension sites after eval bodies
  // have been outlined. Resolve copied source identities through their stable
  // code unit and the final per-actor process analysis. Continuation IDs are
  // actor-scoped and must never be used as a design-wide identity.
  struct PhysicalActorIdentity {
    uint32_t slot = UINT32_MAX;
    SmallVector<uint32_t> continuations;
  };
  struct AnalyzedActorIdentity {
    Operation *operation = nullptr;
    const SimulationProcessFrameAnalysis *analysis = nullptr;
  };
  DenseMap<uint64_t, PhysicalActorIdentity> physicalActors;
  DenseMap<uint64_t, AnalyzedActorIdentity> analyzedActors;
  for (const auto &entry : analyses) {
    auto function = dyn_cast<sim::SimFuncOp>(entry.first);
    IntegerAttr codeUnit =
        function ? function.getCodeUnitIdAttr() : IntegerAttr{};
    if (!codeUnit)
      continue;
    auto [analyzedActor, analyzedInserted] = analyzedActors.try_emplace(
        codeUnit.getUInt(),
        AnalyzedActorIdentity{entry.first, entry.second.get()});
    if (!analyzedInserted && analyzedActor->second.operation != entry.first)
      return function.emitOpError("has a duplicate analyzed code-unit ID");
    std::optional<uint32_t> actorSlot = actorSlotFor(function);
    if (!actorSlot)
      continue;
    PhysicalActorIdentity identity;
    identity.slot = *actorSlot;
    for (const ProcessSuspension &suspension : entry.second->getSuspensions())
      identity.continuations.push_back(suspension.continuationID);
    llvm::sort(identity.continuations);
    identity.continuations.erase(std::unique(identity.continuations.begin(),
                                             identity.continuations.end()),
                                 identity.continuations.end());
    auto [owner, inserted] =
        physicalActors.try_emplace(codeUnit.getUInt(), std::move(identity));
    if (!inserted && owner->second.slot != *actorSlot)
      return function.emitOpError("has a duplicate physical code-unit ID");
  }
  auto fragmentsFrom = [&](sim::SimFuncOp actor, uint32_t continuation) {
    return continuationFragments.lookup({actor.getSymNameAttr(), continuation});
  };
  SmallVector<sim::SimFuncOp> currentActors;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      design, [&](sim::SimFuncOp actor) {
        if (actorSlotFor(actor))
          currentActors.push_back(actor);
      });
  DenseSet<uint64_t> runtimeCheckpointCodeUnits;
  for (const auto &entry : runtimeCheckpointContinuations)
    runtimeCheckpointCodeUnits.insert(entry.first);
  // Scope of each declared code unit and the next free ID, built on the
  // first direct body and kept current as bodies declare their own units.
  std::optional<DenseMap<uint64_t, uint64_t>> codeUnitScopes;
  uint64_t nextCodeUnit = 1;
  for (sim::SimFuncOp actor : currentActors) {
    // IEEE 1800-2023 4.5: this evaluator drains Active work. Reactive
    // activations must retain their runtime identity and region arbitration
    // through the entire Reactive/Re-Inactive/Re-NBA iteration, including
    // program completion (24.7), rather than joining this Active closure.
    if (actor.getHomeRegion() == sim::EventRegion::Reactive)
      continue;
    std::optional<uint32_t> actorSlot = actorSlotFor(actor);
    IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
    auto analyzed = codeUnit ? analyzedActors.find(codeUnit.getUInt())
                             : analyzedActors.end();
    bool hasRuntimeCheckpointActivation =
        codeUnit && runtimeCheckpointCodeUnits.contains(codeUnit.getUInt());
    if (!actorSlot || analyzed == analyzedActors.end() ||
        (!isGeneratedRegionActor(actor) &&
         !::talos::schedule::has<::talos::schedule::Field::EvalBody>(actor) &&
         !hasRuntimeCheckpointActivation))
      continue;
    const SimulationProcessFrameAnalysis &frameAnalysis =
        *analyzed->second.analysis;
    if (auto evalBodyRef =
            ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor)) {
      sim::SimFuncOp evalBody =
          designSymbols.lookup<sim::SimFuncOp>(evalBodyRef.getValue());
      if (!evalBody)
        return actor.emitOpError("references a missing eval body");
      auto continuation =
          ::talos::schedule::get<::talos::schedule::Field::EvalContinuation>(
              evalBody);
      uint32_t continuationID = 0;
      ArrayRef<ProcessSuspension> suspensions = frameAnalysis.getSuspensions();
      bool handoffActor =
          schedule::has<schedule::Field::EvalHandoffBodies>(actor);
      // The body resumes at the actor's one event wait. Every other
      // suspension is a handoff, continued by its own eval body at the
      // handoff's current site.
      SmallVector<uint32_t> eventWaitSites;
      SmallVector<std::pair<uint32_t, FlatSymbolRefAttr>> handoffSites;
      if (handoffActor)
        actor.walk([&](Operation *operation) {
          schedule::ContinuationSiteAttr site;
          if (auto delay = dyn_cast<schedule::NativeSuspendDelayOp>(operation)) {
            auto body = schedule::get<schedule::Field::EvalHandoffBody>(delay);
            if (!body || !delay.getSiteAttr())
              return;
            handoffSites.emplace_back(delay.getSiteAttr().getId(), body);
            ArrayAttr order =
                schedule::get<schedule::Field::ActivePreemptionAfter>(delay);
            if (!order)
              order =
                  schedule::get<schedule::Field::ActivePreemptionRuns>(delay);
            if (!order)
              return;
            SmallVector<uint32_t> &peers = handoffPeerSlots[actor];
            for (Attribute raw : order) {
              auto name = dyn_cast<FlatSymbolRefAttr>(raw);
              auto peer = name ? designSymbols.lookup<sim::SimFuncOp>(
                                     name.getValue())
                               : sim::SimFuncOp{};
              std::optional<uint32_t> slot =
                  peer ? actorSlotFor(peer) : std::nullopt;
              // A peer without an AOT actor slot has no generated owner. The
              // native pipeline already fell back to the generic scheduler
              // then (specializeEval); planning checks it again.
              uint32_t value = slot ? *slot : UINT32_MAX;
              if (value != *actorSlot && !llvm::is_contained(peers, value))
                peers.push_back(value);
            }
            return;
          }
          if (auto suspend = dyn_cast<schedule::NativeSuspendChangeOp>(operation))
            site = suspend.getSiteAttr();
          else if (auto suspend =
                       dyn_cast<schedule::NativeSuspendEdgeOp>(operation))
            site = suspend.getSiteAttr();
          else if (auto suspend =
                       dyn_cast<schedule::NativeSuspendAnyOp>(operation))
            site = suspend.getSiteAttr();
          else if (auto suspend =
                       dyn_cast<schedule::NativeSuspendObserveOp>(operation))
            site = suspend.getSiteAttr();
          if (site)
            eventWaitSites.push_back(site.getId());
        });
      if (handoffActor) {
        if (eventWaitSites.size() == 1)
          continuationID = eventWaitSites.front();
      } else if (suspensions.size() == 1)
        continuationID = suspensions.front().continuationID;
      else if (continuation && continuation.getInt() > 0 &&
               static_cast<uint64_t>(continuation.getInt()) <= UINT32_MAX &&
               llvm::any_of(suspensions, [&](const ProcessSuspension &site) {
                 return site.continuationID == continuation.getUInt();
               }))
        continuationID = static_cast<uint32_t>(continuation.getUInt());
      if (continuationID == 0)
        continue;
      auto bytecode = bytecodeContinuations.find(analyzed->second.operation);
      bool mandatoryCheckpoint =
          codeUnit && runtimeCheckpointContinuations.contains(
                          {codeUnit.getUInt(), continuationID});
      bool runtimeCheckpoint = mandatoryCheckpoint;
      runtimeCheckpoint |=
          ::talos::schedule::has<::talos::schedule::Field::EvalCheckpointOnly>(
              evalBody);
      // IEEE 1800-2023 4.6(b), 10.4.2 require observable NBA updates to
      // retain their enqueue order. Keep this activation on the runtime
      // queue through a checkpoint; unrelated generated executors can still
      // own the rest of the eval plan.
      runtimeCheckpoint |=
          ::talos::schedule::has<evalRuntimeNBARequiredAttr>(evalBody);
      if (runtimeCheckpoint ||
          (bytecode != bytecodeContinuations.end() &&
           llvm::is_contained(bytecode->second, continuationID))) {
        if (runtimeCheckpoint) {
          SmallString<96> wrapperName;
          (Twine("__talos_direct_fragment_") + Twine(*actorSlot) + "_" +
           Twine(continuationID) + ".__talos_execute")
              .toVector(wrapperName);
          SmallVector<uint32_t> coverage = fragmentsFrom(actor, continuationID);
          pendingEvalWrappers.push_back({actor,
                                         {},
                                         actor,
                                         wrapperName.str().str(),
                                         {},
                                         *actorSlot,
                                         continuationID,
                                         &frameAnalysis,
                                         /*initialActivation=*/false,
                                         std::move(coverage),
                                         /*runtimeCheckpoint=*/true});
          // A runtime-observed writer must publish at its certified boundary.
          // Only a standalone activation of this same stateless edge wait can
          // return early to the generated evaluator.
          auto owners =
              schedule::get<schedule::Field::EvalSourceOwners>(evalBody);
          auto owner = owners && owners.size() == 1
                           ? dyn_cast<schedule::SourceOwnerAttr>(owners[0])
                           : schedule::SourceOwnerAttr{};
          if (!mandatoryCheckpoint && suspensions.size() == 1 && owner &&
              owner.getCodeUnit() == codeUnit &&
              owner.getContinuation().getUInt() == continuationID &&
              (actor.getEntryKind() == sim::EntryKind::Always ||
               actor.getEntryKind() == sim::EntryKind::AlwaysFF) &&
              schedule::has<schedule::Field::EvalRawCaptures>(evalBody) &&
              schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
              native::has<native::ClosedExecutable>(module) &&
              design.getComputeGraphAttr().getVpi() ==
                  schedule::ComputeVPIMode::Off) {
            actor.walk([&](schedule::NativeSuspendEdgeOp edge) {
              if (edge.getSiteAttr() &&
                  edge.getSiteAttr().getId() == continuationID &&
                  edge->getSuccessor(0)->getNumArguments() == 0 &&
                  schedule::has<schedule::Field::RepeatingAlwaysWait>(edge))
                pendingEvalWrappers.back().idleCandidate = evalBody;
            });
          }
        }
        continue;
      }
      // Keep derived MLIR metadata coherent for the two-state/checkpoint
      // variants cloned from this body later in the conversion.
      ::talos::schedule::set<::talos::schedule::Field::EvalContinuation>(
          evalBody,
          IntegerAttr::get(IntegerType::get(context, 32), continuationID));
      // A direct body has no coroutine frame arguments.  Continuations with
      // live block arguments (for example `repeat (N) @(posedge clk)`) must
      // remain runtime-owned until that finite control state is exhausted.
      // Treating a cloned body as their owner drops the loop-carried value and
      // can let run_until bypass reset/stimulus continuations entirely.
      bool continuationHasArguments = false;
      actor.walk([&](Operation *operation) {
        schedule::ContinuationSiteAttr site;
        if (auto suspend = dyn_cast<schedule::NativeSuspendChangeOp>(operation))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendEdgeOp>(operation))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendAnyOp>(operation))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendObserveOp>(operation))
          site = suspend.getSiteAttr();
        if (site && site.getId() == continuationID &&
            operation->getNumSuccessors() == 1)
          continuationHasArguments |=
              operation->getSuccessor(0)->getNumArguments() != 0;
      });
      // Only a producer-certified generated region or scratch reset proof
      // may reconstruct actor-side
      // continuation arguments from canonical state on every activation.
      // Ordinary or externally authored regions require their coroutine frame
      // to preserve such loop-carried values and cannot be claimed here.
      if (continuationHasArguments && !isGeneratedRegionActor(actor) &&
          !schedule::has<schedule::Field::EvalReconstructsContinuation>(
              evalBody))
        continue;
      SmallString<96> wrapperName;
      (Twine("__talos_direct_fragment_") + Twine(*actorSlot) + "_" +
       Twine(continuationID))
          .toVector(wrapperName);
      std::string wrapper = (Twine(wrapperName) + ".__talos_execute").str();
      sim::SimFuncOp twoStateBody;
      std::string twoStateWrapper;
      if (auto variant =
              ::talos::schedule::get<schedule::metadata::evalTwoStateVariant>(
                  evalBody)) {
        twoStateBody = designSymbols.lookup<sim::SimFuncOp>(variant.getValue());
        if (!twoStateBody)
          return evalBody.emitOpError("references a missing two-state body");
        twoStateWrapper = wrapper + ".two_state";
      }
      SmallVector<uint32_t> coverage = fragmentsFrom(actor, continuationID);
      pendingEvalWrappers.push_back(
          {evalBody, twoStateBody, actor, std::move(wrapper),
           std::move(twoStateWrapper), *actorSlot, continuationID,
           &frameAnalysis,
           /*initialActivation=*/false, std::move(coverage)});
      // Each handoff continuation is an eval owner of the same actor, at the
      // handoff's current site (MaterializeComputeFusion,
      // materializeHandoffEvalBodies).
      if (handoffActor) {
        llvm::SmallDenseSet<uint32_t, 4> continued;
        for (auto [siteID, bodyRef] : handoffSites) {
          if (!continued.insert(siteID).second)
            continue;
          sim::SimFuncOp body =
              designSymbols.lookup<sim::SimFuncOp>(bodyRef.getValue());
          if (!body)
            return actor.emitOpError("references a missing handoff body");
          ::talos::schedule::set<::talos::schedule::Field::EvalContinuation>(
              body, IntegerAttr::get(IntegerType::get(context, 32), siteID));
          std::string bodyWrapper =
              (Twine("__talos_direct_fragment_") + Twine(*actorSlot) + "_" +
               Twine(siteID) + ".__talos_execute")
                  .str();
          sim::SimFuncOp bodyTwoState;
          std::string bodyTwoStateWrapper;
          if (auto variant = ::talos::schedule::get<
                  schedule::metadata::evalTwoStateVariant>(body)) {
            bodyTwoState =
                designSymbols.lookup<sim::SimFuncOp>(variant.getValue());
            if (!bodyTwoState)
              return body.emitOpError("references a missing two-state body");
            bodyTwoStateWrapper = bodyWrapper + ".two_state";
          }
          SmallVector<uint32_t> bodyCoverage = fragmentsFrom(actor, siteID);
          pendingEvalWrappers.push_back(
              {body, bodyTwoState, actor, std::move(bodyWrapper),
               std::move(bodyTwoStateWrapper), *actorSlot, siteID,
               &frameAnalysis,
               /*initialActivation=*/false, std::move(bodyCoverage)});
        }
      }
      continue;
    }
    struct CurrentDirectWait {
      Operation *operation;
      Block *continuation;
      uint32_t continuationID;
    };
    bool generatedRegionBody = isGeneratedRegionActor(actor);
    SmallVector<CurrentDirectWait> directWaits;
    bool directWaitsSupported = true;
    actor.walk([&](Operation *operation) {
      if (!isa<schedule::NativeSuspendChangeOp, schedule::NativeSuspendEdgeOp,
               schedule::NativeSuspendAnyOp, schedule::NativeSuspendObserveOp>(
              operation))
        return;
      schedule::ContinuationSiteAttr site;
      if (auto suspend = dyn_cast<schedule::NativeSuspendChangeOp>(operation))
        site = suspend.getSiteAttr();
      else if (auto suspend =
                   dyn_cast<schedule::NativeSuspendEdgeOp>(operation))
        site = suspend.getSiteAttr();
      else if (auto suspend = dyn_cast<schedule::NativeSuspendAnyOp>(operation))
        site = suspend.getSiteAttr();
      else
        site = cast<schedule::NativeSuspendObserveOp>(operation).getSiteAttr();
      if (!site || site.getId() == 0 || operation->getNumSuccessors() != 1 ||
          (!generatedRegionBody &&
           operation->getSuccessor(0)->getNumArguments() != 0)) {
        directWaitsSupported = false;
        return;
      }
      directWaits.push_back(
          {operation, operation->getSuccessor(0), site.getId()});
    });
    if (!directWaitsSupported || directWaits.size() != 1)
      continue;
    for (const CurrentDirectWait &suspension : directWaits) {
      auto bytecode = bytecodeContinuations.find(analyzed->second.operation);
      bool runtimeCheckpoint =
          codeUnit && runtimeCheckpointContinuations.contains(
                          {codeUnit.getUInt(), suspension.continuationID});
      bool bytecodeContinuation =
          bytecode != bytecodeContinuations.end() &&
          llvm::is_contained(bytecode->second, suspension.continuationID);
      if (bytecodeContinuation && !runtimeCheckpoint)
        continue;

      if (runtimeCheckpoint) {
        SmallString<96> wrapperName;
        (Twine("__talos_direct_fragment_") + Twine(*actorSlot) + "_" +
         Twine(suspension.continuationID) + ".__talos_execute")
            .toVector(wrapperName);
        SmallVector<uint32_t> coverage =
            fragmentsFrom(actor, suspension.continuationID);
        pendingEvalWrappers.push_back({actor,
                                       {},
                                       actor,
                                       wrapperName.str().str(),
                                       {},
                                       *actorSlot,
                                       suspension.continuationID,
                                       &frameAnalysis,
                                       /*initialActivation=*/false,
                                       std::move(coverage),
                                       /*runtimeCheckpoint=*/true});
        continue;
      }

      // A generated region kernel's entry path evaluates the complete local
      // region before reaching suspend.any.  Clone that path as the direct
      // Tier-2 activation; other processes start at their ordinary resume
      // continuation.
      Block *start = generatedRegionBody ? &actor.getBody().front()
                                         : suspension.continuation;
      auto isTerminalWait = [&](Block *block) {
        Operation *terminator = block->getTerminator();
        schedule::ContinuationSiteAttr site;
        if (auto suspend =
                dyn_cast<schedule::NativeSuspendChangeOp>(terminator))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendEdgeOp>(terminator))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendAnyOp>(terminator))
          site = suspend.getSiteAttr();
        else if (auto suspend =
                     dyn_cast<schedule::NativeSuspendObserveOp>(terminator))
          site = suspend.getSiteAttr();
        return site && site.getId() == suspension.continuationID;
      };
      SmallVector<Block *> blocks;
      SmallVector<Block *> pending{start};
      DenseSet<Block *> seen;
      bool supported = true;
      while (!pending.empty() && supported) {
        Block *block = pending.pop_back_val();
        if (!seen.insert(block).second)
          continue;
        if ((!generatedRegionBody && block == &actor.getBody().front()) ||
            block->getParent() != &actor.getBody()) {
          supported = false;
          break;
        }
        bool terminalWait = isTerminalWait(block);
        for (Operation &operation : *block) {
          if ((sim::isSuspensionOp(&operation) && !terminalWait) ||
              isa<sim::SimReturnOp>(operation) ||
              analysis::mayRunForeignDesignCode(&operation)) {
            supported = false;
            break;
          }
          if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation))
            if (nba.getDelay() ||
                (nba.getSiteAttr() && nba.getSiteAttr().getTiming())) {
              supported = false;
              break;
            }
        }
        if (!supported)
          break;
        blocks.push_back(block);
        if (terminalWait)
          continue;
        Operation *terminator = block->getTerminator();
        if (!isa<cf::BranchOp, cf::CondBranchOp>(terminator)) {
          supported = false;
          break;
        }
        for (Block *successor : terminator->getSuccessors()) {
          pending.push_back(successor);
        }
      }
      // A direct fragment owns the complete acyclic activation CFG for its
      // physical continuation. Applying a local code-size cap here would
      // split one semantic owner between the generated coordinator and the
      // fine actor dispatcher, invalidating exclusive ownership.
      if (!supported || blocks.empty())
        continue;

      DenseSet<Block *> blockSet(blocks.begin(), blocks.end());
      for (Block *block : blocks)
        for (Operation &operation : *block)
          for (Value operand : operation.getOperands()) {
            Block *definition = operand.getParentBlock();
            bool entryArgument = isa<BlockArgument>(operand) &&
                                 definition == &actor.getBody().front();
            if (!entryArgument && !blockSet.contains(definition)) {
              supported = false;
              break;
            }
          }
      if (!supported)
        continue;

      SmallString<96> bodyName;
      (Twine("__talos_direct_fragment_") + Twine(*actorSlot) + "_" +
       Twine(suspension.continuationID))
          .toVector(bodyName);
      unsigned collision = 0;
      bodyName = SymbolTable::generateSymbolName<96>(
          bodyName,
          [&](StringRef name) { return designSymbols.lookup(name) != nullptr; },
          collision);
      SmallVector<DictionaryAttr> argumentAttrs;
      for (BlockArgument argument : actor.getBody().front().getArguments())
        argumentAttrs.push_back(actor.getArgAttrDict(argument.getArgNumber()));
      OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
      sim::SimFuncOp body = sim::SimFuncOp::create(
          builder, actor.getLoc(), bodyName,
          FunctionType::get(context, actor.getFunctionType().getInputs(),
                            TypeRange{}),
          sim::EntryKind::Function, ArrayRef<NamedAttribute>{}, argumentAttrs);
      if (!codeUnitScopes) {
        codeUnitScopes.emplace();
        for (auto declaration : design.getOps<sim::SimCodeUnitDeclOp>()) {
          nextCodeUnit = std::max(nextCodeUnit, declaration.getId() + 1);
          (*codeUnitScopes)[declaration.getId()] = declaration.getScopeId();
        }
      }
      uint64_t scope = 0;
      if (actor.getCodeUnitId())
        scope = codeUnitScopes->lookup(*actor.getCodeUnitId());
      body.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextCodeUnit));
      sim::SimCodeUnitDeclOp::create(
          builder, actor.getLoc(), nextCodeUnit, scope,
          sim::EntryKind::Function, builder.getStringAttr(bodyName),
          builder.getStringAttr("native direct fragment"),
          builder.getUnitAttr());
      (*codeUnitScopes)[nextCodeUnit] = scope;
      ++nextCodeUnit;
      designSymbols.insert(body);
      body.setHomeRegion(actor.getHomeRegion());
      if (schedule::has<schedule::Field::InheritHome>(actor))
        schedule::set<schedule::Field::InheritHome>(body, builder.getUnitAttr());
      detail::copyNativePartition(actor, body);
      ::talos::schedule::set<::talos::schedule::Field::EvalBorrowedCaptures>(
          body, UnitAttr::get(context));
      ::talos::schedule::set<::talos::schedule::Field::EvalRawCaptures>(
          body, UnitAttr::get(context));
      if (auto owners = ::talos::schedule::get<
              ::talos::schedule::Field::EvalSourceOwners>(actor))
        ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(
            body, owners);
      if (auto group =
              ::talos::schedule::get<::talos::schedule::Field::EvalFusionGroup>(
                  actor))
        ::talos::schedule::set<::talos::schedule::Field::EvalFusionGroup>(
            body, group);
      SymbolTable::setSymbolVisibility(body, SymbolTable::Visibility::Private);
      IRMapping mapping;
      for (auto [source, destination] :
           llvm::zip_equal(actor.getBody().front().getArguments(),
                           body.getBody().front().getArguments()))
        mapping.map(source, destination);
      for (Block *source : blocks) {
        if (source == &actor.getBody().front()) {
          mapping.map(source, &body.getBody().front());
          continue;
        }
        Block *destination = new Block;
        body.getBody().push_back(destination);
        mapping.map(source, destination);
        for (BlockArgument argument : source->getArguments()) {
          BlockArgument mapped =
              destination->addArgument(argument.getType(), argument.getLoc());
          mapping.map(argument, mapped);
        }
      }
      if (!generatedRegionBody) {
        builder.setInsertionPointToEnd(&body.getBody().front());
        cf::BranchOp::create(builder, actor.getLoc(), mapping.lookup(start));
      }
      for (Block *source : blocks) {
        builder.setInsertionPointToEnd(mapping.lookup(source));
        for (Operation &operation : *source) {
          if (isTerminalWait(source) && &operation == source->getTerminator())
            sim::SimReturnOp::create(builder, operation.getLoc(), ValueRange{});
          else
            builder.clone(operation, mapping);
        }
      }

      // Cutting the wait makes invariant forwarded captures available across
      // the entire activation. Preserve their roots for state-access lowering
      // just as for eval bodies extracted before schedule conversion.
      analysis::propagateActivationValueRoots(body);

      std::string wrapper = (Twine(bodyName) + ".__talos_execute").str();
      SmallVector<uint32_t> coverage =
          fragmentsFrom(actor, suspension.continuationID);
      pendingEvalWrappers.push_back({body,
                                     {},
                                     actor,
                                     std::move(wrapper),
                                     {},
                                     *actorSlot,
                                     suspension.continuationID,
                                     &frameAnalysis,
                                     generatedRegionBody,
                                     std::move(coverage)});
    }
  }
  // Adding LLVM wrapper operations while walking the process-analysis map can
  // invalidate MLIR's internal symbol/cache state once enough eval bodies are
  // present.  Materialize them in a second phase after every actor decision is
  // complete.
  // Direct eval bodies run outside the runtime dispatcher, so activeLogical-
  // ProcessToken is unset. Fused clocked kernels already bind each member's
  // reserved stream via RandomSource*; unfused direct bodies bind their own
  // actor slot's stream here so every invocation site (wrapper, ranked group,
  // or inlined coordinator call) draws from the process's RNG (IEEE 1800-2023
  // 18.14).
  auto randomNextCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomNext);
  auto randomBoundedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomBounded);
  auto randomSeedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomSeed);
  auto randomSourceEnterCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomSourceEnter);
  auto randomSourceNextCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomSourceNext);
  auto randomSourceBoundedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomSourceBounded);
  auto randomSourceSeedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomSourceSeed);
  auto randomActorNextCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomActorNext);
  auto randomActorBoundedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomActorBounded);
  auto randomActorSeedCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomActorSeed);
  auto randomActorEnterCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomActorEnter);
  auto randomActorLeaveCallee =
      getNativeRuntimeCallee(context, NativeRuntimeEntry::RandomActorLeave);
  DenseMap<Operation *, bool> calleeUsesActiveRandom;
  auto reachesActiveRandom = [&](sim::SimFuncOp root) -> bool {
    if (!root)
      return false;
    if (auto found = calleeUsesActiveRandom.find(root.getOperation());
        found != calleeUsesActiveRandom.end())
      return found->second;
    SmallVector<sim::SimFuncOp> worklist{root};
    llvm::SmallPtrSet<Operation *, 8> seen;
    bool uses = false;
    while (!worklist.empty() && !uses) {
      sim::SimFuncOp current = worklist.pop_back_val();
      if (!current || !seen.insert(current.getOperation()).second)
        continue;
      current.walk([&](Operation *operation) {
        if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
          FlatSymbolRefAttr callee = call.getCalleeAttr();
          if (callee == randomNextCallee || callee == randomBoundedCallee ||
              callee == randomSeedCallee) {
            uses = true;
            return WalkResult::interrupt();
          }
        } else if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
          if (auto nested =
                  designSymbols.lookup<sim::SimFuncOp>(call.getCallee()))
            worklist.push_back(nested);
        }
        return WalkResult::advance();
      });
    }
    calleeUsesActiveRandom[root.getOperation()] = uses;
    return uses;
  };
  DenseSet<Operation *> boundRandomBodies;
  auto bindActorRandomCalls = [&](sim::SimFuncOp body, uint32_t actorSlot) {
    if (!body || !boundRandomBodies.insert(body.getOperation()).second)
      return;
    bool hasSourceBinding = false;
    SmallVector<LLVM::CallOp> directDraws;
    SmallVector<sim::SimCallOp> randomCalls;
    body.walk([&](Operation *operation) {
      if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
        FlatSymbolRefAttr callee = call.getCalleeAttr();
        if (callee == randomSourceEnterCallee ||
            callee == randomSourceNextCallee ||
            callee == randomSourceBoundedCallee ||
            callee == randomSourceSeedCallee) {
          hasSourceBinding = true;
          return WalkResult::interrupt();
        }
        if (callee == randomNextCallee || callee == randomBoundedCallee ||
            callee == randomSeedCallee)
          directDraws.push_back(call);
      } else if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        if (auto callee =
                designSymbols.lookup<sim::SimFuncOp>(call.getCallee());
            reachesActiveRandom(callee))
          randomCalls.push_back(call);
      }
      return WalkResult::advance();
    });
    if (hasSourceBinding || (directDraws.empty() && randomCalls.empty()))
      return;
    Type i32 = IntegerType::get(context, 32);
    Type pointer = LLVM::LLVMPointerType::get(context);
    for (LLVM::CallOp call : directDraws) {
      OpBuilder builder(call);
      Location loc = call.getLoc();
      FlatSymbolRefAttr callee = call.getCalleeAttr();
      Value slot = LLVM::ConstantOp::create(
          builder, loc, i32, builder.getI32IntegerAttr(actorSlot));
      FlatSymbolRefAttr replacement =
          callee == randomNextCallee
              ? randomActorNextCallee
              : (callee == randomBoundedCallee ? randomActorBoundedCallee
                                               : randomActorSeedCallee);
      SmallVector<Value, 4> operands;
      operands.push_back(call.getOperand(0));
      operands.push_back(slot);
      for (Value arg : call.getOperands().drop_front())
        operands.push_back(arg);
      auto replaced = LLVM::CallOp::create(builder, loc, call.getResultTypes(),
                                           replacement, operands);
      call.replaceAllUsesWith(replaced);
      call.erase();
    }
    for (sim::SimCallOp call : randomCalls) {
      Value rawContext;
      if (call.getNumOperands() > 0 &&
          isa<sim::ContextType, LLVM::LLVMPointerType>(
              call.getOperand(0).getType()))
        rawContext = call.getOperand(0);
      else if (body.getNumArguments() > 0 &&
               isa<sim::ContextType, LLVM::LLVMPointerType>(
                   body.getArgument(0).getType()))
        rawContext = body.getArgument(0);
      if (!rawContext)
        continue;
      OpBuilder builder(call);
      Location loc = call.getLoc();
      Value ctxPtr = isa<LLVM::LLVMPointerType>(rawContext.getType())
                         ? rawContext
                         : schedule::NativeContextOp::create(
                               builder, loc, pointer, rawContext)
                               .getResult();
      Value slot = LLVM::ConstantOp::create(
          builder, loc, i32, builder.getI32IntegerAttr(actorSlot));
      Value previous =
          LLVM::CallOp::create(builder, loc, TypeRange{i32},
                               randomActorEnterCallee, ValueRange{ctxPtr, slot})
              .getResult();
      builder.setInsertionPointAfter(call);
      LLVM::CallOp::create(builder, loc, TypeRange{}, randomActorLeaveCallee,
                           ValueRange{ctxPtr, previous});
    }
  };
  detail::DirectFragmentTerminationCache terminationCache(designSymbols);
  for (PendingEvalWrapper &pending : pendingEvalWrappers) {
    // Preserve the typed executor identity across design-to-module symbol
    // flattening. A fusion executor can own several physical source
    // continuations, so actor/continuation labels are not sufficient to decide
    // procedural self-suppression inside the generated clock-group closure.
    if (!pending.runtimeCheckpoint) {
      Builder identityBuilder(context);
      auto directFragmentAttr =
          identityBuilder.getI32IntegerAttr(result.size());
      bool isClockedKernel = schedule::hasEvalRoles(
          pending.actor, schedule::EvalRole::ClockedKernel);
      for (sim::SimFuncOp body : {pending.body, pending.twoStateBody}) {
        if (!body)
          continue;
        if (auto previous = ::talos::schedule::get<
                ::talos::schedule::Field::EvalDirectFragment>(body);
            previous && previous != directFragmentAttr)
          return body.emitOpError(
              "is shared by multiple typed direct fragments");
        ::talos::schedule::set<::talos::schedule::Field::EvalDirectFragment>(
            body, directFragmentAttr);
        if (!isClockedKernel)
          bindActorRandomCalls(body, pending.actorSlot);
      }
    }
    if (pending.runtimeCheckpoint
            ? failed(makeRuntimeCheckpointWrapper(
                  module, pending.actor, pending.idleCandidate, pending.wrapper,
                  pending.actorSlot, pending.continuation))
            : failed(makeDirectFragmentWrapper(
                  module, pending.body, pending.actor, pending.wrapper,
                  pending.actorSlot, pending.continuation, *pending.analysis,
                  /*materializeBody=*/true, &terminationCache)))
      return failure();
    if (pending.twoStateBody) {
      bool deferBody = native::has<native::ClosedExecutable>(module);
      auto wrapper = makeDirectFragmentWrapper(
          module, pending.twoStateBody, pending.actor, pending.twoStateWrapper,
          pending.actorSlot, pending.continuation, *pending.analysis,
          !deferBody, &terminationCache);
      if (failed(wrapper))
        return failure();
      if (deferBody)
        deferredWrappers.push_back({*wrapper, pending.twoStateBody,
                                    pending.actor, pending.actorSlot,
                                    pending.continuation, pending.analysis});
    }
    if (::talos::schedule::has<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
            pending.body)) {
      Builder builder(context);
      checkpointRoutes.push_back(schedule::CheckpointRouteAttr::get(
          builder.getContext(),
          FlatSymbolRefAttr::get(context, pending.body.getSymName()),
          builder.getI32IntegerAttr(pending.actorSlot),
          builder.getI32IntegerAttr(pending.continuation)));
    }
    bool initialActivation = pending.initialActivation.value_or(false);
    SmallVector<NativePromotionRange> localPromotionRanges;
    if (pending.twoStateBody) {
      auto encoded = ::talos::schedule::get<
          ::talos::schedule::Field::EvalLocalPromotionRanges>(
          pending.twoStateBody);
      if (!encoded || (encoded.size() & 1) != 0)
        return pending.twoStateBody.emitOpError(
                   "has malformed local promotion ranges"),
               failure();
      ArrayRef<int64_t> values = encoded.asArrayRef();
      for (size_t index = 0; index != values.size(); index += 2) {
        if (values[index] < 0 || values[index + 1] <= 0)
          return pending.twoStateBody.emitOpError(
                     "has invalid local promotion range"),
                 failure();
        localPromotionRanges.push_back(
            {static_cast<uint64_t>(values[index]),
             static_cast<uint64_t>(values[index + 1])});
      }
      // An uncertified path-guarded body revalidates both its exact CFG and
      // known state on every activation. A known-preserving guarded body keeps
      // the complete range union above, allowing its owner bit to graduate
      // once without weakening the checkpoint-path guard.
      if (::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(
              pending.twoStateBody) &&
          !::talos::schedule::has<
              schedule::metadata::evalPathGuardedKnownPreserving>(
              pending.twoStateBody))
        localPromotionRanges.clear();
    }
    SmallVector<std::pair<uint32_t, uint32_t>> sourceOwners;
    SmallVector<uint64_t> sourceCodeUnits;
    SmallVector<sim::SimFuncOp> ownerClosure{pending.body};
    llvm::SmallPtrSet<Operation *, 16> ownerClosureSeen;
    for (size_t index = 0; index != ownerClosure.size(); ++index) {
      sim::SimFuncOp function = ownerClosure[index];
      if (!ownerClosureSeen.insert(function.getOperation()).second)
        continue;
      function.walk([&](sim::SimCallOp call) {
        if (sim::SimFuncOp callee =
                designSymbols.lookup<sim::SimFuncOp>(call.getCallee()))
          ownerClosure.push_back(callee);
      });
    }
    auto collectSourceOwners = [&](sim::SimFuncOp function) -> LogicalResult {
      ArrayAttr owners =
          ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
              function);
      if (!owners)
        return success();
      for (Attribute attribute : owners) {
        auto owner = dyn_cast<schedule::SourceOwnerAttr>(attribute);
        auto codeUnit = owner ? owner.getCodeUnit() : IntegerAttr{};
        auto continuation = owner ? owner.getContinuation() : IntegerAttr{};
        if (!codeUnit || codeUnit.getInt() < 0 || !continuation ||
            continuation.getInt() <= 0 ||
            static_cast<uint64_t>(continuation.getInt()) > UINT32_MAX)
          return function.emitOpError("has malformed stable eval source owner");
        uint32_t continuationID = static_cast<uint32_t>(continuation.getInt());
        sourceCodeUnits.push_back(codeUnit.getUInt());
        auto physical = physicalActors.find(codeUnit.getUInt());
        if (physical == physicalActors.end())
          continue;
        ArrayRef<uint32_t> current = physical->second.continuations;
        if (!llvm::is_contained(current, continuationID)) {
          if (current.size() != 1)
            continue;
          continuationID = current.front();
        }
        sourceOwners.emplace_back(physical->second.slot, continuationID);
      }
      return success();
    };
    for (sim::SimFuncOp function : ownerClosure)
      if (failed(collectSourceOwners(function)))
        return failure();
    if (!ownerClosureSeen.contains(pending.actor.getOperation()) &&
        failed(collectSourceOwners(pending.actor)))
      return failure();
    llvm::sort(sourceOwners);
    sourceOwners.erase(std::unique(sourceOwners.begin(), sourceOwners.end()),
                       sourceOwners.end());
    llvm::sort(sourceCodeUnits);
    sourceCodeUnits.erase(
        std::unique(sourceCodeUnits.begin(), sourceCodeUnits.end()),
        sourceCodeUnits.end());
    uint32_t fusionGroup = UINT32_MAX;
    auto collectFusionGroup = [&](sim::SimFuncOp function) -> LogicalResult {
      auto group =
          ::talos::schedule::get<::talos::schedule::Field::EvalFusionGroup>(
              function);
      if (!group)
        return success();
      if (group.getInt() < 0 ||
          static_cast<uint64_t>(group.getInt()) > UINT32_MAX)
        return function.emitOpError("has an invalid eval fusion group");
      uint32_t value = static_cast<uint32_t>(group.getInt());
      if (fusionGroup != UINT32_MAX && fusionGroup != value)
        return function.emitOpError("crosses multiple eval fusion groups");
      fusionGroup = value;
      return success();
    };
    for (sim::SimFuncOp function : ownerClosure)
      if (failed(collectFusionGroup(function)))
        return failure();
    if (!ownerClosureSeen.contains(pending.actor.getOperation()) &&
        failed(collectFusionGroup(pending.actor)))
      return failure();
    result.push_back(
        {pending.actorSlot, pending.continuation,
         pending.body.getSymName().str(), std::move(pending.wrapper),
         std::move(pending.twoStateWrapper),
         pending.twoStateBody ? pending.twoStateBody.getSymName().str()
                              : std::string{},
         std::move(sourceOwners), std::move(sourceCodeUnits),
         std::move(pending.fragmentIDs), std::move(localPromotionRanges),
         fusionGroup,
         ::talos::schedule::has<
             ::talos::schedule::Field::EvalInstanceCoordinator>(pending.body),
         initialActivation, /*tier2Convergence=*/false,
         pending.runtimeCheckpoint,
         inactiveResumptions.contains(
             {pending.actor.getOperation(), pending.continuation}),
         schedule::hasEvalRoles(pending.actor, schedule::EvalRole::ClockedKernel),
         /*readClockCaptureOnly=*/false, /*handoffActor=*/false,
         /*handoffContinuation=*/false, /*handoffPeerSlots=*/{}});
    if (ArrayAttr handoffs =
            ::talos::schedule::get<::talos::schedule::Field::EvalHandoffBodies>(
                pending.actor);
        handoffs && !pending.runtimeCheckpoint) {
      result.back().handoffActor = true;
      result.back().handoffContinuation = llvm::is_contained(
          handoffs, FlatSymbolRefAttr::get(pending.body.getSymNameAttr()));
      llvm::append_range(result.back().handoffPeerSlots,
                         handoffPeerSlots.lookup(pending.actor));
    }
  }
  if (!checkpointRoutes.empty())
    ::talos::schedule::set<schedule::metadata::evalCheckpointRoutes>(
        module, ArrayAttr::get(context, checkpointRoutes));
  return result;
}

// Native code inside the simulation symbol table imports the exact LLVM
// declarations it uses. Flattening the design later merges those declarations
// with their module definitions, as for any pair of LLVM symbol scopes.
LogicalResult declareNativeImports(ModuleOp module) {
  SymbolTable moduleSymbols(module);
  SymbolTableCollection symbols;
  SmallVector<std::pair<sim::SimDesignOp, Operation *>> imports;
  llvm::DenseSet<std::pair<Operation *, Operation *>> seen;
  module.walk([&](Operation *operation) {
    auto design = operation->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return;
    FlatSymbolRefAttr reference;
    if (auto address = dyn_cast<LLVM::AddressOfOp>(operation))
      reference = address.getGlobalNameAttr();
    else if (auto call = dyn_cast<LLVM::CallOp>(operation))
      reference = call.getCalleeAttr();
    else if (auto address = dyn_cast<schedule::NativeStateAddressOp>(operation))
      reference = address.getGlobalAttr();
    else if (auto window =
                 dyn_cast<schedule::NativeStateWindowAddressOp>(operation))
      reference = window.getGlobalAttr();
    else if (auto load = dyn_cast<schedule::NativeStateLoadOp>(operation))
      reference = load.getGlobalAttr();
    else if (auto store = dyn_cast<schedule::NativeStateStoreOp>(operation))
      reference = store.getGlobalAttr();
    else if (auto record =
                 dyn_cast<schedule::NativeNBAAccumulatorAddressOp>(operation))
      reference = record.getGlobalAttr();
    else if (auto load = dyn_cast<schedule::NativeNBAIndexLoadOp>(operation))
      reference = load.getGlobalAttr();
    else if (auto store = dyn_cast<schedule::NativeNBAIndexStoreOp>(operation))
      reference = store.getGlobalAttr();
    else if (auto update = dyn_cast<schedule::NativeReadyUpdateOp>(operation))
      reference = update.getSetAttr();
    else if (auto commit = dyn_cast<schedule::NativeReadyCommitOp>(operation))
      reference = commit.getSetAttr();
    else if (auto read = dyn_cast<schedule::NativeReadyReadOp>(operation))
      reference = read.getSetAttr();
    else if (auto merge = dyn_cast<schedule::NativeReadyMergeOp>(operation))
      reference = merge.getSetAttr();
    else if (auto load = dyn_cast<schedule::NativeReadyWordLoadOp>(operation))
      reference = load.getSetAttr();
    else if (auto store = dyn_cast<schedule::NativeReadyWordStoreOp>(operation))
      reference = store.getSetAttr();
    else if (auto load = dyn_cast<schedule::NativeMaskLoadOp>(operation))
      reference = load.getMaskAttr();
    else if (auto store = dyn_cast<schedule::NativeMaskStoreOp>(operation))
      reference = store.getMaskAttr();
    else if (isa<schedule::NativeHandleOffsetOp>(operation))
      // It becomes the runtime's handle offset; see lowerNativeHandleOps.
      reference = getNativeRuntimeCallee(
          operation->getContext(), NativeRuntimeEntry::NativeHandleOffset);
    else if (isNativeHandleTransition(operation))
      // It becomes the runtime's signal transition; see
      // lowerNativeHandleTransitions.
      reference = getNativeRuntimeCallee(
          operation->getContext(),
          NativeRuntimeEntry::SchedulerSignalTransition);
    auto import = [&](FlatSymbolRefAttr reference) {
      if (!reference || symbols.lookupSymbolIn(design, reference))
        return;
      Operation *definition = moduleSymbols.lookup(reference.getValue());
      if (definition && seen.insert({design, definition}).second)
        imports.emplace_back(design, definition);
    };
    if (auto stage = dyn_cast<schedule::NativeNBAStageOp>(operation)) {
      // A stage the runtime keeps passes the state planes to the static NBA
      // entry and checks its status; see lowerNativeNBAStages.
      MLIRContext *context = operation->getContext();
      auto plane = [&](schedule::StatePlane plane) {
        return FlatSymbolRefAttr::get(context,
                                      schedule::getStatePlaneGlobalName(plane));
      };
      import(plane(schedule::StatePlane::Value));
      if (stage.getUnknown())
        import(plane(schedule::StatePlane::Unknown));
      import(getNativeRuntimeCallee(context,
                                    NativeRuntimeEntry::SchedulerStaticNba));
      if (stage.getSeparateEvent())
        import(
            getNativeRuntimeCallee(context, NativeRuntimeEntry::SchedulerNba));
      import(
          getNativeRuntimeCallee(context, NativeRuntimeEntry::SchedulerFail));
      return;
    }
    FlatSymbolRefAttr handlePlane =
        TypeSwitch<Operation *, FlatSymbolRefAttr>(operation)
            .Case<schedule::NativeStateLoadHandleOp,
                  schedule::NativeStateLoadHandleBytesOp,
                  schedule::NativeStateStoreHandleOp,
                  schedule::NativeStateStoreHandleBytesOp>(
                [](auto access) { return access.getGlobalAttr(); })
            .Default(FlatSymbolRefAttr());
    if (handlePlane) {
      // A handle-addressed access passes its plane's address and the current
      // context to its runtime entry; see lowerNativeStateHandleAccesses.
      MLIRContext *context = operation->getContext();
      import(handlePlane);
      import(FlatSymbolRefAttr::get(context, "__talos_current_context"));
      import(getNativeRuntimeCallee(
          context, getNativeStateHandleAccessEntry(operation)));
      return;
    }
    if (auto store = dyn_cast<schedule::NativeStateFrameStoreOp>(operation)) {
      // A frame store passes the value plane, the unknown plane of a
      // four-state destination and the current context to the runtime.
      MLIRContext *context = operation->getContext();
      auto plane = [&](schedule::StatePlane plane) {
        return FlatSymbolRefAttr::get(context,
                                      schedule::getStatePlaneGlobalName(plane));
      };
      import(plane(schedule::StatePlane::Value));
      if (store.getFourState())
        import(plane(schedule::StatePlane::Unknown));
      import(FlatSymbolRefAttr::get(context, "__talos_current_context"));
      import(getNativeRuntimeCallee(
          context, getNativeStateHandleAccessEntry(operation)));
      return;
    }
    import(reference);
  });
  OpBuilder builder(module.getContext());
  for (auto [design, definition] : imports) {
    builder.setInsertionPointToStart(&design.getBody().front());
    if (auto function = dyn_cast<LLVM::LLVMFuncOp>(definition)) {
      if (function.isExternal()) {
        // A declaration is imported as itself: code inside the design sees
        // the same runtime entry, `cold` and other function attributes as
        // after flattening.
        builder.clone(*function);
        continue;
      }
      auto declaration = LLVM::LLVMFuncOp::create(builder, function.getLoc(),
                                                  function.getSymName(),
                                                  function.getFunctionType());
      declaration.setCConv(function.getCConv());
    } else if (auto global = dyn_cast<LLVM::GlobalOp>(definition)) {
      LLVM::GlobalOp::create(builder, global.getLoc(), global.getGlobalType(),
                             global.getConstant(), LLVM::Linkage::External,
                             global.getSymName(), Attribute{},
                             global.getAlignment().value_or(0));
    } else {
      return definition->emitError(
          "native import must be an LLVM function or global");
    }
  }
  return success();
}

} // namespace
namespace detail {
void NativePipelineAnalysis::markTiming(StringRef name) {
  if (!detailedTiming)
    return;
  auto now = std::chrono::steady_clock::now();
  double seconds = std::chrono::duration<double>(now - lastTiming).count();
  llvm::errs() << "talos native preparation timing: " << name << ": " << seconds
               << " s\n";
  lastTiming = now;
}
LogicalResult NativePipelineAnalysis::initialize() {
  detailedTiming = native::has<native::DebugTiming>(module);
  lastTiming = std::chrono::steady_clock::now();
  if (failed(verifyFunctionalCoverageSchemaBeforeBackend(module)))
    return failure();
  auto layoutAttr = module->getAttrOfType<StringAttr>("llvm.data_layout");
  if (!layoutAttr) {
    module.emitError(
        "coroutine lowering requires an explicit llvm.data_layout");
    return failure();
  }
  llvm::Expected<llvm::DataLayout> parsed =
      llvm::DataLayout::parse(layoutAttr.getValue());
  if (!parsed) {
    module.emitError() << "invalid LLVM data layout: "
                       << llvm::toString(parsed.takeError());
    return failure();
  }
  unsigned pointerBits = parsed->getPointerSizeInBits();
  if (!parsed->isLittleEndian() || (pointerBits != 32 && pointerBits != 64)) {
    module.emitError("coroutine lowering requires a little-endian target "
                     "with 32-bit or 64-bit pointers");
    return failure();
  }
  dataLayout = *parsed;
  if (failed(analysis::verifyNativeStorageLayouts(module, dataLayout)))
    return failure();
  if (failed(validateRuntimeToLLVMPreconditions(module, *parsed)))
    return failure();
  FailureOr<analysis::NativeStateLayoutAnalysis> embeddedStateLayout =
      analysis::NativeStateLayoutAnalysis::compute(module);
  if (failed(embeddedStateLayout))
    return failure();
  uint64_t stateBits = embeddedStateLayout->bitCount;
  if (auto existing = runtime::get<runtime::StateBits>(module);
      existing && existing.getValue().getZExtValue() != stateBits) {
    module.emitError(
        "native state layout disagrees with embedded execution metadata");
    return failure();
  }
  runtime::set<runtime::StateBits>(
      module, IntegerAttr::get(IntegerType::get(context, 64), stateBits));
  if (failed(materializeEmbeddedSimulationDesign(module, *parsed)))
    return failure();
  // SimDesignOp is intentionally eliminated by this lowering. Preserve the
  // semantic partition inventory serially on the module before any early
  // bytecode-only or ordinary native path can erase its owner. String keys are
  // used because the design symbols themselves do not survive conversion.
  SmallVector<std::pair<std::string, ArrayAttr>> partitionManifests;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    if (ArrayAttr manifest = native::get<native::PartitionManifest>(design))
      partitionManifests.emplace_back(design.getSymName().str(), manifest);
  });
  llvm::sort(partitionManifests, [](const auto &lhs, const auto &rhs) {
    return lhs.first < rhs.first;
  });
  if (partitionManifests.empty()) {
    native::remove<native::PartitionManifests>(module);
  } else {
    Builder manifestBuilder(context);
    SmallVector<Attribute> preserved;
    preserved.reserve(partitionManifests.size());
    for (const auto &[design, partitions] : partitionManifests)
      preserved.push_back(native::DesignPartitionsAttr::get(
          context, manifestBuilder.getStringAttr(design), partitions));
    native::set<native::PartitionManifests>(
        module, manifestBuilder.getArrayAttr(preserved));
  }
  if (failed(prepareManagedLowering(module, dataLayout, sampledManagedDemand)))
    return failure();
  stateLayout = buildNativeStateLayout(module, dataLayout);
  if (failed(stateLayout))
    return failure();
  auto embeddedStateBits = runtime::get<runtime::StateBits>(module);
  if (!embeddedStateBits ||
      embeddedStateBits.getValue().getZExtValue() != stateLayout->bitCount)
    return module.emitError(
        "prepared native state layout disagrees with embedded execution "
        "metadata");
  markTiming("managed lowering and state layout");
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    metadataDesign = design;
    staticSuperstep =
        ::talos::schedule::get<schedule::metadata::staticSuperstep>(design);
  });
  sampledManagedDemand.hasSampledReadOps = false;
  sampledManagedDemand.byStorageOffset.clear();
  sampledManagedDemand.unknownMask = 0;
  if (runtime::has<runtime::SampledRanges>(module) && metadataDesign) {
    std::optional<analysis::HandleDataflowAnalysis> provenanceAnalysis;
    sim::forEachDesignOp(metadataDesign, [&](sim::SimFuncOp function) {
      std::optional<analysis::HandleFacts> provenance;
      function.walk([&](sim::SimSampledReadOp read) {
        sampledManagedDemand.hasSampledReadOps = true;
        SmallVector<sim::ManagedHandleSlot, 2> slots;
        if (!sim::getManagedHandleSlots(read.getType(), slots) || slots.empty())
          return;
        uint32_t mask = 0;
        for (const sim::ManagedHandleSlot &slot : slots)
          mask |= slot.kindMask;
        if (!provenance) {
          if (!provenanceAnalysis)
            provenanceAnalysis.emplace(metadataDesign);
          provenance.emplace(provenanceAnalysis->derive(function));
        }
        auto found = provenance->find(read.getSource());
        if (found != provenance->end() && found->second.descriptor &&
            found->second.resource == schedule::ComputeResourceKind::Storage) {
          auto offset =
              stateLayout->storageOffsets.find(*found->second.descriptor);
          if (offset != stateLayout->storageOffsets.end()) {
            sampledManagedDemand.byStorageOffset[offset->second] |= mask;
            return;
          }
        }
        sampledManagedDemand.unknownMask |= mask;
      });
    });
  }
  bytecodeOnly =
      runtime::bitEnumContainsAll(runtime::getExecutionFlags(module),
                                  runtime::ExecutionFlags::RequireBytecode);
  if (bytecodeOnly) {
    materializeNativeStatePlanes(module, *stateLayout);
    if (failed(materializeVPIDelayCells(module, *stateLayout)))
      return failure();
    materializeNativeSchedulerGlobals(module);
    declareNativeRuntimeABI(module);
    if (failed(materializeDPIThunks(module)))
      return failure();

    sim::SimFuncOp root;
    bool multipleRoots = false;
    if (metadataDesign)
      for (sim::SimFuncOp function :
           metadataDesign.getBody().front().getOps<sim::SimFuncOp>()) {
        if (function.getEntryKind() != sim::EntryKind::RootInitializer)
          continue;
        multipleRoots |= static_cast<bool>(root);
        if (!root)
          root = function;
      }
    if (multipleRoots)
      return module.emitError(
          "bytecode-only design has multiple root processes");
    if (!root)
      return module.emitError("bytecode-only design has no root process");
    FailureOr<std::unique_ptr<SimulationProcessFrameAnalysis>> rootAnalysis =
        SimulationProcessFrameAnalysis::create(root, dataLayout);
    if (failed(rootAnalysis))
      return failure();
    FailureOr<analysis::SimulationScheduleAnalysis> scheduleRanks =
        analysis::SimulationScheduleAnalysis::compute(module);
    if (failed(scheduleRanks))
      return failure();
    NativeSchedulePlan rootSchedule;
    rootSchedule.initialRank =
        scheduleRanks->getEntryRank(root.getOperation()).value_or(0);
    for (const ProcessSuspension &suspension :
         (*rootAnalysis)->getSuspensions())
      rootSchedule.continuations.emplace_back(
          suspension.continuationID,
          scheduleRanks->getBlockRank(suspension.continuation).value_or(0));
    uint64_t stableID = root.getCodeUnitId().value_or(
        stableProcessID(root.getSymName()) &
        static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
    SymbolTable embeddedSymbols(module);
    if (failed(makeProcessDescriptor(module, embeddedSymbols, root.getLoc(),
                                     root.getSymName(), stableID,
                                     **rootAnalysis)))
      return failure();
    detail::declareProcessSpawnRuntimeABI(module);
    SymbolTable helperSymbols(module);
    if (failed(makeProcessSpawnHelper(module, helperSymbols, root,
                                      **rootAnalysis, rootSchedule)))
      return failure();
    std::string rootSpawnName = root.getSymName().str();
    rootSpawnName += ".__talos_spawn";
    LLVM::LLVMFuncOp rootSpawn;
    ::talos::detail::walkNativeFunctions<LLVM::LLVMFuncOp>(
        metadataDesign, [&](LLVM::LLVMFuncOp function) {
          if (function.getSymName() == rootSpawnName)
            rootSpawn = function;
        });
    if (!rootSpawn)
      return module.emitError("bytecode-only root spawn helper is missing");
    rootSpawn->moveBefore(metadataDesign);
    if (failed(makeSchedulerMain(module, *stateLayout, false, false, false,
                                 sampledManagedDemand)))
      return failure();

    // The executable bodies are frozen in the design image. Keep only the
    // metadata-derived globals, root spawn shell, DPI callbacks, and scheduler
    // entry point for native lowering.
    metadataDesign.erase();
    return success();
  }

  return success();
}

// Each function owns its frame analysis until the module pass collects it in
// source order. Workers only read the frozen target layout and source-shape
// certificates; they never modify the parent pipeline analysis.
struct PreparedNativeProcessFrame : NativeFunctionFrameResult {
  PreparedNativeProcessFrame(Operation *operation, AnalysisManager &manager) {
    auto function = cast<sim::SimFuncOp>(operation);
    if (function.getEntryKind() == sim::EntryKind::Function ||
        function.getEntryKind() == sim::EntryKind::Observer)
      return;
    auto module = function->getParentOfType<ModuleOp>();
    auto cached =
        manager.getCachedParentAnalysis<NativePipelineAnalysis>(module);
    if (!cached) {
      function.emitError(
          "native frame analysis requires frozen pipeline inputs");
      valid = false;
      return;
    }
    const auto &state = cached->get();
    auto result =
        SimulationProcessFrameAnalysis::create(function, state.dataLayout);
    if (failed(result)) {
      valid = false;
      return;
    }
    frame = std::move(*result);
    table = analyzeTableProcess(function, *frame);
  }
  bool valid = true;
};

LogicalResult NativePipelineAnalysis::prepareFrameInputs() {
  if (bytecodeOnly)
    return success();
  activationInputs =
      collectNativeActivationInputs(metadataDesign, detailedTiming);
  materializeNativeStatePlanes(module, *stateLayout);
  if (failed(materializeVPIDelayCells(module, *stateLayout)))
    return failure();
  materializeNativeSchedulerGlobals(module);
  declareNativeRuntimeABI(module);
  declareProcessSpawnRuntimeABI(module);
  // Freeze this source-shape proof before any function worker threads state.
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        if (auto copy = analysis::getCaptureCopyProcess(function))
          copyActivations.try_emplace(function, *copy);
        frameResults.insert(
            {function, std::make_unique<NativeFunctionFrameResult>()});
      });
  return success();
}

LogicalResult NativePipelineAnalysis::collectFrames() {
  // No analysis is recomputed at this barrier. The function pipeline has
  // published canonical frame snapshots in preallocated source-order slots.
  for (auto &[function, result] : frameResults) {
    if (!result->published)
      return function->emitError(
          "native frame collection requires a published function analysis");
    if (result->table)
      tableProcesses.try_emplace(function, std::move(*result->table));
    if (result->frame)
      analyses.insert({function, std::move(result->frame)});
  }
  frameResults.clear();
  SmallVector<Attribute> inventory;
  for (const auto &[operation, frame] : analyses) {
    auto function = cast<sim::SimFuncOp>(operation);
    native::set<native::FrameInputs>(function,
                                     frame->getReplayInputs(function));
    if (auto design = function->getParentOfType<sim::SimDesignOp>())
      inventory.push_back(SymbolRefAttr::get(
          design.getSymNameAttr(), {FlatSymbolRefAttr::get(function)}));
    else
      inventory.push_back(FlatSymbolRefAttr::get(function));
  }
  if (!bytecodeOnly) {
    native::set<native::FrameCheckpoint>(
        module, native::FrameCheckpointAttr::get(
                    context, module->getAttr("llvm.data_layout"),
                    ArrayAttr::get(context, inventory)));
  }
  markTiming("frame analysis and state threading");
  if (detailedTiming)
    llvm::errs() << "talos native copy activations: " << copyActivations.size()
                 << '\n';
  if (detailedTiming)
    llvm::errs() << "talos native table candidates: " << tableProcesses.size()
                 << '\n';
  return success();
}

LogicalResult NativePipelineAnalysis::restoreFrames() {
  native::FrameCheckpointAttr checkpoint =
      native::get<native::FrameCheckpoint>(module);
  if (!checkpoint ||
      checkpoint.getLayout() != module->getAttr("llvm.data_layout"))
    return module.emitError(
        "native frame replay requires a matching target checkpoint");
  if (failed(initialize()) || bytecodeOnly || failed(planState()))
    return failure();
  SymbolTableCollection symbols;
  DenseSet<Operation *> restored;
  for (Attribute attribute : checkpoint.getFunctions()) {
    auto name = dyn_cast<SymbolRefAttr>(attribute);
    auto function = name ? symbols.lookupSymbolIn<sim::SimFuncOp>(module, name)
                         : sim::SimFuncOp{};
    if (!function || !restored.insert(function).second)
      return module.emitError(
          "native frame replay has an invalid function identity");
    native::FrameInputsAttr inputs = native::get<native::FrameInputs>(function);
    auto frame = SimulationProcessFrameAnalysis::create(function, dataLayout);
    if (!inputs || failed(frame) ||
        (*frame)->getReplayInputs(function) != inputs)
      return function.emitError(
          "native frame replay rejected changed canonical ABI inputs");
    if (auto copy = analysis::getCaptureCopyProcess(function))
      copyActivations.try_emplace(function, *copy);
    if (auto table = analyzeTableProcess(function, **frame))
      tableProcesses.try_emplace(function, std::move(*table));
    analyses.insert({function, std::move(*frame)});
  }
  // Additional actors cannot inherit an absent canonical fallback frame.
  bool complete = true;
  walkNativeFunctions<sim::SimFuncOp>(module, [&](sim::SimFuncOp function) {
    if (!function.isExternal() &&
        function.getEntryKind() != sim::EntryKind::Function &&
        function.getEntryKind() != sim::EntryKind::Observer &&
        !restored.contains(function))
      complete = false;
  });
  if (!complete)
    return module.emitError(
        "native frame replay rejected an incomplete actor inventory");
  stage = Stage::Frames;
  return success();
}

LogicalResult NativePipelineAnalysis::prepareRoots(
    llvm::function_ref<LogicalResult()> instrumentFunctions) {
  if (bytecodeOnly)
    return success();
  if (failed(prepareNativeSynchronousTaskCalls(module)))
    return failure();
  if (materializeNBAAccumulators &&
      failed(materializeGeneratedNBAAccumulators(module, staticNBAPlan)))
    return failure();
  if (failed(materializeNativePeriodicClockPlan(module, periodicClocks)))
    return failure();
  scheduleRanks = analysis::SimulationScheduleAnalysis::compute(module);
  if (failed(scheduleRanks))
    return failure();
  continuationFragments = collectContinuationFragments(module);
  // Certify before packed lowering turns scalar storage accesses into runtime
  // ABI calls and pointers. Those implementation details are not managed heap
  // use. Generated bodies added later conservatively retain a managed scope.
  detail::UnmanagedNativeCache unmanaged;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        native::remove<native::Unmanaged>(function);
        if (detail::isUnmanagedNativeProcess(function, unmanaged))
          native::mark<native::Unmanaged>(function);
      });
  // Root records are native implementation details, not canonical process
  // state. Insert them only after suspension-live semantic values have been
  // threaded and the shared native/bytecode frame has been analyzed. LLVM
  // coroutine lowering preserves these fixed entry allocas across resume.
  if (failed(instrumentFunctions()))
    return failure();
  guardedAOTSpecialization =
      staticSpecialization && useAOT && aotEligibility.isFullyEligible() &&
      vpi.requiresPublicationGuards() && (directStaticState || staticNBA);
  // Writable VPI can invalidate specialization between activations. Keep the
  // original coroutine bodies guarded: they are also the transactional
  // fallback bodies, so marking them permanently clean would suppress the
  // transition publications needed after an external deposit.

  return declareNativeImports(module);
}

LogicalResult NativePipelineAnalysis::prepareFragments(
    llvm::function_ref<LogicalResult()> threadStatuses) {
  if (bytecodeOnly)
    return success();
  // Fragment specialization can remove a suspension while leaving its
  // binding token unused in the generated eval body.
  // Observer tokens intentionally lower only together with a suspension; do
  // not ask dialect conversion to manufacture an invalid integer-typed
  // observer.bind for these dead fragments.
  SmallVector<sim::SimObserverBindOp> deadObserverBindings;
  module.walk([&](sim::SimObserverBindOp binding) {
    if (binding.getResult().use_empty())
      deadObserverBindings.push_back(binding);
  });
  for (sim::SimObserverBindOp binding : deadObserverBindings)
    binding.erase();
  // Activation versioning added its known.roots gates after the state layout
  // was planned; number their roots before the gates lower.
  detail::assignUnknownSummary(module, *stateLayout);

  // Packed lowering may replace generated region functions and intentionally
  // drops planning-only attributes. Snapshot typed body-fusion identities
  // while their current actor sites and stable source code units coexist.
  bool invalidPreLowerFusion = false;
  SmallVector<sim::SimFuncOp> currentActors;
  if (metadataDesign)
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        metadataDesign, [&](sim::SimFuncOp actor) {
          if (aotActorSlotFor(actor))
            currentActors.push_back(actor);
        });
  for (sim::SimFuncOp actor : currentActors) {
    uint32_t actorSlot = *aotActorSlotFor(actor);
    if (::talos::schedule::has<schedule::metadata::nativeRegionBody>(actor) &&
        ::talos::schedule::has<
            schedule::metadata::evalReconstructsContinuationArgs>(actor)) {
      IntegerAttr codeUnit = actor.getCodeUnitIdAttr();
      if (!codeUnit)
        return actor.emitOpError(
                   "generated native region has no stable code-unit ID"),
               failure();
      preLowerGeneratedRegionCodeUnits.insert(codeUnit.getUInt());
    }
    auto group =
        ::talos::schedule::get<::talos::schedule::Field::EvalFusionGroup>(
            actor);
    if (!group)
      continue;
    if (group.getInt() < 0 ||
        static_cast<uint64_t>(group.getInt()) > UINT32_MAX)
      return actor.emitOpError("has an invalid eval fusion group"), failure();
    uint32_t groupID = static_cast<uint32_t>(group.getUInt());
    if (ArrayAttr owners =
            ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
                actor))
      for (Attribute attribute : owners) {
        auto owner = dyn_cast<schedule::SourceOwnerAttr>(attribute);
        auto codeUnit = owner ? owner.getCodeUnit() : IntegerAttr{};
        if (!codeUnit || codeUnit.getInt() < 0)
          return actor.emitOpError("has a malformed eval source owner"),
                 failure();
        auto [entry, inserted] = preLowerFusionSourceCodeUnits.try_emplace(
            codeUnit.getUInt(), groupID);
        if (!inserted && entry->second != groupID) {
          actor.emitError("source code unit appears in multiple fusion groups");
          invalidPreLowerFusion = true;
        }
      }
    actor.walk([&](Operation *operation) {
      schedule::ContinuationSiteAttr site;
      if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(operation))
        site = suspend.getSiteAttr();
      else if (auto suspend = dyn_cast<sim::SimSuspendEdgeOp>(operation))
        site = suspend.getSiteAttr();
      else if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(operation))
        site = suspend.getSiteAttr();
      else if (auto suspend = dyn_cast<sim::SimSuspendObserveOp>(operation))
        site = suspend.getSiteAttr();
      if (!site || site.getId() == 0)
        return;
      auto [entry, inserted] = preLowerFusionOwners.try_emplace(
          std::pair{actorSlot, site.getId()}, groupID);
      if (!inserted && entry->second != groupID) {
        actor.emitError("continuation appears in multiple fusion groups");
        invalidPreLowerFusion = true;
      }
    });
  }
  if (invalidPreLowerFusion)
    return failure();

  // Publish the exact no-observer roots before packed stores manufacture
  // old/new snapshots and transition CFG. An active actor cannot wake its
  // own suppressed wait, and its borrowed evaluator has that same owner.
  // Any external owner, runtime observer or toggle probe retains publication.
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    native::remove<native::NoTransitionRoots>(function);
  });
  bool hasEventSnapshots = false;
  module.walk(
      [&](sim::SimEventSnapshotRegisterOp) { hasEventSnapshots = true; });
  if (!hasEventSnapshots && stateLayout->transitionHandlesExact &&
      staticFanoutPlan.exact) {
    DenseSet<uint32_t> observedRoots = staticFanoutPlan.runtimeTransitionStates;
    sim::forEachDesignOp(module, [&](sim::SimStorageDeclOp storage) {
      if (!sim::hasTransitionObservers(storage))
        return;
      auto handle = stateLayout->storage.find(storage.getId());
      talos_rt_stable_handle_v1 decoded{};
      if (handle != stateLayout->storage.end() &&
          talos_rt_stable_handle_decode(handle->second, &decoded))
        observedRoots.insert(decoded.id);
    });
    sim::forEachDesignOp(module, [&](sim::SimNetDeclOp net) {
      if (!sim::hasTransitionObservers(net))
        return;
      auto handle = stateLayout->nets.find(net.getId());
      talos_rt_stable_handle_v1 decoded{};
      if (handle != stateLayout->nets.end() &&
          talos_rt_stable_handle_decode(handle->second, &decoded))
        observedRoots.insert(decoded.id);
    });
    DenseMap<uint32_t, SmallVector<const talos_rt_static_fanout_entry *>>
        observers;
    for (const auto &entry : staticFanoutPlan.entries)
      observers[entry.static_state].push_back(&entry);
    // An unobserved root whose every fanout entry is one self-suppressing
    // (slot, continuation) belongs to that continuation alone.
    DenseMap<std::pair<uint32_t, uint64_t>, SmallVector<int32_t>> soleRoots;
    for (const auto &[root, entries] : observers) {
      const talos_rt_static_fanout_entry *first = entries.front();
      if (observedRoots.contains(root) ||
          !llvm::all_of(entries, [&](const auto *entry) {
            return entry->actor_slot == first->actor_slot &&
                   entry->continuation == first->continuation &&
                   (entry->reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) !=
                       0;
          }))
        continue;
      soleRoots[{first->actor_slot, first->continuation}].push_back(
          static_cast<int32_t>(root));
    }
    llvm::StringMap<DenseI32ArrayAttr> bodyRoots;
    SymbolTableCollection symbols;
    for (sim::SimFuncOp actor : currentActors) {
      auto body = schedule::get<schedule::Field::EvalBody>(actor);
      auto evaluator =
          body ? symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(actor, body)
               : sim::SimFuncOp{};
      auto continuation =
          evaluator
              ? schedule::get<schedule::Field::EvalContinuation>(evaluator)
              : IntegerAttr{};
      if (!continuation)
        continue;
      uint32_t slot = *aotActorSlotFor(actor);
      SmallVector<int32_t> roots =
          soleRoots.lookup({slot, continuation.getUInt()});
      llvm::sort(roots);
      if (roots.empty())
        continue;
      auto attribute = DenseI32ArrayAttr::get(context, roots);
      native::set<native::NoTransitionRoots>(actor, attribute);
      bodyRoots.try_emplace(body.getValue(), attribute);
    }
    sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
      if (!schedule::has<schedule::Field::EvalRawCaptures>(function))
        return;
      StringRef name = function.getSymName();
      if (auto source =
              schedule::get<schedule::Field::EvalFourStateSource>(function))
        name = source.getValue();
      auto found = bodyRoots.find(name);
      if (found != bodyRoots.end())
        native::set<native::NoTransitionRoots>(function, found->second);
    });
  }

  // Preserve explicitly selected-body NBA facts before packed conversion can
  // replace their containing function. Generated variants receive the same
  // operation-local certificate when they are created above.

  bool enableDirectStaticState = directStaticState;
  // Without direct static state, state reads use the runtime ABI, which reads
  // the canonical image whenever the executable has bytecode state or a
  // standalone state plan and no generated plan owns the native planes. A
  // driver contribution stored only into the native planes would then read
  // back stale (for example a level-sensitive UDP's hold row, IEEE 1800-2023
  // 29.5), so such stores take the ABI too.
  // An extended VCD file (21.7.4.3) reads the contributions in the canonical
  // image too, also when the generated code reads its own planes.
  bool dumpsPorts =
      module.walk([](sim::SimDumpPortsOp) { return WalkResult::interrupt(); })
          .wasInterrupted();
  bool directDriverStores = useAOT ||
                            (enableDirectStaticState && !dumpsPorts) ||
                            (!runtime::has<runtime::BytecodeImage>(module) &&
                             !runtime::has<runtime::SampledRanges>(module));
  if (failed(lowerPackedSimulationOperations(
          module, dataLayout, *stateLayout, enableDirectStaticState,
          directDriverStores, staticNBA ? &staticNBAPlan : nullptr,
          vpi.requiresPublicationGuards(),
          /*experimentalTwoState=*/false,
          /*generatedPlanOwnsPlanes=*/useAOT, threadStatuses)))
    return failure();
  // Constructor edges were consumed when class allocation was lowered.
  sim::forEachDesignOp(module, [](sim::SimClassDeclOp declaration) {
    declaration.removeImplicitConstructorAttr();
  });
  // An observer's scalar semantic result can expand to two native planes.
  // Complete its ordinary-function conversion at this representation boundary.
  SmallVector<sim::SimFuncOp> observers;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        if (function.getEntryKind() == sim::EntryKind::Observer)
          observers.push_back(function);
      });
  for (auto observer : observers) {
    auto prepared = prepareOrdinaryFunction(observer);
    if (failed(prepared) || failed(lowerPreparedOrdinaryFunction(*prepared)))
      return failure();
    SmallVector<func::CallOp> calls;
    prepared->body.walk([&](func::CallOp call) { calls.push_back(call); });
    for (auto call : calls) {
      OpBuilder builder(call);
      auto native = schedule::NativeExecuteOp::create(
          builder, call.getLoc(), call.getResultTypes(), call.getCalleeAttr(),
          call.getOperands(), UnitAttr{});
      call.replaceAllUsesWith(native.getResults());
      call.erase();
    }
  }
  SmallVector<sim::SimCallOp> observerCalls;
  {
    SymbolTableCollection callSymbols;
    module.walk([&](sim::SimCallOp call) {
      if (callSymbols.lookupNearestSymbolFrom<func::FuncOp>(
              call, call.getCalleeAttr()))
        observerCalls.push_back(call);
    });
  }
  for (auto call : observerCalls) {
    OpBuilder builder(call);
    SmallVector<Value> arguments;
    for (Value value : call.getOperands()) {
      if (isa<sim::ContextType>(value.getType()))
        value = schedule::NativeContextOp::create(
            builder, call.getLoc(), LLVM::LLVMPointerType::get(context), value);
      else if (isa<sim::TimeType>(value.getType()))
        value = schedule::NativeTimeOp::create(builder, call.getLoc(),
                                               builder.getI64Type(), value);
      arguments.push_back(value);
    }
    auto native = schedule::NativeExecuteOp::create(
        builder, call.getLoc(), call.getResultTypes(), call.getCalleeAttr(),
        arguments, UnitAttr{});
    call.replaceAllUsesWith(native.getResults());
    call.erase();
  }
  SmallVector<std::pair<sim::SimClassMethodDeclOp, TypeAttr>> methods;
  sim::forEachDesignOp(module, [&](sim::SimClassMethodDeclOp method) {
    methods.emplace_back(method, TypeAttr{});
  });
  // Resolve through one symbol index before replacing declarations. Drop the
  // index before mutation so no cached symbol entries outlive their operations.
  {
    SymbolTableCollection methodSymbols;
    for (auto &[method, nativeType] : methods) {
      if (!method.getImplementationAttr())
        continue;
      auto implementation =
          methodSymbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
              method, method.getImplementationAttr());
      if (!implementation)
        return method.emitError("native method implementation is missing");
      nativeType = TypeAttr::get(implementation.getFunctionType());
    }
  }
  for (auto [method, nativeType] : methods) {
    OpBuilder builder(method);
    OperationState state(method.getLoc(),
                         schedule::NativeMethodOp::getOperationName());
    state.addAttributes(method->getAttrs());
    auto native = cast<schedule::NativeMethodOp>(builder.create(state));
    if (nativeType)
      native.setNativeTypeAttr(nativeType);
    method.erase();
  }
  module.walk([&](LLVM::CallOp call) {
    OpBuilder builder(call);
    for (OpOperand &operand : call->getOpOperands()) {
      if (isa<sim::ContextType>(operand.get().getType()))
        operand.set(schedule::NativeContextOp::create(
            builder, call.getLoc(), LLVM::LLVMPointerType::get(context),
            operand.get()));
      else if (isa<sim::TimeType>(operand.get().getType()))
        operand.set(schedule::NativeTimeOp::create(
            builder, call.getLoc(), builder.getI64Type(), operand.get()));
    }
  });
  markTiming("packed simulation lowering");

  directFragments = materializeDirectFragments(
      module, metadataDesign, aotActorSlotsByCodeUnit, analyses,
      aotBytecodeContinuations, preLowerGeneratedRegionCodeUnits,
      runtimeCheckpointContinuations, continuationFragments,
      deferredDirectWrappers,
      useAOT && cleanSuperstep && staticFanoutPlan.exact &&
          (cleanWritableEval || !guardedAOTSpecialization));
  if (failed(directFragments))
    return failure();
  markTiming("direct fragment materialization");

  return declareNativeImports(module);
}

LogicalResult NativePipelineAnalysis::materialize() {
  if (bytecodeOnly)
    return success();
  if (!analyses.empty())
    declareProcessSpawnRuntimeABI(module);
  if (useAOT && evalScheduler) {
    std::optional<detail::NativeEvalDecline> decline;
    FailureOr<bool> evalPlan = makeNativeEvalPlan(
        module, dataLayout, aotEligibility.getActorSlots().size(),
        executableNodes, *resolvedEval, *stateLayout, staticNBAPlan,
        staticFanoutPlan, staticActorRoots, writableVPIUnscopedActors,
        *directFragments, threeTierPlan.sourceGraph, periodicClocks,
        periodicAliases, directStaticState, staticNBA, staticControl,
        staticFanout, cleanSuperstep,
        aotEligibility.isFullyEligible() && !staticEvalIsland, staticEvalIsland,
        rootSlotZero, constantDPIQueryExports, vpi, decline);
    if (failed(evalPlan))
      return failure();
    if (!*evalPlan) {
      if (detailedTiming)
        llvm::errs() << "generated eval disabled: LLVM eligibility proof\n";
      // Direct fragments and their four-/two-state route shells are
      // materialized before the final LLVM-level eligibility proof.  A
      // declined proof therefore takes the same certified legacy handoff
      // as a source-level ordered-NBA owner: the ordinary coroutine keeps
      // the runtime NBA call, and unused Eval route shells are ignored.
      ::talos::schedule::set<evalRuntimeNBAFallbackAttr>(
          module, UnitAttr::get(context));
      evalScheduler = false;
      // Started-owner admission assumed the generated eval scheduler would own
      // every wake of these actors. Without an eval plan, the legacy scheduler
      // runs each actor through its own descriptor, so clear startup admission
      // before spawn helpers mark them virtual/bytecode-only (IEEE 1800-2023
      // 4.9.1, 9.2).
      for (auto &entry : analyses) {
        auto function = cast<sim::SimFuncOp>(entry.first);
        ::talos::schedule::remove<::talos::schedule::Field::NativeStartedAt>(
            function);
        ::talos::schedule::remove<
            ::talos::schedule::Field::NativeTimeZeroActivation>(function);
      }
      // The legacy hybrid cannot claim the framed continuations of a partial
      // plan, and nothing lowered here can be undone. As for a partial plan
      // that loses its ownership earlier (see planOwnership), the driver
      // compiles the design again with the generic scheduler, unless the
      // eval scheduler was asked for by name.
      if (!aotEligibility.isFullyEligible()) {
        Location where = decline ? decline->location : module.getLoc();
        std::string reason =
            decline ? decline->reason : "the eval plan was declined";
        if (!::talos::schedule::has<
                ::talos::schedule::Field::EvalClosureRetryAllowed>(module)) {
          emitError(where) << "the design cannot run on the eval scheduler: "
                           << reason
                           << "; use --native-scheduler=auto or generic";
          return failure();
        }
        native::reportFallback(module, {"aot-disabled",
                                        "generic-scheduler-retry",
                                        {},
                                        where,
                                        std::nullopt,
                                        reason});
        ::talos::schedule::set<::talos::schedule::Field::EvalOwnershipRejected>(
            module, UnitAttr::get(context));
        return failure();
      }
    }
  }
  bool deferSpawnBodies = native::has<native::ClosedExecutable>(module);
  SmallVector<std::pair<LLVM::LLVMFuncOp, SimulationProcessFrameAnalysis *>>
      spawnHelpers;
  SymbolTable helperSymbols(module);
  for (auto &entry : analyses) {
    auto function = cast<sim::SimFuncOp>(entry.first);
    if (failed(makeProcessActivationHelper(module, helperSymbols, function,
                                           *entry.second)))
      return failure();
    auto helper = makeProcessSpawnHelper(
        module, helperSymbols, function, *entry.second,
        processSchedules[entry.first], /*materializeBody=*/false);
    if (failed(helper))
      return failure();
    spawnHelpers.emplace_back(*helper, entry.second.get());
  }
  // Publish every helper and plan global before workers run. Bodies only
  // read the frozen frame layouts and mutate their own declared function.
  if (!deferSpawnBodies &&
      failed(failableParallelForEach(context, spawnHelpers, [](auto &pending) {
        return detail::makeProcessSpawnBody(pending.first, *pending.second);
      })))
    return failure();
  // A static NBA stage, handle-addressed state access or transition, or a
  // handle chain the eval plan did not rewrite is a runtime call from here
  // on, including to the legacy plan.
  lowerNativeNBAStages(module);
  lowerNativeStateHandleAccesses(module);
  lowerRankedHandleTransitions(module, *stateLayout);
  lowerNativeHandleOps(module);
  if (useAOT && !evalScheduler &&
      failed(makeNativeAOTPlanLegacy(
          module, dataLayout, aotEligibility.getActorSlots().size(),
          executableNodes, *stateLayout, staticNBAPlan, staticFanoutPlan,
          staticActorRoots, directStaticState, staticNBA, staticControl,
          staticFanout, cleanSuperstep, aotEligibility.isFullyEligible(),
          rootSlotZero, vpi)))
    return failure();
  markTiming("native schedule plan materialization");
  if (failed(makeSchedulerMain(module, *stateLayout, useAOT, evalScheduler,
                               hasLanguageObserver, sampledManagedDemand)))
    return failure();
  markTiming("process helpers and scheduler main");

  if (!deferredDirectWrappers.empty()) {
    // IEEE 1800-2023 4.5/4.6, 6.3.1: preserve scheduling and value-domain
    // selection. Only adapters with no references after planning are omitted.
    llvm::DenseSet<StringAttr> referenced;
    SmallVector<Region *> referenceScopes;
    module.walk([&](Operation *operation) {
      if (operation->hasTrait<OpTrait::SymbolTable>())
        for (Region &region : operation->getRegions())
          referenceScopes.push_back(&region);
    });
    auto uses = detail::collectNativeSymbolUses(context, referenceScopes);
    bool knownUses = uses.has_value();
    if (uses)
      for (const SymbolTable::SymbolUse &use : *uses)
        referenced.insert(use.getSymbolRef().getRootReference());
    size_t omitted = 0;
    llvm::erase_if(deferredDirectWrappers, [&](auto &pending) {
      if (knownUses && !referenced.contains(pending.wrapper.getSymNameAttr())) {
        pending.wrapper.erase();
        ++omitted;
        return true;
      }
      return false;
    });
    // Source bodies and frame analyses stay immutable until all independently
    // declared executor bodies have been populated.
    if (failed(failableParallelForEach(
            context, deferredDirectWrappers, [](auto &pending) {
              return makeDirectFragmentBody(
                  pending.wrapper, pending.body, pending.actor,
                  pending.actorSlot, pending.continuation, *pending.analysis);
            })))
      return failure();
    if (detailedTiming)
      llvm::errs() << "talos two-state executor bodies: emitted="
                   << deferredDirectWrappers.size() << " omitted=" << omitted
                   << '\n';
    deferredDirectWrappers.clear();
  }
  markTiming("two-state executor body materialization");

  SmallVector<sim::SimFuncOp> ordinary;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        if (function.getEntryKind() == sim::EntryKind::Function ||
            function.getEntryKind() == sim::EntryKind::Observer)
          ordinary.push_back(function);
      });
  SmallVector<PreparedOrdinaryNativeFunction> ordinaryFunctions;
  ordinaryFunctions.reserve(ordinary.size());
  for (sim::SimFuncOp function : ordinary) {
    FailureOr<PreparedOrdinaryNativeFunction> prepared =
        prepareOrdinaryFunction(function);
    if (failed(prepared))
      return failure();
    ordinaryFunctions.push_back(std::move(*prepared));
  }
  markTiming("ordinary function preparation");
  {
    SymbolTableCollection spawnSymbols;
    for (PreparedOrdinaryNativeFunction &function : ordinaryFunctions)
      detail::materializeNativeSpawnBatches(function.body, &spawnSymbols);
  }
  if (failed(failableParallelForEach(
          context, ordinaryFunctions,
          [&](PreparedOrdinaryNativeFunction &function) {
            return lowerPreparedOrdinaryFunction(function);
          })))
    return failure();
  markTiming("ordinary function body lowering");
  // Runtime status checks can make an ordinary direct body return i32 while
  // its wrapper was formed against the pre-runtime void signature. Reconcile
  // the explicitly tagged private call after every ordinary signature is
  // final, and propagate the cold-path status through the wrapper.
  SmallVector<schedule::NativeExecuteOp> directCalls;
  module.walk(
      [&](schedule::NativeExecuteOp call) { directCalls.push_back(call); });
  SymbolTableCollection directCallSymbols;
  for (auto call : directCalls) {
    auto callee = directCallSymbols.lookupNearestSymbolFrom<func::FuncOp>(
        call, call.getCalleeAttr());
    if (!callee)
      return call.emitError("scheduled body has no prepared native function");
    TypeRange results = callee.getFunctionType().getResults();
    bool changedStatus = call.getResultTypes() != results;
    if (changedStatus && (call.getNumResults() != 0 || results.size() != 1 ||
                          results.front() != IntegerType::get(context, 32)))
      return call.emitError("scheduled body has an unsupported status ABI");
    OpBuilder builder(call);
    auto replacement =
        func::CallOp::create(builder, call.getLoc(), callee.getSymName(),
                             results, call.getOperands());
    for (NamedAttribute attribute : call->getDiscardableAttrs())
      if (attribute.getName() != call.getCalleeAttrName() &&
          attribute.getName() != call.getStatusResultAttrName())
        replacement->setAttr(attribute.getName(), attribute.getValue());
    if (changedStatus) {
      LLVM::ReturnOp returnOp;
      auto wrapper = call->getParentOfType<LLVM::LLVMFuncOp>();
      if (wrapper)
        wrapper.walk([&](LLVM::ReturnOp candidate) { returnOp = candidate; });
      if (!returnOp || returnOp.getNumOperands() != 1)
        return call.emitError("scheduled wrapper has no status return");
      returnOp->setOperand(0, replacement.getResult(0));
    } else {
      call->replaceAllUsesWith(replacement.getResults());
    }
    call.erase();
  }
  if (failed(materializeManagedMethodThunks(module, dataLayout)))
    return failure();
  markTiming("managed method thunks");

  // The Schedule pass has already selected each shared implementation. IEEE
  // 1800-2023 4.9.1, 4.9.6 and 9.4.2 require the original initial activation,
  // source-change wait and update events; only executable code is shared.
  SmallVector<PreparedSuspendableProcess, 0> transferKernels;
  llvm::StringMap<LLVM::LLVMFuncOp> transferBodies;
  for (auto &[op, frame] : transferKernelFrames) {
    auto function = cast<sim::SimFuncOp>(op);
    std::string name = function.getSymName().str();
    auto prepared = prepareSuspendableProcess(function, *frame, false,
                                              tableProcesses.lookup(op));
    if (failed(prepared) || !prepared->tableProcess)
      return module.emitError("selected transfer kernel lost its table ABI");
    prepared->ramp->setAttr(
        "passthrough",
        Builder(context).getArrayAttr({StringAttr::get(context, "noinline")}));
    transferBodies[name] = prepared->ramp;
    transferKernels.push_back(std::move(*prepared));
  }
  DenseMap<Operation *, LLVM::LLVMFuncOp> transferBindings;
  SymbolTableCollection transferSymbols;
  SmallVector<Operation *> consumedTransferPlans;
  for (auto activation : module.getOps<schedule::TransferActivationOp>()) {
    consumedTransferPlans.push_back(activation);
    auto kernel = activation.getKernelAttr();
    auto actor = transferSymbols.lookupSymbolIn<sim::SimFuncOp>(
        module, activation.getActorAttr());
    auto body = kernel
                    ? transferBodies.lookup(kernel.getValue().str() + ".impl")
                    : LLVM::LLVMFuncOp{};
    if (!actor || (kernel && !body) ||
        !transferBindings.try_emplace(actor, body).second)
      return activation.emitError("invalid selected transfer implementation");
  }
  for (auto kernel : module.getOps<schedule::TransferKernelOp>())
    consumedTransferPlans.push_back(kernel);
  for (Operation *op : consumedTransferPlans)
    op->erase();

  SmallVector<std::pair<sim::SimFuncOp, SimulationProcessFrameAnalysis *>>
      processFunctions;
  processFunctions.reserve(analyses.size());
  for (auto &entry : analyses) {
    auto function = dyn_cast_if_present<sim::SimFuncOp>(entry.first);
    if (!function)
      return failure();
    processFunctions.emplace_back(function, entry.second.get());
  }
  llvm::sort(processFunctions, [](auto left, auto right) {
    return left.first.getSymName() < right.first.getSymName();
  });

  SmallVector<PreparedPlainNativeProcess> plainProcesses;
  SmallVector<PreparedSuspendableProcess, 0> suspendableProcesses;
  SmallVector<PreparedSuspendableProcess, 0> transferProcesses;
  // The coordinator owns these activations. A virtual owner starts at its
  // wait. A readable owner keeps its ordinary entry and frame for callbacks,
  // and can run that entry or a fallback activation through retained bytecode.
  // A shared native transfer kernel already supplies a compact Tier-2 body.
  SmallVector<std::pair<sim::SimFuncOp, SimulationProcessFrameAnalysis *>>
      bytecodeOwners;
  unsigned virtualOwnerCount = 0;
  for (auto [function, analysis] : processFunctions) {
    bool virtualOwner = native::has<native::VirtualOwner>(function);
    if (virtualOwner ||
        (evalScheduler && bytecodeFallbackOwners.contains(function) &&
         !transferBindings.lookup(function))) {
      bytecodeOwners.emplace_back(function, analysis);
      virtualOwnerCount += virtualOwner;
      continue;
    }
    if (analysis->getSuspensions().empty()) {
      FailureOr<PreparedPlainNativeProcess> prepared =
          preparePlainNativeProcess(function, *analysis);
      if (failed(prepared))
        return failure();
      plainProcesses.push_back(std::move(*prepared));
      continue;
    }
    auto selectedTransfer = transferBindings.lookup(function);
    bool useTable = tableProcesses.contains(function) &&
                    (!copyActivations.contains(function) ||
                     transferBindings.contains(function));
    FailureOr<PreparedSuspendableProcess> prepared = prepareSuspendableProcess(
        function, *analysis, copyActivations.contains(function),
        useTable ? std::optional<detail::NativeTableProcess>(
                       tableProcesses.lookup(function))
                 : std::nullopt);
    if (failed(prepared))
      return failure();
    if (selectedTransfer) {
      if (!prepared->tableProcess)
        return module.emitError(
            "selected transfer activation lost its table ABI");
      prepared->ramp.erase();
      prepared->ramp = selectedTransfer;
      transferProcesses.push_back(std::move(*prepared));
      continue;
    }
    suspendableProcesses.push_back(std::move(*prepared));
  }
  markTiming("process body preparation");
  if (detailedTiming)
    llvm::errs() << "talos native table processes: "
                 << llvm::count_if(suspendableProcesses,
                                   [](const auto &process) {
                                     return process.tableProcess.has_value();
                                   })
                 << '\n';
  // Batches introduce module-level capture globals. Create them before the
  // parallel workers, which may only mutate their own process bodies.
  SymbolTableCollection spawnSymbols;
  for (PreparedPlainNativeProcess &process : plainProcesses)
    detail::materializeNativeSpawnBatches(process.body, &spawnSymbols);
  for (PreparedSuspendableProcess &process : suspendableProcesses)
    detail::materializeNativeSpawnBatches(process.ramp, &spawnSymbols);
  bool needsCoroutine =
      llvm::any_of(suspendableProcesses, [](const auto &process) {
        return !process.directActivation;
      });
  if ((!plainProcesses.empty() || !suspendableProcesses.empty() ||
       !transferProcesses.empty()) &&
      failed(detail::materializeSharedNativeWrappers(module, needsCoroutine)))
    return failure();
  markTiming("shared process support materialization");
  if (failed(failableParallelForEach(
          context, plainProcesses, [&](PreparedPlainNativeProcess &process) {
            return lowerPreparedPlainNativeProcess(process);
          })))
    return failure();
  markTiming("plain process body lowering");
  if (failed(failableParallelForEach(context, suspendableProcesses,
                                     [&](PreparedSuspendableProcess &process) {
                                       return lowerPreparedSuspendableProcess(
                                           process);
                                     })))
    return failure();
  markTiming("suspendable process body lowering");
  if (failed(failableParallelForEach(
          context, transferKernels, [&](PreparedSuspendableProcess &process) {
            return lowerPreparedSuspendableProcess(process);
          })))
    return failure();
  if (detailedTiming)
    llvm::errs() << "talos scheduled transfer kernels: "
                 << transferKernels.size() << " for "
                 << transferProcesses.size() << " activations\n";
  markTiming("scheduled transfer kernel materialization");
  // Finalization queries only embedded-design symbols: execution/bytecode
  // entries and the descriptor declarations each process replaces. Their
  // identities are already frozen; later wrappers and frame descriptors
  // introduce different symbols, so all processes share this snapshot and
  // erase replaced declarations through it.
  SymbolTable embeddedSymbols(module);
  for (PreparedPlainNativeProcess &process : plainProcesses)
    if (failed(finishPreparedPlainNativeProcess(process, embeddedSymbols)))
      return failure();
  markTiming("plain process finalization");
  if (!transferProcesses.empty() ||
      llvm::any_of(suspendableProcesses,
                   [](const PreparedSuspendableProcess &process) {
                     return process.tableProcess.has_value();
                   }))
    declareTableProcessRuntimeABI(module);
  for (PreparedSuspendableProcess &process : suspendableProcesses)
    if (failed(finishPreparedSuspendableProcess(process, embeddedSymbols)))
      return failure();
  for (PreparedSuspendableProcess &process : transferProcesses)
    if (failed(finishPreparedSuspendableProcess(process, embeddedSymbols)))
      return failure();
  for (auto [function, analysis] : bytecodeOwners) {
    std::string baseName = function.getSymName().str();
    uint64_t stableID = function.getCodeUnitId().value_or(
        detail::stableProcessID(baseName) &
        static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
    if (failed(makeProcessDescriptor(
            module, embeddedSymbols, function.getLoc(), baseName, stableID,
            *analysis, native::has<native::Unmanaged>(function),
            /*usesCoroutine=*/false, /*tableProcess=*/false,
            /*bytecodeFallbackOnly=*/true)))
      return failure();
    if (embeddedSymbols.lookup(function.getSymName()) == function)
      embeddedSymbols.erase(function);
    else
      function.erase();
  }
  markTiming("suspendable process finalization");
  if (detailedTiming)
    llvm::errs() << "talos virtual owners without native bodies: "
                 << virtualOwnerCount << '\n';

  SmallVector<sim::SimDesignOp> designs =
      analysis::collectInWalkOrder<sim::SimDesignOp>(module);
  SymbolTable flattenedSymbols(module);
  for (sim::SimDesignOp design : designs) {
    SmallVector<Operation *> nested;
    for (Operation &operation : design.getBody().front())
      nested.push_back(&operation);
    for (Operation *operation : nested) {
      if (auto function = dyn_cast<LLVM::LLVMFuncOp>(operation)) {
        if (function.isExternal() &&
            flattenedSymbols.lookup(function.getSymName())) {
          function.erase();
          continue;
        }
      } else if (auto global = dyn_cast<LLVM::GlobalOp>(operation)) {
        if (global.getInitializerRegion().empty() && !global.getValue() &&
            flattenedSymbols.lookup(global.getSymName())) {
          global.erase();
          continue;
        }
      }
      if (isa<sim::SimVPIDefinitionDeclOp, sim::SimVPIDefinitionBindingOp,
              sim::SimVPIDefinitionMemberDeclOp,
              sim::SimVPIDefinitionTypeDefaultOp,
              sim::SimVPIDefinitionSpecializationDeclOp,
              sim::SimVPIDefinitionMemberSpecializationOp,
              sim::SimVPIDefinitionMemberInstanceBindingOp,
              sim::SimVPIDefinitionMemberInstanceRelationOp,
              sim::SimScopeDeclOp, sim::SimCodeUnitDeclOp,
              sim::SimStatementDeclOp, sim::SimStatementSiteDeclOp,
              sim::SimVPIStatementRelationDeclOp, sim::SimVPIRelationDeclOp,
              sim::SimVPINetIdentityDeclOp, sim::SimStorageDeclOp,
              sim::SimNetDeclOp, sim::SimDriverDeclOp, sim::SimPortDeclOp,
              sim::SimNetConnectDeclOp, sim::SimPassSwitchDeclOp,
              sim::SimClassDeclOp, sim::SimCovergroupDeclOp,
              sim::SimVPIObjectAnchorOp, sim::SimVPINettypeDeclOp,
              sim::SimVPITypespecDeclOp, sim::SimVPIUnresolvedTypeAliasDeclOp,
              sim::SimVPILexicalClassTypespecDeclOp,
              sim::SimVPIClassExtendsDeclOp,
              sim::SimVPIClassParameterAssignDeclOp, sim::SimVPIBoxTypeDeclOp,
              sim::SimVPIEnumConstDeclOp, sim::SimVPIClassMemberDeclOp,
              sim::SimVPIEventBindingOp, sim::SimVPIThreadOriginBindingOp,
              sim::SimVPICallDeclOp, sim::SimVPICodeUnitScopeBindingOp,
              sim::SimVPIInitializerBindingOp,
              sim::SimVPITerminalDriverBindingOp, sim::SimVPIExpressionDeclOp,
              sim::SimVPIClassCallDispatchOp, sim::SimVPILocalDeclOp,
              sim::SimVPIForeachDeclOp, sim::SimVPIStaticLocalBindingOp,
              sim::SimVPICallableDeclOp, sim::SimVPIInterfaceMemberDeclOp,
              sim::SimVPIInterfaceInstanceBindingOp,
              sim::SimVPIInterfaceCallDispatchOp, sim::SimClassFieldDeclOp,
              schedule::NativeMethodOp, sim::SimRandomConstraintTemplateOp>(
              operation)) {
        operation->erase();
        continue;
      }
      operation->moveBefore(design);
      if (auto symbol = dyn_cast<SymbolOpInterface>(operation)) {
        // Qualified wrapper calls have become flat calls in this module.
        if (symbol.isNested())
          symbol.setPrivate();
        if (!flattenedSymbols.lookup(symbol.getName()))
          flattenedSymbols.insert(operation);
      }
    }
    flattenedSymbols.remove(design);
    design.erase();
  }
  markTiming("design symbol flattening");

  if (deferSpawnBodies) {
    // IEEE 1800-2023 4.5/4.6, 9.2: retain every scheduled process and its
    // startup order. Only scalar adapters replaced by batch rows are omitted.
    auto uses = detail::collectNativeSymbolUses(module.getContext(),
                                                {&module.getBodyRegion()});
    llvm::DenseSet<StringAttr> referenced;
    if (uses)
      for (const SymbolTable::SymbolUse &use : *uses)
        referenced.insert(use.getSymbolRef().getRootReference());
    size_t omitted = 0;
    llvm::erase_if(spawnHelpers, [&](auto &pending) {
      if (uses && !referenced.contains(pending.first.getSymNameAttr())) {
        pending.first.erase();
        ++omitted;
        return true;
      }
      return false;
    });
    if (failed(
            failableParallelForEach(context, spawnHelpers, [](auto &pending) {
              return detail::makeProcessSpawnBody(pending.first,
                                                  *pending.second);
            })))
      return failure();
    if (detailedTiming)
      llvm::errs() << "talos native spawn bodies: emitted="
                   << spawnHelpers.size() << " omitted=" << omitted << '\n';
  }
  markTiming("scalar spawn body materialization");

  SmallVector<schedule::NativeTimeOp> times =
      analysis::collectInWalkOrder<schedule::NativeTimeOp>(module);
  for (auto time : times) {
    if (time.getTime().getType() != time.getResult().getType())
      return time.emitError("native time was not converted");
    time.getResult().replaceAllUsesWith(time.getTime());
    time.erase();
  }
  SmallVector<schedule::NativeContextOp> projections =
      analysis::collectInWalkOrder<schedule::NativeContextOp>(module);
  for (auto projection : projections) {
    if (projection.getExecutionContext().getType() != projection.getResult().getType())
      return projection.emitError("native function context was not converted");
    projection.getResult().replaceAllUsesWith(projection.getExecutionContext());
    projection.erase();
  }
  return success();
}

} // namespace detail
namespace {
/// Canonical physical coverage, retaining gaps and partial boundary bits.
/// Both kinds of promotion certificate describe only unknown-plane reads.
DenseI64ArrayAttr canonicalPromotionCoverage(DenseI64ArrayAttr ranges) {
  auto encoded = ranges.asArrayRef();
  if (encoded.size() % 2)
    return {};
  SmallVector<std::pair<int64_t, int64_t>> intervals;
  for (size_t index = 0; index < encoded.size(); index += 2) {
    int64_t begin = encoded[index], width = encoded[index + 1];
    if (begin < 0 || width <= 0 || width > INT64_MAX - begin)
      return {};
    intervals.emplace_back(begin, begin + width);
  }
  llvm::sort(intervals);
  SmallVector<int64_t> merged;
  for (auto [begin, end] : intervals) {
    if (!merged.empty() && begin <= merged[merged.size() - 2] + merged.back())
      merged.back() = std::max(merged.back(), end - merged[merged.size() - 2]);
    else {
      merged.push_back(begin);
      merged.push_back(end - begin);
    }
  }
  return DenseI64ArrayAttr::get(ranges.getContext(), merged);
}

/// Whether `first` and `second` are the same constant.
static bool isSameConstant(Value first, Value second) {
  Operation *lhs = first.getDefiningOp(), *rhs = second.getDefiningOp();
  return lhs && rhs && lhs->getNumResults() == 1 &&
         lhs->hasTrait<OpTrait::ConstantLike>() &&
         OperationEquivalence::isEquivalentTo(
             lhs, rhs, OperationEquivalence::IgnoreLocations);
}

/// Compares two continuations from a dispatcher call through the blocks
/// entered only by that path. Stop where the paths meet.
class EqualContinuations {
public:
  EqualContinuations(LLVM::CallOp first, LLVM::CallOp second)
      : first(first), second(second) {}

  void join(Region &discarded) {
    if (first->getBlock() == second->getBlock() || !compare(first, second) ||
        original.hasExternalUses() || duplicate.hasExternalUses())
      return;
    Block *origin = first->getBlock();
    Block *shared = origin->splitBlock(first);
    // A constant next to the first call need not dominate the second path.
    // Copy it into the shared blocks, also where the first call uses it.
    for (OpOperand *operand : constants) {
      OpBuilder builder(operand->getOwner());
      operand->set(
          builder.clone(*operand->get().getDefiningOp())->getResult(0));
    }
    Block *other = second->getBlock();
    duplicate.blocks.push_back(other->splitBlock(second));
    for (Block *block : {origin, other}) {
      OpBuilder builder = OpBuilder::atBlockEnd(block);
      LLVM::BrOp::create(builder, first.getLoc(), ValueRange{}, shared);
    }
    // Keep all indexed calls alive until the last comparison, even calls of
    // other dispatchers in the suffix or its successors.
    for (Block *block : duplicate.blocks) {
      block->dropAllReferences();
      block->moveBefore(&discarded, discarded.end());
    }
  }

private:
  struct Path {
    llvm::SmallPtrSet<Operation *, 16> operations;
    SmallVector<Block *> blocks;

    // Neither path may export a definition except through a branch operand.
    // The duplicate disappears. In a loop, entering the original again can
    // replace a value that a later use expects from an earlier iteration.
    bool hasExternalUses() const {
      auto escapes = [&](Value value) {
        return llvm::any_of(value.getUsers(), [&](Operation *user) {
          return !operations.contains(user);
        });
      };
      for (Operation *operation : operations)
        if (llvm::any_of(operation->getResults(), escapes))
          return true;
      for (Block *block : blocks)
        if (llvm::any_of(block->getArguments(), escapes))
          return true;
      return false;
    }

    Operation *skipConstants(Operation *op) {
      while (op && op->hasTrait<OpTrait::ConstantLike>()) {
        operations.insert(op);
        op = op->getNextNode();
      }
      return op;
    }
  };

  bool compare(Operation *lhs, Operation *rhs) {
    auto same = [&](Value left, Value right) {
      return success(left == right || equal.lookup(right) == left ||
                     isSameConstant(left, right));
    };
    for (;; lhs = lhs->getNextNode(), rhs = rhs->getNextNode()) {
      lhs = original.skipConstants(lhs);
      rhs = duplicate.skipConstants(rhs);
      if (!lhs || !rhs)
        return !lhs && !rhs;
      if (lhs->getNumRegions() ||
          lhs->getNumSuccessors() != rhs->getNumSuccessors() ||
          !OperationEquivalence::isEquivalentTo(
              lhs, rhs, same,
              [&](Value left, Value right) { equal[right] = left; },
              OperationEquivalence::IgnoreLocations |
                  OperationEquivalence::IgnoreCommutativity))
        return false;
      original.operations.insert(lhs);
      duplicate.operations.insert(rhs);
      for (auto [left, right] :
           llvm::zip_equal(lhs->getOpOperands(), rhs->getOperands()))
        if (left.get() != right && equal.lookup(right) != left.get())
          constants.push_back(&left);
      for (auto [left, right] :
           llvm::zip_equal(lhs->getSuccessors(), rhs->getSuccessors())) {
        if (left == right)
          continue;
        auto isStart = [&](Block *block) {
          return block == first->getBlock() || block == second->getBlock();
        };
        if (isStart(left) || isStart(right) || !left->getSinglePredecessor() ||
            !right->getSinglePredecessor() ||
            left->getArgumentTypes() != right->getArgumentTypes())
          return false;
        original.blocks.push_back(left);
        duplicate.blocks.push_back(right);
        for (auto [source, copy] :
             llvm::zip_equal(left->getArguments(), right->getArguments()))
          equal[copy] = source;
        if (!compare(&left->front(), &right->front()))
          return false;
      }
    }
  }

  LLVM::CallOp first, second;
  Path original, duplicate;
  /// The value of the first path for each one of the second.
  DenseMap<Value, Value> equal;
  SmallVector<OpOperand *> constants;
};

/// Gives the calls of each route dispatcher in a function one common
/// continuation where they had equal ones. An owner's four-state and two-state
/// branches both enter the dispatcher of a path-guarded route, which chooses
/// the value domain itself; it is inlined, with the bodies that it selects, at
/// each call.
static void joinRouteDispatcherCalls(ModuleOp module,
                                     const llvm::StringSet<> &dispatchers) {
  for (auto function : module.getOps<LLVM::LLVMFuncOp>()) {
    llvm::MapVector<StringRef, SmallVector<LLVM::CallOp>> calls;
    for (LLVM::CallOp call : function.getBody().getOps<LLVM::CallOp>())
      if (auto callee = call.getCallee();
          callee && dispatchers.contains(*callee))
        calls[*callee].push_back(call);

    Region discarded;
    for (auto &[callee, sites] : calls)
      for (auto [index, first] : llvm::enumerate(sites)) {
        if (first->getParentRegion() == &discarded)
          continue;
        for (LLVM::CallOp second : llvm::drop_begin(sites, index + 1))
          if (second->getParentRegion() != &discarded)
            EqualContinuations(first, second).join(discarded);
      }
  }
}

LogicalResult materializeEvalFunctionRoutes(ModuleOp module) {
  // Variants are prepared before the final coordinator eligibility proof.
  // A declined plan has no generated callers or same-slot resume target.
  if (!::talos::schedule::has<::talos::schedule::Field::EvalGenerated>(
          module)) {
    ::talos::schedule::remove<::talos::schedule::Field::EvalPathProbeRoutes>(
        module);
    ::talos::schedule::remove<schedule::metadata::evalCheckpointRoutes>(module);
    return success();
  }
  // Input bodies and plan globals are stable during route materialization.
  // Index them once; newly generated route helpers are held by direct handles.
  SymbolTable inputSymbols(module);
  llvm::StringMap<std::string> pathKnownProbes;
  llvm::StringMap<std::string> checkpointPathProbes;
  llvm::StringMap<std::pair<uint32_t, uint32_t>> checkpointOwners;
  if (ArrayAttr mappings =
          ::talos::schedule::get<::talos::schedule::Field::EvalPathProbeRoutes>(
              module)) {
    for (Attribute mappingAttr : mappings) {
      auto mapping = dyn_cast<schedule::PathProbeRouteAttr>(mappingAttr);
      auto twoState = mapping ? mapping.getTwoState() : FlatSymbolRefAttr{};
      auto probe = mapping ? mapping.getProbe() : FlatSymbolRefAttr{};
      auto checkpointProbe =
          mapping ? mapping.getCheckpointProbe() : FlatSymbolRefAttr{};
      if (!twoState || !probe || !checkpointProbe)
        return module.emitError("has malformed eval path-probe route"),
               failure();
      pathKnownProbes[twoState.getValue()] = probe.getValue().str();
      checkpointPathProbes[twoState.getValue()] =
          checkpointProbe.getValue().str();
    }
    ::talos::schedule::remove<::talos::schedule::Field::EvalPathProbeRoutes>(
        module);
  }
  if (ArrayAttr mappings =
          ::talos::schedule::get<schedule::metadata::evalCheckpointRoutes>(
              module)) {
    for (Attribute mappingAttr : mappings) {
      auto mapping = dyn_cast<schedule::CheckpointRouteAttr>(mappingAttr);
      auto fourState = mapping ? mapping.getFourState() : FlatSymbolRefAttr{};
      auto actor = mapping ? mapping.getActor() : IntegerAttr{};
      auto continuation = mapping ? mapping.getContinuation() : IntegerAttr{};
      if (!fourState || !actor || actor.getUInt() > UINT32_MAX ||
          !continuation || continuation.getUInt() == 0 ||
          continuation.getUInt() > UINT32_MAX)
        return module.emitError("has malformed eval checkpoint route"),
               failure();
      std::pair owner{static_cast<uint32_t>(actor.getUInt()),
                      static_cast<uint32_t>(continuation.getUInt())};
      auto [entry, inserted] =
          checkpointOwners.try_emplace(fourState.getValue(), owner);
      if (!inserted && entry->second != owner)
        return module.emitError("eval checkpoint route has multiple owners"),
               failure();
    }
    ::talos::schedule::remove<schedule::metadata::evalCheckpointRoutes>(module);
  }
  struct Route {
    LLVM::LLVMFuncOp fourState;
    LLVM::LLVMFuncOp twoState;
    LLVM::LLVMFuncOp pathKnownProbe;
    LLVM::LLVMFuncOp checkpointPathProbe;
    LLVM::LLVMFuncOp dispatcher;
    LLVM::LLVMFuncOp fourStateFallback;
    LLVM::LLVMFuncOp checkpointFallback;
    LLVM::LLVMFuncOp checkpointBody;
    DenseI64ArrayAttr ranges;
    bool independentEntry = false;
    std::optional<uint32_t> checkpointActor;
    std::optional<uint32_t> checkpointContinuation;
    std::string selectorName;
    std::string dispatcherName;
    std::string fourStateFallbackName;
    std::string checkpointBodyName;
    std::optional<uint64_t> sharedKernel;
    uint64_t pendingBit = 0;
  };
  SmallVector<Route, 0> routes;
  bool routeError = false;
  ::talos::detail::walkNativeFunctions<
      LLVM::LLVMFuncOp>(module, [&](LLVM::LLVMFuncOp function) {
    auto source =
        ::talos::schedule::get<::talos::schedule::Field::EvalFourStateSource>(
            function);
    auto ranges = ::talos::schedule::get<
        ::talos::schedule::Field::EvalLocalPromotionRanges>(function);
    if (!source || !ranges)
      return;
    if (!::talos::schedule::has<::talos::schedule::Field::EvalSelectedTwoState>(
            function))
      return;
    LLVM::LLVMFuncOp fourState =
        inputSymbols.lookup<LLVM::LLVMFuncOp>(source.getValue());
    if (!fourState || fourState.getFunctionType() != function.getFunctionType())
      return;
    LLVM::LLVMFuncOp pathKnownProbe;
    LLVM::LLVMFuncOp checkpointPathProbe;
    auto probeName = pathKnownProbes.find(function.getSymName());
    if (probeName != pathKnownProbes.end()) {
      pathKnownProbe = inputSymbols.lookup<LLVM::LLVMFuncOp>(probeName->second);
      if (!pathKnownProbe) {
        function.emitError("has no lowered path-known probe ")
            << probeName->second;
        routeError = true;
        return;
      }
      auto checkpointProbeName =
          checkpointPathProbes.find(function.getSymName());
      if (checkpointProbeName == checkpointPathProbes.end() ||
          !(checkpointPathProbe = inputSymbols.lookup<LLVM::LLVMFuncOp>(
                checkpointProbeName->second))) {
        function.emitError("has no lowered checkpoint path probe");
        routeError = true;
        return;
      }
    }
    size_t routeIndex = routes.size();
    std::optional<uint32_t> checkpointActor;
    std::optional<uint32_t> checkpointContinuation;
    if (pathKnownProbe &&
        !::talos::schedule::has<schedule::Field::EvalInfallible>(function)) {
      auto owner = checkpointOwners.find(fourState.getSymName());
      if (owner == checkpointOwners.end()) {
        function.emitError("path-sensitive checkpoint route ")
            << fourState.getSymName() << " has no exact actor owner";
        routeError = true;
        return;
      }
      checkpointActor = owner->second.first;
      checkpointContinuation = owner->second.second;
    }
    routes.push_back(
        {fourState,
         function,
         pathKnownProbe,
         checkpointPathProbe,
         {},
         {},
         {},
         {},
         ranges,
         ::talos::schedule::has<
             ::talos::schedule::Field::EvalConditionallyTwoState>(function),
         checkpointActor,
         checkpointContinuation,
         (Twine("__talos_eval_selected_variant_v1_") + Twine(routeIndex)).str(),
         (Twine("__talos_eval_path_dispatch_v1_") + Twine(routeIndex)).str(),
         (Twine("__talos_eval_four_state_fallback_v1_") + Twine(routeIndex))
             .str(),
         (Twine("__talos_eval_checkpoint_body_v1_") + Twine(routeIndex)).str(),
         {}});
  });
  if (routeError)
    return failure();
  if (routes.empty())
    return success();

  // An inductive proof without a range holds in every state: the body reads
  // and writes only two-state variables (IEEE 1800-2023 6.3.1, 6.11.2). Its
  // two-state copy then stands for the original everywhere, and no route
  // chooses between them.
  auto alwaysKnown = [](const Route &route) {
    return route.independentEntry && route.ranges.empty();
  };
  llvm::StringMap<StringRef> replacedBodies;
  DenseSet<Operation *> replacedSources;
  for (Route &route : routes) {
    if (!alwaysKnown(route))
      continue;
    replacedSources.insert(route.fourState);
    // A route to a checkpoint stays, with one body for its other paths.
    if (!route.pathKnownProbe ||
        schedule::has<schedule::Field::EvalInfallible>(route.twoState))
      replacedBodies.try_emplace(route.fourState.getSymName(),
                                 route.twoState.getSymName());
  }
  if (!replacedBodies.empty()) {
    module.walk([&](LLVM::CallOp call) {
      if (auto callee = call.getCallee())
        if (auto found = replacedBodies.find(*callee);
            found != replacedBodies.end())
          call.setCallee(found->second);
    });
    llvm::erase_if(routes, [&](Route &route) {
      return replacedBodies.contains(route.fourState.getSymName());
    });
  }
  // Bodies that no code can enter any more.
  llvm::scope_exit eraseReplacedSources([&] {
    if (replacedSources.empty())
      return;
    auto keep = [&](StringRef name) {
      if (auto function = inputSymbols.lookup<LLVM::LLVMFuncOp>(name))
        replacedSources.erase(function);
    };
    module.walk([&](Operation *operation) {
      if (auto address = dyn_cast<LLVM::AddressOfOp>(operation))
        return keep(address.getGlobalName());
      auto call = dyn_cast<LLVM::CallOp>(operation);
      if (!call)
        return;
      if (call.getCallee())
        keep(*call.getCallee());
      if (auto allowed =
              schedule::get<schedule::Field::EvalAllowedCallees>(call))
        for (Attribute attribute : allowed)
          if (auto target = dyn_cast<FlatSymbolRefAttr>(attribute))
            keep(target.getValue());
    });
    for (Operation *source : replacedSources)
      source->erase();
  });
  if (routes.empty())
    return success();

  auto isContextImport = [](LLVM::CallOp call) {
    return callsNativeRuntime(call, NativeRuntimeEntry::ImportCall) ||
           callsNativeRuntime(call, NativeRuntimeEntry::ImportCallGuarded);
  };
  DenseSet<Operation *> contextImportCallers;
  // A context import needs its caller's process even in an executable
  // with no VPI application (IEEE 1800-2023 35.5.3).
  {
    SmallVector<LLVM::LLVMFuncOp> pending;
    module.walk([&](LLVM::CallOp call) {
      if (isContextImport(call))
        if (auto caller = call->getParentOfType<LLVM::LLVMFuncOp>())
          pending.push_back(caller);
    });
    if (!pending.empty()) {
      DenseMap<Operation *, SmallVector<LLVM::LLVMFuncOp>> callers;
      module.walk([&](LLVM::CallOp call) {
        auto caller = call->getParentOfType<LLVM::LLVMFuncOp>();
        if (!caller)
          return;
        auto recordCaller = [&](StringRef name) {
          if (auto callee = inputSymbols.lookup<LLVM::LLVMFuncOp>(name);
              callee && !callee.isExternal())
            callers[callee].push_back(caller);
        };
        if (auto name = call.getCallee()) {
          recordCaller(*name);
        } else if (auto allowed =
                       schedule::get<schedule::Field::EvalAllowedCallees>(call)) {
          // The eval verifier requires a closed target set for an indirect call.
          for (Attribute attribute : allowed)
            if (auto target = dyn_cast<FlatSymbolRefAttr>(attribute))
              recordCaller(target.getValue());
        }
      });
      while (!pending.empty()) {
        auto caller = pending.pop_back_val();
        if (contextImportCallers.insert(caller).second)
          llvm::append_range(pending, callers.lookup(caller));
      }
    }
  }

  LLVM::LLVMFuncOp run =
      inputSymbols.lookup<LLVM::LLVMFuncOp>("__talos_aot_schedule_run_v1");
  if (!run || run.empty())
    return module.emitError("eval function routes have no AOT run wrapper");
  LLVM::CallOp prepare;
  LLVM::CallOp eventDrivenRun;
  run.walk([&](LLVM::CallOp call) {
    if (!call.getCallee())
      return;
    if (callsNativeRuntime(call,
                           NativeRuntimeEntry::SchedulerPreparePeriodicAot))
      prepare = call;
    else if (callsNativeRuntime(call, NativeRuntimeEntry::SchedulerRunAotNodes))
      eventDrivenRun = call;
  });
  if (!prepare && !eventDrivenRun) {
    auto scheduler =
        ::talos::schedule::get<::talos::schedule::Field::NativeScheduler>(
            module);
    if ((scheduler &&
         scheduler.getValue() == schedule::NativeSchedulerMode::Auto) ||
        ::talos::schedule::has<evalRuntimeNBAFallbackAttr>(module)) {
      ::talos::schedule::remove<evalRuntimeNBAFallbackAttr>(module);
      return success();
    }
    return run.emitError("eval function routes have no Tier-2 handoff");
  }
  // Periodic wrappers also contain a Tier-2 node-loop fallback. The presence
  // of that fallback does not change their periodic promotion contract.
  bool clocklessEval = !prepare && static_cast<bool>(eventDrivenRun);

  MLIRContext *context = module.getContext();
  OpBuilder builder(context);
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i8 = builder.getI8Type();
  Type i64 = builder.getI64Type();
  constexpr schedule::EvalMask routePendingMask =
      schedule::EvalMask::RoutePromotionPending;
  const StringRef routePromotionPendingName =
      schedule::getEvalMaskGlobalName(routePendingMask);
  constexpr StringLiteral routePromotionDirtyName =
      "__talos_eval_route_promotion_dirty_v1";
  constexpr StringLiteral routePromotionScanName =
      "__talos_eval_route_promotion_scan_v1";
  constexpr StringLiteral routePromotionBoundaryName =
      "__talos_eval_route_promotion_boundary_v1";
  auto hasPersistentSelector = [](const Route &route) {
    return !route.pathKnownProbe ||
           (route.independentEntry &&
            ::talos::schedule::has<schedule::Field::EvalInfallible>(
                route.twoState));
  };
  // IEEE 1800-2023 6.3.1, 6.8: knownness depends on these exact physical
  // bits, not the identity of the consumer. Share an existing owner proof
  // only when its complete coverage equals the route's coverage. The owner
  // already revokes its latch at every X/Z publication, including VPI writes
  // (38.34).
  // Readiness performs a fresh scan if necessary, so a route may use this
  // proof before the corresponding scheduled owner has ever executed.
  DenseMap<Attribute, uint64_t> kernelProofs;
  if (auto latches = inputSymbols.lookup<LLVM::GlobalOp>(
          "__talos_eval_kernel_promotion_latched_v1"))
    if (auto dependencies = ::talos::schedule::get<
            ::talos::schedule::Field::EvalKernelProofDependencies>(latches))
      for (Attribute attr : dependencies) {
        auto dependency = cast<schedule::KernelProofDependencyAttr>(attr);
        if (auto coverage = canonicalPromotionCoverage(dependency.getRanges()))
          kernelProofs.try_emplace(coverage, dependency.getLatch().getUInt());
      }
  SmallVector<Route *> independentRoutes;
  size_t sharedCount = 0;
  for (Route &route : routes) {
    if (!hasPersistentSelector(route))
      continue;
    auto coverage = canonicalPromotionCoverage(route.ranges);
    auto found = coverage ? kernelProofs.find(coverage) : kernelProofs.end();
    if (found != kernelProofs.end()) {
      route.sharedKernel = found->second;
      ++sharedCount;
    } else {
      route.pendingBit = independentRoutes.size();
      independentRoutes.push_back(&route);
    }
  }
  auto hasIndependentSelector = [&](const Route &route) {
    return hasPersistentSelector(route) && !route.sharedKernel;
  };
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos eval proof sharing: shared=" << sharedCount
                 << " independent=" << independentRoutes.size() << '\n';
  const uint64_t routeWordCount =
      std::max<uint64_t>(1, (independentRoutes.size() + 63) / 64);
  auto routeKnown = [&](OpBuilder &b, Location loc,
                        const Route &route) -> Value {
    if (route.sharedKernel) {
      auto helper = inputSymbols.lookup<LLVM::LLVMFuncOp>(
          detail::conditionalKernelReadyName(*route.sharedKernel));
      auto probe =
          schedule::get<schedule::Field::EvalConditionalPromotionProbe>(
              route.fourState);
      // Equal full bit coverage shares a persistent proof. The fresh
      // conditional proof additionally belongs to this exact source's probe;
      // never apply it to another body merely sharing the same bit ranges.
      if (helper && probe &&
          probe ==
              schedule::get<schedule::Field::EvalConditionalPromotionProbe>(
                  helper))
        return LLVM::CallOp::create(b, loc, TypeRange{b.getI1Type()},
                                    helper.getSymName(), ValueRange{})
            .getResult();
      return LLVM::CallOp::create(b, loc, TypeRange{b.getI1Type()},
                                  detail::kernelPromotionReadyName,
                                  ValueRange{detail::llvmConstant(
                                      b, loc, i64, *route.sharedKernel)})
          .getResult();
    }
    Value selected = LLVM::LoadOp::create(
        b, loc, i8,
        LLVM::AddressOfOp::create(b, loc, pointer, route.selectorName), 1);
    return LLVM::ICmpOp::create(b, loc, LLVM::ICmpPredicate::ne, selected,
                                detail::llvmConstant(b, loc, i8, 0));
  };
  const bool needsRouteSummary = routeWordCount > 1;
  builder.setInsertionPointToStart(module.getBody());
  // One pending word is already its own nonempty summary. Avoid a redundant
  // dirty flag and calls to an empty scanner for small proof sets.
  if (needsRouteSummary)
    LLVM::GlobalOp::create(builder, module.getLoc(), i8, false,
                           LLVM::Linkage::Internal, routePromotionDirtyName,
                           builder.getI8IntegerAttr(1), 1);
  SmallVector<uint64_t> initialRoutePending(routeWordCount, 0);
  for (auto [index, route] : llvm::enumerate(independentRoutes))
    if (!route->ranges.empty() || route->independentEntry)
      initialRoutePending[index / 64] |= uint64_t{1} << (index % 64);
  auto pendingType = LLVM::LLVMArrayType::get(i64, routeWordCount);
  auto routePending = LLVM::GlobalOp::create(
      builder, module.getLoc(), pendingType, false, LLVM::Linkage::Internal,
      routePromotionPendingName, Attribute{}, 8);
  Block *pendingInitializer = new Block;
  routePending.getInitializerRegion().push_back(pendingInitializer);
  builder.setInsertionPointToStart(pendingInitializer);
  Value initialPending =
      LLVM::ZeroOp::create(builder, module.getLoc(), pendingType);
  for (auto [word, mask] : llvm::enumerate(initialRoutePending))
    initialPending = LLVM::InsertValueOp::create(
        builder, module.getLoc(), initialPending,
        detail::llvmConstant(builder, module.getLoc(), i64, mask),
        ArrayRef<int64_t>{static_cast<int64_t>(word)});
  LLVM::ReturnOp::create(builder, module.getLoc(), initialPending);
  auto resetRoutePending = [&](Location location) {
    for (auto [word, mask] : llvm::enumerate(initialRoutePending))
      detail::storeMaskWord(builder, location,
                            detail::llvmConstant(builder, location, i64, mask),
                            routePendingMask, word);
  };
  // IEEE 1800-2023 6.8: a variable retains its value between assignments.
  // Returning from a runtime checkpoint does not itself change knownness.
  // Plan installation invokes promotion_invalidate to seed routes and pending
  // proofs, including when a fresh context reuses this plan. Both periodic
  // and clockless runs retain that state across checkpoint re-entry; actual
  // X/Z stores still invalidate it.
  builder.setInsertionPointToStart(module.getBody());
  auto terminationRequested =
      inputSymbols.lookup<LLVM::LLVMFuncOp>(getNativeRuntimeSymbol(
          NativeRuntimeEntry::SchedulerTerminationRequested));
  if (!terminationRequested)
    terminationRequested = createNativeRuntimeDeclaration(
        builder, module.getLoc(),
        NativeRuntimeEntry::SchedulerTerminationRequested);
  LLVM::LLVMFuncOp syncCheckpointStateFunction;
  LLVM::LLVMFuncOp finishCheckpointFunction;
  LLVM::LLVMFuncOp executeCheckpointActor;
  auto fractureCheckpoints = [&](LLVM::LLVMFuncOp function, bool runsActor) {
    llvm::MapVector<Block *, Operation *> checkpointBlocks;
    function.walk([&](LLVM::CallOp call) {
      // An unrecognized call must survive for the verifier. It cannot
      // justify cutting off a path the probe may not intercept.
      // A context import can be cut only when the scheduler runs the
      // original actor with its process token (35.5.1.3, 38.36.1).
      if ((runsActor && isContextImport(call)) ||
          (isEvalCallbackCall(call, inputSymbols) &&
           !isEvalClosureRuntimeCall(call, function, module, inputSymbols)) ||
          sim::has<sim::metadata::PostponedDisplay>(call))
        checkpointBlocks.try_emplace(call->getBlock(), call.getOperation());
    });
    if (checkpointBlocks.empty())
      return success();
    for (auto [block, firstCheckpoint] : checkpointBlocks) {
      // Keep unsupported calls out of the generated closure. The route
      // probe must intercept this path before entering either body; this
      // return is a defensive failure path, not the runtime continuation.
      // With a checked copy, both probes stop at block entry. Keep
      // argument preparation (such as a diagnostic's time read) in
      // that copy alone. Its entire call closure is still verified.
      using Entry = NativeRuntimeEntry;
      if (!runsActor &&
          (callsNativeRuntime(firstCheckpoint, Entry::StringOutputFormat) ||
           callsNativeRuntime(firstCheckpoint, Entry::StringOutputFields) ||
           callsNativeRuntime(firstCheckpoint, Entry::StringScanField)))
        firstCheckpoint = &block->front();
      builder.setInsertionPoint(firstCheckpoint);
      for (Operation *operation = firstCheckpoint; operation;
           operation = operation->getNextNode())
        for (Value result : operation->getResults())
          if (!result.use_empty())
            result.replaceAllUsesWith(LLVM::PoisonOp::create(
                builder, operation->getLoc(), result.getType()));
      for (Operation *operation = firstCheckpoint; operation;) {
        Operation *next = operation->getNextNode();
        operation->erase();
        operation = next;
      }
      builder.setInsertionPointToEnd(block);
      LLVM::ReturnOp::create(builder, function.getLoc(),
                             detail::llvmConstant(builder, function.getLoc(),
                                                  builder.getI32Type(),
                                                  TALOS_RT_INVALID_ROUTE));
    }
    IRRewriter rewriter(context);
    (void)eraseUnreachableBlocks(rewriter, function.getBody());
    return success();
  };
  // Publish route symbols in source order. Checkpoint source copies and
  // source-body fracture happen here, before any worker reads those bodies.
  // Each worker then owns only the already-declared helpers for one route.
  for (Route &route : routes) {
    auto declareHelper = [&](LLVM::LLVMFuncOp source, StringRef name) {
      builder.setInsertionPointToEnd(module.getBody());
      auto helper = LLVM::LLVMFuncOp::create(builder, source.getLoc(), name,
                                             source.getFunctionType());
      detail::copyNativePartition(source, helper);
      helper.setPrivate();
      return helper;
    };
    if (route.pathKnownProbe) {
      auto bodyType = route.fourState.getFunctionType();
      auto probeType = route.pathKnownProbe.getFunctionType();
      auto isProbeType = [&](LLVM::LLVMFunctionType type) {
        if (type.getParams() != bodyType.getParams())
          return false;
        if (type.getReturnType() == i8)
          return true;
        auto result = dyn_cast<LLVM::LLVMStructType>(type.getReturnType());
        return result && !result.isOpaque() &&
               result.getBody() == ArrayRef<Type>({i8, builder.getI32Type()});
      };
      if (!isProbeType(probeType))
        return route.pathKnownProbe.emitError(
            "path-known probe ABI does not match its eval body");
      if (!::talos::schedule::has<schedule::Field::EvalInfallible>(
              route.twoState)) {
        if (!route.checkpointPathProbe ||
            !isProbeType(route.checkpointPathProbe.getFunctionType()))
          return route.twoState.emitError(
              "checkpoint path probe ABI does not match its eval body");
        if (!hasCheckpointABI(route.fourState))
          return rejectEvalBody(
              module, route.fourState, route.fourState,
              "checkpoint callback body must have type i32 (ptr)");

        // Context imports may access the design through VPI (IEEE
        // 1800-2023 35.5.1.3, lrm-2023.txt:64138-64141). Talos runs the
        // source actor through the scheduler so stores after registration
        // publish to the new watch (38.36.1, lines 74042-74048). The
        // side-effect-free path probe reaches this checkpoint before the
        // activation executes; other paths can keep their generated bodies.
        bool runsActor =
            discardable::has<schedule::ProcessCheckpoint>(route.fourState) ||
            contextImportCallers.contains(route.fourState);
        if (runsActor) {
          if (!executeCheckpointActor)
            executeCheckpointActor = declareNativeRuntime(
                module, NativeRuntimeEntry::SchedulerExecuteAotActor);
        } else {
          route.checkpointBody = cast<LLVM::LLVMFuncOp>(route.fourState->clone());
          route.checkpointBody.setSymName(route.checkpointBodyName);
          // The copy runs only after a checkpoint, off the hot path: none of
          // the body's roles applies to it.
          schedule::remove<schedule::Field::EvalRole>(route.checkpointBody);
          schedule::set<schedule::Field::EvalCheckpointOnly>(
              route.checkpointBody, builder.getUnitAttr());
          schedule::set<schedule::Field::EvalFourStateSource>(
              route.checkpointBody, FlatSymbolRefAttr::get(route.fourState));
          route.checkpointBody.setPrivate();
          module.getBody()->push_back(route.checkpointBody);
        }
        if (failed(fractureCheckpoints(route.twoState, runsActor)) ||
            failed(fractureCheckpoints(route.fourState, runsActor)))
          return failure();
        route.checkpointFallback =
            declareHelper(route.fourState, route.fourStateFallbackName);
        if (!syncCheckpointStateFunction) {
          syncCheckpointStateFunction =
              declareNativeRuntime(module, NativeRuntimeEntry::NativeStateSync);
          builder.setInsertionPointToEnd(module.getBody());
          finishCheckpointFunction = LLVM::LLVMFuncOp::create(
              builder, module.getLoc(), "__talos_eval_finish_checkpoint_v1",
              LLVM::LLVMFunctionType::get(builder.getI32Type(),
                                          {pointer, builder.getI32Type()},
                                          false));
          finishCheckpointFunction.setPrivate();
        }
      }
      route.dispatcher = declareHelper(route.twoState, route.dispatcherName);
      route.dispatcher->setAttr(
          "passthrough",
          builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
    } else {
      route.fourStateFallback =
          declareHelper(route.fourState, route.fourStateFallbackName);
    }
    if (hasIndependentSelector(route)) {
      builder.setInsertionPointToStart(module.getBody());
      auto global = LLVM::GlobalOp::create(
          builder, route.twoState.getLoc(), i8, false, LLVM::Linkage::Internal,
          route.selectorName, builder.getI8IntegerAttr(0), 1);
      // IEEE 1800-2023 6.3.1, 6.8: select two-state execution only after its
      // exact proof succeeds; actual X/Z writes revoke that selection.
      if (!route.ranges.empty())
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalRouteProofDependencies>(
            global, schedule::RouteProofDependencyAttr::get(
                        context, route.ranges,
                        builder.getI64IntegerAttr(route.pendingBit)));
    }
  }

  // What follows a checkpoint's body is the same for every route: one function
  // finishes the activation of each callback.
  if (finishCheckpointFunction) {
    LLVM::LLVMFuncOp resumeCoordinator =
        inputSymbols.lookup<LLVM::LLVMFuncOp>(detail::evalDispatchName);
    LLVM::GlobalOp mutableState = inputSymbols.lookup<LLVM::GlobalOp>(
        detail::evalCheckpointMutableStateName);
    if (!resumeCoordinator || !mutableState)
      return module.emitError(
          "checkpoint route has no same-slot generated resume");
    Location location = finishCheckpointFunction.getLoc();
    Block *entry = finishCheckpointFunction.addEntryBlock(builder);
    Value bodyStatus = entry->getArgument(1);
    Block *resume = new Block;
    Block *publishNextCheckpoint = new Block;
    Block *returnResumeStatus = new Block;
    returnResumeStatus->addArgument(builder.getI32Type(), location);
    Block *returnBodyStatus = new Block;
    returnBodyStatus->addArgument(builder.getI32Type(), location);
    for (Block *block :
         {resume, publishNextCheckpoint, returnResumeStatus, returnBodyStatus})
      finishCheckpointFunction.getBody().push_back(block);
    builder.setInsertionPointToStart(entry);
    Value bodyOK = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq, bodyStatus,
        detail::llvmConstant(builder, location, builder.getI32Type(),
                             TALOS_RT_OK));
    // A taken $finish/$fatal (or batch-mode $stop) has already ended the
    // active phase. Re-entering the generated same-slot coordinator here
    // can execute another ready activation before its post-body termination
    // check, or commit an NBA that the generic finish transaction discards.
    // Synchronize the planes and let the runtime enter final procedures.
    // This query is confined to the cold callback, not the generated loop.
    Value terminating =
        LLVM::CallOp::create(builder, location, terminationRequested,
                             ValueRange{entry->getArgument(0)})
            .getResult();
    Value continuing = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq, terminating,
        detail::llvmConstant(builder, location, builder.getI32Type(), 0));
    bodyOK = LLVM::AndOp::create(builder, location, bodyOK, continuing);
    LLVM::CondBrOp::create(builder, location, bodyOK, resume, ValueRange{},
                           returnBodyStatus, ValueRange{bodyStatus});
    builder.setInsertionPointToStart(resume);
    Value mutableStateValue = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  mutableState.getSymName()),
        8);
    SmallVector<Value> resumeArgs{mutableStateValue, entry->getArgument(0)};
    if (resumeCoordinator.getNumArguments() == 3)
      resumeArgs.push_back(
          detail::llvmConstant(builder, location, builder.getI1Type(), 0));
    Value resumeStatus =
        LLVM::CallOp::create(builder, location, resumeCoordinator, resumeArgs)
            .getResult();
    Value resumedAtCheckpoint = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq, resumeStatus,
        detail::llvmConstant(builder, location, builder.getI32Type(),
                             TALOS_RT_AOT_GENERATED_CHECKPOINT));
    LLVM::CondBrOp::create(builder, location, resumedAtCheckpoint,
                           publishNextCheckpoint, ValueRange{},
                           returnResumeStatus, ValueRange{resumeStatus});
    builder.setInsertionPointToStart(publishNextCheckpoint);
    Value nextActor = LLVM::LoadOp::create(
        builder, location, builder.getI32Type(),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  detail::evalCheckpointActorName),
        4);
    Value nextContinuation = LLVM::LoadOp::create(
        builder, location, builder.getI32Type(),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  detail::evalCheckpointContinuationName),
        4);
    Value nextCallback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  detail::evalCheckpointCallbackName),
        8);
    Value queueStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{builder.getI32Type()},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{entry->getArgument(0), nextActor, nextContinuation,
                       nextCallback})
            .getResult();
    Value queued = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq, queueStatus,
        detail::llvmConstant(builder, location, builder.getI32Type(),
                             TALOS_RT_OK));
    Value publishedStatus = LLVM::SelectOp::create(builder, location, queued,
                                                   resumeStatus, queueStatus);
    LLVM::ReturnOp::create(builder, location, publishedStatus);
    builder.setInsertionPointToStart(returnResumeStatus);
    // The cold body and same-slot coordinator commit into generated planes.
    // Publish those commits before the runtime drains the slot and exports
    // its canonical image, otherwise that export restores pre-checkpoint
    // values (and the next activation repeats the same checkpoint forever).
    auto syncCheckpointState = [&] {
      auto stateBits = runtime::get<runtime::StateBits>(module);
      return LLVM::CallOp::create(
                 builder, location, TypeRange{builder.getI32Type()},
                 getNativeRuntimeCallee(context,
                                        NativeRuntimeEntry::NativeStateSync),
                 ValueRange{
                     entry->getArgument(0),
                     detail::createStatePlaneAddress(
                         builder, location, schedule::StatePlane::Value),
                     detail::createStatePlaneAddress(
                         builder, location, schedule::StatePlane::Unknown),
                     detail::llvmConstant(builder, location,
                                          builder.getI64Type(),
                                          stateBits.getUInt())})
          .getResult();
    };
    Value syncStatus = syncCheckpointState();
    Value resumeOK = LLVM::ICmpOp::create(
        builder, location, LLVM::ICmpPredicate::eq,
        returnResumeStatus->getArgument(0),
        detail::llvmConstant(builder, location, builder.getI32Type(),
                             TALOS_RT_OK));
    LLVM::ReturnOp::create(
        builder, location,
        LLVM::SelectOp::create(builder, location, resumeOK, syncStatus,
                               returnResumeStatus->getArgument(0)));
    builder.setInsertionPointToStart(returnBodyStatus);
    if (auto exportMeta = inputSymbols.lookup<LLVM::LLVMFuncOp>(
            "__talos_eval_export_nba_metadata_v1"))
      LLVM::CallOp::create(builder, location, exportMeta, ValueRange{});
    (void)syncCheckpointState();
    LLVM::ReturnOp::create(builder, location, returnBodyStatus->getArgument(0));
    // The body may publish held NBA wakes; the runtime resumes after this.
    detail::releaseNBAHeldWakesBeforeReturns(finishCheckpointFunction);
  }

  auto materializeRouteBody = [&](Route &route) -> LogicalResult {
    OpBuilder builder(context);
    auto probePath = [&](LLVM::LLVMFuncOp probe,
                         ValueRange arguments) -> Value {
      Location loc = probe.getLoc();
      Value result =
          LLVM::CallOp::create(builder, loc, probe, arguments).getResult();
      if (result.getType() == i8)
        return result;
      Value path = LLVM::ExtractValueOp::create(builder, loc, result,
                                                ArrayRef<int64_t>{0});
      Value status = LLVM::ExtractValueOp::create(builder, loc, result,
                                                  ArrayRef<int64_t>{1});
      Value ok = LLVM::ICmpOp::create(
          builder, loc, LLVM::ICmpPredicate::eq, status,
          detail::llvmConstant(builder, loc, builder.getI32Type(),
                               TALOS_RT_OK));
      // Aggregate probes may need temporary runtime storage. Their failures
      // establish no proof, even of avoiding a checkpoint. Only a
      // domain-only probe can unconditionally take its four-state path.
      Value fallback = detail::llvmConstant(builder, loc, i8,
                                            route.checkpointFallback ? 2 : 0);
      return LLVM::SelectOp::create(builder, loc, ok, path, fallback);
    };
    if (route.pathKnownProbe &&
        ::talos::schedule::has<schedule::Field::EvalInfallible>(
            route.twoState)) {
      // This predicate chooses only the value domain. A pure activation has
      // no runtime checkpoint and retains its ordinary body signature.
      Block *entry = route.dispatcher.addEntryBlock(builder);
      Block *known = new Block, *unknown = new Block;
      route.dispatcher.getBody().push_back(known);
      route.dispatcher.getBody().push_back(unknown);
      builder.setInsertionPointToStart(entry);
      SmallVector<Value> arguments(entry->getArguments());
      if (hasPersistentSelector(route)) {
        // Once all required state is known, the owner's preserving proof
        // replaces repeated dry runs. Reset paths may enter early through the
        // probe, but cannot latch this selector until their NBA has committed.
        Block *probe = new Block;
        route.dispatcher.getBody().push_back(probe);
        Value promoted = routeKnown(builder, route.twoState.getLoc(), route);
        LLVM::CondBrOp::create(builder, route.twoState.getLoc(), promoted,
                               known, probe);
        builder.setInsertionPointToStart(probe);
      }
      Value path = probePath(route.pathKnownProbe, arguments);
      Value isKnown = LLVM::ICmpOp::create(
          builder, route.twoState.getLoc(), LLVM::ICmpPredicate::eq, path,
          detail::llvmConstant(builder, route.twoState.getLoc(), i8, 1));
      LLVM::CondBrOp::create(builder, route.twoState.getLoc(), isKnown, known,
                             unknown);
      builder.setInsertionPointToStart(known);
      auto knownCall = LLVM::CallOp::create(builder, route.twoState.getLoc(),
                                            route.twoState, arguments);
      LLVM::ReturnOp::create(builder, route.twoState.getLoc(),
                             knownCall.getResults());
      builder.setInsertionPointToStart(unknown);
      if (auto fallback = inputSymbols.lookup<LLVM::GlobalOp>(
              "__talos_eval_step_four_state_fallback_v1"))
        LLVM::StoreOp::create(
            builder, route.fourState.getLoc(),
            detail::llvmConstant(builder, route.fourState.getLoc(), i8, 1),
            LLVM::AddressOfOp::create(builder, route.fourState.getLoc(),
                                      pointer, fallback.getSymName()),
            1);
      auto unknownCall = LLVM::CallOp::create(builder, route.fourState.getLoc(),
                                              route.fourState, arguments);
      LLVM::ReturnOp::create(builder, route.fourState.getLoc(),
                             unknownCall.getResults());
    } else if (route.pathKnownProbe) {
      // Preserve one cold copy outside the runtime-free evaluator closure.
      // The side-effect-free route probe selects this callback before either
      // generated body executes, so NBA staging and other prefix work run
      // exactly once in the runtime transaction.
      // The runtime invokes this cold thunk outside the generated hot call
      // graph. Execute the original activation once, then resume the same
      // generated slot coordinator so staged NBAs and downstream ready bits
      // reach the shared barrier before the next periodic edge.
      Block *callbackEntry = route.checkpointFallback.addEntryBlock(builder);
      builder.setInsertionPointToStart(callbackEntry);
      // This callback executes the original four-state body outside the hot
      // closure. Preserve the same NBA provenance as an ordinary four-state
      // route before it can stage X/Z or publish downstream work.
      if (auto fallback = inputSymbols.lookup<LLVM::GlobalOp>(
              "__talos_eval_step_four_state_fallback_v1"))
        LLVM::StoreOp::create(
            builder, route.fourState.getLoc(),
            detail::llvmConstant(builder, route.fourState.getLoc(), i8, 1),
            LLVM::AddressOfOp::create(builder, route.fourState.getLoc(),
                                      pointer, fallback.getSymName()),
            1);
      // Clearing the whole mask stays one store of the array.
      if (auto fastRoots = inputSymbols.lookup<LLVM::GlobalOp>(
              schedule::getEvalMaskGlobalName(
                  schedule::EvalMask::FastNBARoots)))
        LLVM::StoreOp::create(
            builder, route.fourState.getLoc(),
            LLVM::ZeroOp::create(builder, route.fourState.getLoc(),
                                 fastRoots.getGlobalType()),
            LLVM::AddressOfOp::create(builder, route.fourState.getLoc(),
                                      pointer, fastRoots.getSymName()),
            8);
      SmallVector<Value> callbackArguments(callbackEntry->getArguments());
      LLVM::LLVMFuncOp body = route.checkpointBody;
      if (!body) {
        if (!route.checkpointActor)
          return route.fourState.emitError(
              "process checkpoint has no source actor");
        body = executeCheckpointActor;
        callbackArguments.push_back(detail::llvmConstant(
            builder, route.fourState.getLoc(), builder.getI32Type(),
            *route.checkpointActor));
      }
      auto bodyCall = LLVM::CallOp::create(builder, route.fourState.getLoc(),
                                           body, callbackArguments);
      // IEEE 1800-2023 4.5/4.6, 10.4.2: execute this activation once after
      // recording four-state NBA provenance and before resuming the slot.
      bodyCall.setNoInline(true);
      Value bodyStatus = bodyCall.getResult();
      Value status =
          LLVM::CallOp::create(
              builder, route.fourState.getLoc(), finishCheckpointFunction,
              ValueRange{callbackEntry->getArgument(0), bodyStatus})
              .getResult();
      LLVM::ReturnOp::create(builder, route.fourState.getLoc(), status);

      Block *entry = route.dispatcher.addEntryBlock(builder);
      Block *twoState = new Block;
      Block *fourState = new Block;
      Block *fullProbe = new Block;
      Block *knownStateProbe = new Block;
      Block *probeJoin = new Block;
      probeJoin->addArgument(i8, route.twoState.getLoc());
      Block *classifyNative = new Block;
      Block *checkpoint = new Block;
      Block *checkpointClearUnknown = new Block;
      Block *checkpointPublish = new Block;
      route.dispatcher.getBody().push_back(twoState);
      route.dispatcher.getBody().push_back(fourState);
      route.dispatcher.getBody().push_back(fullProbe);
      route.dispatcher.getBody().push_back(knownStateProbe);
      route.dispatcher.getBody().push_back(probeJoin);
      route.dispatcher.getBody().push_back(classifyNative);
      route.dispatcher.getBody().push_back(checkpoint);
      route.dispatcher.getBody().push_back(checkpointClearUnknown);
      route.dispatcher.getBody().push_back(checkpointPublish);
      builder.setInsertionPointToStart(entry);
      SmallVector<Value> arguments(entry->getArguments());
      Value promoted = detail::llvmConstant(builder, route.twoState.getLoc(),
                                            builder.getI1Type(), 0);
      if (clocklessEval)
        promoted = LLVM::ICmpOp::create(
            builder, route.twoState.getLoc(), LLVM::ICmpPredicate::ne,
            LLVM::LoadOp::create(builder, route.twoState.getLoc(), i8,
                                 LLVM::AddressOfOp::create(
                                     builder, route.twoState.getLoc(), pointer,
                                     "__talos_eval_promotion_latched_v1"),
                                 1),
            detail::llvmConstant(builder, route.twoState.getLoc(), i8, 0));
      LLVM::CondBrOp::create(builder, route.twoState.getLoc(), promoted,
                             knownStateProbe, fullProbe);
      builder.setInsertionPointToStart(fullProbe);
      Value fullPath = probePath(route.pathKnownProbe, arguments);
      LLVM::BrOp::create(builder, route.twoState.getLoc(), ValueRange{fullPath},
                         probeJoin);
      builder.setInsertionPointToStart(knownStateProbe);
      Value knownPath = probePath(route.checkpointPathProbe, arguments);
      LLVM::BrOp::create(builder, route.twoState.getLoc(),
                         ValueRange{knownPath}, probeJoin);
      builder.setInsertionPointToStart(probeJoin);
      Value path = probeJoin->getArgument(0);
      Value isCheckpoint = LLVM::ICmpOp::create(
          builder, route.twoState.getLoc(), LLVM::ICmpPredicate::eq, path,
          detail::llvmConstant(builder, route.twoState.getLoc(), i8, 2));
      LLVM::CondBrOp::create(builder, route.twoState.getLoc(), isCheckpoint,
                             checkpoint, classifyNative);
      builder.setInsertionPointToStart(classifyNative);
      Value known = LLVM::ICmpOp::create(
          builder, route.twoState.getLoc(), LLVM::ICmpPredicate::eq, path,
          detail::llvmConstant(builder, route.twoState.getLoc(), i8, 1));
      if (alwaysKnown(route))
        LLVM::BrOp::create(builder, route.twoState.getLoc(), twoState);
      else
        LLVM::CondBrOp::create(builder, route.twoState.getLoc(), known,
                               twoState, fourState);
      builder.setInsertionPointToStart(checkpoint);
      // A promoted body executes against a certified two-state view and
      // deliberately leaves the canonical unknown plane untouched.  Before
      // handing a checkpoint back to its four-state continuation, materialize
      // that view by clearing exactly the owner's certified state ranges.  A
      // checkpoint reached through the unpromoted four-state probe must retain
      // its real X/Z bits.
      LLVM::CondBrOp::create(builder, route.twoState.getLoc(), promoted,
                             checkpointClearUnknown, checkpointPublish);
      builder.setInsertionPointToStart(checkpointClearUnknown);
      ArrayRef<int64_t> checkpointRanges = route.ranges.asArrayRef();
      if ((checkpointRanges.size() & 1) != 0)
        return route.twoState.emitError("malformed local promotion ranges");
      for (size_t index = 0; index != checkpointRanges.size(); index += 2) {
        if (checkpointRanges[index] < 0 || checkpointRanges[index + 1] <= 0)
          return route.twoState.emitError("invalid local promotion range");
        uint64_t bitOffset = static_cast<uint64_t>(checkpointRanges[index]);
        uint64_t bitWidth = static_cast<uint64_t>(checkpointRanges[index + 1]);
        uint64_t firstByte = bitOffset / 8;
        uint64_t lastBit = bitOffset + bitWidth;
        uint64_t lastByte = (lastBit + 7) / 8;
        for (uint64_t byte = firstByte; byte != lastByte; ++byte) {
          uint8_t mask = UINT8_MAX;
          if (byte == firstByte && bitOffset % 8 != 0)
            mask &= static_cast<uint8_t>(UINT8_MAX << (bitOffset % 8));
          if (byte + 1 == lastByte && lastBit % 8 != 0)
            mask &= static_cast<uint8_t>((uint16_t{1} << (lastBit % 8)) - 1);
          constexpr auto unknownPlane = schedule::StatePlane::Unknown;
          if (mask == UINT8_MAX) {
            schedule::NativeStateStoreOp::create(
                builder, route.twoState.getLoc(),
                detail::llvmConstant(builder, route.twoState.getLoc(), i8, 0),
                unknownPlane, Value(), byte, 1);
          } else {
            Value old = schedule::NativeStateLoadOp::create(
                builder, route.twoState.getLoc(), i8, unknownPlane, Value(),
                byte, 1);
            schedule::NativeStateStoreOp::create(
                builder, route.twoState.getLoc(),
                LLVM::AndOp::create(
                    builder, route.twoState.getLoc(), old,
                    detail::llvmConstant(builder, route.twoState.getLoc(), i8,
                                         static_cast<uint8_t>(~mask))),
                unknownPlane, Value(), byte, 1);
          }
        }
      }
      LLVM::BrOp::create(builder, route.twoState.getLoc(), ValueRange{},
                         checkpointPublish);
      builder.setInsertionPointToStart(checkpointPublish);
      LLVM::StoreOp::create(
          builder, route.twoState.getLoc(),
          detail::llvmConstant(builder, route.twoState.getLoc(),
                               builder.getI32Type(), *route.checkpointActor),
          LLVM::AddressOfOp::create(builder, route.twoState.getLoc(), pointer,
                                    detail::evalCheckpointActorName),
          4);
      LLVM::StoreOp::create(
          builder, route.twoState.getLoc(),
          detail::llvmConstant(builder, route.twoState.getLoc(),
                               builder.getI32Type(),
                               *route.checkpointContinuation),
          LLVM::AddressOfOp::create(builder, route.twoState.getLoc(), pointer,
                                    detail::evalCheckpointContinuationName),
          4);
      LLVM::StoreOp::create(
          builder, route.twoState.getLoc(),
          LLVM::AddressOfOp::create(builder, route.twoState.getLoc(), pointer,
                                    route.checkpointFallback.getSymName()),
          LLVM::AddressOfOp::create(builder, route.twoState.getLoc(), pointer,
                                    detail::evalCheckpointCallbackName),
          8);
      LLVM::ReturnOp::create(
          builder, route.twoState.getLoc(),
          detail::llvmConstant(builder, route.twoState.getLoc(),
                               builder.getI32Type(),
                               TALOS_RT_AOT_GENERATED_CHECKPOINT));
      auto emitTailCall = [&](Block *block, LLVM::LLVMFuncOp callee,
                              bool fourStateFallback) {
        builder.setInsertionPointToStart(block);
        if (fourStateFallback) {
          // The predicate has proven that this body has no blocking
          // publication. Record the local four-state route before executing
          // it so the shared NBA barrier preserves its staged unknown plane.
          if (auto fallback = inputSymbols.lookup<LLVM::GlobalOp>(
                  "__talos_eval_step_four_state_fallback_v1"))
            LLVM::StoreOp::create(
                builder, route.fourState.getLoc(),
                detail::llvmConstant(builder, route.fourState.getLoc(), i8, 1),
                LLVM::AddressOfOp::create(builder, route.fourState.getLoc(),
                                          pointer, fallback.getSymName()),
                1);
          // Domain changes are published at actual canonical stores.
          // Staging a four-state payload cannot revoke destination proofs.
        }
        LLVM::CallOp call = LLVM::CallOp::create(
            builder, route.twoState.getLoc(), callee, arguments);
        if (fourStateFallback)
          call.setNoInline(true);
        LLVM::ReturnOp::create(builder, route.twoState.getLoc(),
                               call.getResults());
      };
      emitTailCall(twoState, route.twoState, false);
      if (alwaysKnown(route))
        fourState->erase();
      else
        emitTailCall(fourState, route.fourState, true);
    } else {
      // Route selection must report a four-state leaf to the shared
      // NBA barrier. The cold branch calls a wrapper that records the
      // fallback before entering the model body; the promoted branch calls
      // the two-state body directly, so the hot edge stays clean.
      Block *entry = route.fourStateFallback.addEntryBlock(builder);
      builder.setInsertionPointToStart(entry);
      if (auto fallback = inputSymbols.lookup<LLVM::GlobalOp>(
              "__talos_eval_step_four_state_fallback_v1"))
        LLVM::StoreOp::create(
            builder, route.fourState.getLoc(),
            detail::llvmConstant(builder, route.fourState.getLoc(), i8, 1),
            LLVM::AddressOfOp::create(builder, route.fourState.getLoc(),
                                      pointer, fallback.getSymName()),
            1);
      // Domain changes are published at actual canonical stores.
      // Staging a four-state payload cannot revoke destination proofs.
      SmallVector<Value> arguments(entry->getArguments());
      LLVM::CallOp call = LLVM::CallOp::create(
          builder, route.fourState.getLoc(), route.fourState, arguments);
      // IEEE 1800-2023 4.5/4.6, 10.4.2: keep provenance before this body's
      // publications and NBA staging on every entry through the route.
      call.setNoInline(true);
      LLVM::ReturnOp::create(builder, route.fourState.getLoc(),
                             call.getResults());
    }
    ArrayRef<int64_t> encoded = route.ranges.asArrayRef();
    if ((encoded.size() & 1) != 0)
      return route.twoState.emitError("malformed local promotion ranges");
    for (size_t index = 0; index != encoded.size(); index += 2)
      if (encoded[index] < 0 || encoded[index + 1] <= 0)
        return route.twoState.emitError("invalid local promotion range");
    return success();
  };
  if (failed(failableParallelForEach(context, routes, materializeRouteBody)))
    return failure();

  // Actual canonical unknown-plane changes request a boundary scan through
  // the reverse proof index. Merely committing an NBA does not disturb any
  // certificate: payloads and untouched X/Z bits are not new evidence.

  // Keep the potentially large masked scan out of line. Its tiny boundary
  // wrapper is inlined into generated coordinators, so a clean clock pays no
  // call and no per-route promotion guards.
  builder.setInsertionPointToEnd(module.getBody());
  auto routePromotionScan = LLVM::LLVMFuncOp::create(
      builder, module.getLoc(), routePromotionScanName,
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(context), {}, false));
  routePromotionScan->setAttr(
      "passthrough", builder.getArrayAttr({builder.getStringAttr("noinline"),
                                           builder.getStringAttr("cold")}));
  uint64_t directScanCost = 16 * independentRoutes.size();
  for (const auto *route : independentRoutes) {
    auto encoded = route->ranges.asArrayRef();
    for (size_t i = 0; i < encoded.size(); i += 2)
      directScanCost += 8 + 4 * ((encoded[i] % 8 + encoded[i + 1] + 7) / 8);
  }
  // Cost includes pointer-table initialization as well as the shared loop.
  // Small proof sets keep direct scans; large ranges never expand per byte.
  if (independentRoutes.empty()) {
    builder.setInsertionPointToStart(routePromotionScan.addEntryBlock(builder));
    LLVM::ReturnOp::create(builder, module.getLoc(), ValueRange{});
  } else if (directScanCost > 256 + 9 * independentRoutes.size()) {
    SmallVector<detail::NativeRoutePromotion> compact;
    for (const auto *route : independentRoutes) {
      detail::NativeRoutePromotion record;
      if (!route->ranges.empty() || route->independentEntry) {
        record.selector = route->selectorName;
        auto encoded = route->ranges.asArrayRef();
        for (size_t i = 0; i < encoded.size(); i += 2)
          record.ranges.push_back(
              {uint64_t(encoded[i]), uint64_t(encoded[i + 1])});
      }
      compact.push_back(std::move(record));
    }
    auto stateBits = runtime::get<runtime::StateBits>(module);
    if (!stateBits)
      return module.emitError(
          "route promotion requires the native state layout");
    if (failed(detail::materializeNativeRoutePromotionScan(
            module, routePromotionScan, stateBits.getUInt(), compact,
            needsRouteSummary ? StringRef(routePromotionDirtyName)
                              : StringRef{})))
      return failure();
  } else {
    Block *routeScanEntry = routePromotionScan.addEntryBlock(builder);
    builder.setInsertionPointToStart(routeScanEntry);
    if (needsRouteSummary)
      LLVM::StoreOp::create(
          builder, module.getLoc(),
          detail::llvmConstant(builder, module.getLoc(), i8, 0),
          LLVM::AddressOfOp::create(builder, module.getLoc(), pointer,
                                    routePromotionDirtyName),
          1);
    // Each pending word has an independent CFG and no SSA operands shared
    // with another word. Build detached regions in parallel, then concatenate
    // their blocks in word order without adding runtime calls or branches.
    SmallVector<std::unique_ptr<Region>> scanFragments;
    SmallVector<Block *> scanExits(routeWordCount);
    for (uint64_t word = 0; word != routeWordCount; ++word)
      scanFragments.push_back(std::make_unique<Region>());
    parallelFor(context, 0, routeWordCount, [&](size_t word) {
      Region &fragment = *scanFragments[word];
      auto *entry = new Block;
      fragment.push_back(entry);
      OpBuilder builder(context);
      builder.setInsertionPointToStart(entry);
      Location location = module.getLoc();
      Value pending =
          detail::loadMaskWord(builder, location, routePendingMask, word);
      Block *inspect = new Block, *nextWord = new Block;
      fragment.push_back(inspect);
      fragment.push_back(nextWord);
      LLVM::CondBrOp::create(
          builder, location,
          LLVM::ICmpOp::create(builder, location, LLVM::ICmpPredicate::ne,
                               pending,
                               detail::llvmConstant(builder, location, i64, 0)),
          inspect, nextWord);
      builder.setInsertionPointToStart(inspect);
      // No actor, observer, or foreign call runs during a proof scan. Consume
      // this word once; newly invalidated proofs are queued at actual
      // mutations.
      detail::storeMaskWord(builder, location,
                            detail::llvmConstant(builder, location, i64, 0),
                            routePendingMask, word);
      uint64_t end =
          std::min<uint64_t>(independentRoutes.size(), (word + 1) * 64);
      for (uint64_t index = word * 64; index != end; ++index) {
        Route &route = *independentRoutes[index];
        if (route.ranges.empty() && !route.independentEntry)
          continue;
        Block *scan = new Block, *nextRoute = new Block;
        fragment.push_back(scan);
        fragment.push_back(nextRoute);
        Value selectedBit = LLVM::AndOp::create(
            builder, location, pending,
            detail::llvmConstant(builder, location, i64,
                                 uint64_t{1} << (index % 64)));
        LLVM::CondBrOp::create(
            builder, location,
            LLVM::ICmpOp::create(
                builder, location, LLVM::ICmpPredicate::ne, selectedBit,
                detail::llvmConstant(builder, location, i64, 0)),
            scan, nextRoute);
        builder.setInsertionPointToStart(scan);
        Location location = route.twoState.getLoc();
        Value anyUnknown = detail::llvmConstant(builder, location, i8, 0);
        ArrayRef<int64_t> encoded = route.ranges.asArrayRef();
        for (size_t index = 0; index != encoded.size(); index += 2) {
          uint64_t bitOffset = static_cast<uint64_t>(encoded[index]);
          uint64_t bitWidth = static_cast<uint64_t>(encoded[index + 1]);
          uint64_t firstByte = bitOffset / 8;
          uint64_t lastBit = bitOffset + bitWidth;
          uint64_t lastByte = (lastBit + 7) / 8;
          for (uint64_t byte = firstByte; byte != lastByte; ++byte) {
            uint8_t mask = UINT8_MAX;
            if (byte == firstByte && bitOffset % 8 != 0)
              mask &= static_cast<uint8_t>(UINT8_MAX << (bitOffset % 8));
            if (byte + 1 == lastByte && lastBit % 8 != 0)
              mask &= static_cast<uint8_t>((uint16_t{1} << (lastBit % 8)) - 1);
            Value bits = schedule::NativeStateLoadOp::create(
                builder, location, i8, schedule::StatePlane::Unknown, Value(),
                byte, 1);
            if (mask != UINT8_MAX)
              bits = LLVM::AndOp::create(
                  builder, location, bits,
                  detail::llvmConstant(builder, location, i8, mask));
            anyUnknown =
                LLVM::OrOp::create(builder, location, anyUnknown, bits);
          }
        }
        Value known =
            encoded.empty()
                ? detail::llvmConstant(builder, location, builder.getI1Type(),
                                       true)
                : LLVM::ICmpOp::create(
                      builder, location, LLVM::ICmpPredicate::eq, anyUnknown,
                      detail::llvmConstant(builder, location, i8, 0));
        Value selected = LLVM::ZExtOp::create(builder, location, i8, known);
        LLVM::StoreOp::create(builder, location, selected,
                              LLVM::AddressOfOp::create(builder, location,
                                                        pointer,
                                                        route.selectorName),
                              1);
        LLVM::BrOp::create(builder, location, ValueRange{}, nextRoute);
        builder.setInsertionPointToStart(nextRoute);
      }
      LLVM::BrOp::create(builder, location, ValueRange{}, nextWord);
      builder.setInsertionPointToStart(nextWord);
      scanExits[word] = builder.getInsertionBlock();
    });
    for (uint64_t word = 0; word != routeWordCount; ++word) {
      Region &fragment = *scanFragments[word];
      Block &entry = fragment.front();
      builder.getInsertionBlock()->getOperations().splice(
          builder.getInsertionBlock()->end(), entry.getOperations());
      fragment.getBlocks().erase(&entry);
      routePromotionScan.getBody().getBlocks().splice(
          routePromotionScan.getBody().end(), fragment.getBlocks());
      builder.setInsertionPointToEnd(scanExits[word]);
    }
    LLVM::ReturnOp::create(builder, module.getLoc(), ValueRange{});
  }

  builder.setInsertionPointToEnd(module.getBody());
  Type i32 = builder.getI32Type();
  auto routePromotionBoundary = LLVM::LLVMFuncOp::create(
      builder, module.getLoc(), routePromotionBoundaryName,
      LLVM::LLVMFunctionType::get(i32, {i32}, false));
  routePromotionBoundary->setAttr(
      "passthrough",
      builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  Block *boundaryEntry = routePromotionBoundary.addEntryBlock(builder);
  Block *boundaryScan = new Block;
  Block *boundaryReturn = new Block;
  routePromotionBoundary.getBody().push_back(boundaryScan);
  routePromotionBoundary.getBody().push_back(boundaryReturn);
  builder.setInsertionPointToStart(boundaryEntry);
  Value statusOK = LLVM::ICmpOp::create(
      builder, module.getLoc(), LLVM::ICmpPredicate::eq,
      boundaryEntry->getArgument(0),
      detail::llvmConstant(builder, module.getLoc(), i32, TALOS_RT_OK));
  Type summaryType = needsRouteSummary ? i8 : i64;
  // One pending word is its own summary.
  Value dirty =
      needsRouteSummary
          ? LLVM::LoadOp::create(
                builder, module.getLoc(), i8,
                LLVM::AddressOfOp::create(builder, module.getLoc(), pointer,
                                          routePromotionDirtyName),
                1)
                .getResult()
          : detail::loadMaskWord(builder, module.getLoc(), routePendingMask, 0);
  Value isDirty = LLVM::ICmpOp::create(
      builder, module.getLoc(), LLVM::ICmpPredicate::ne, dirty,
      detail::llvmConstant(builder, module.getLoc(), summaryType, 0));
  LLVM::CondBrOp::create(
      builder, module.getLoc(),
      LLVM::AndOp::create(builder, module.getLoc(), statusOK, isDirty),
      boundaryScan, boundaryReturn);
  builder.setInsertionPointToStart(boundaryScan);
  LLVM::CallOp::create(builder, module.getLoc(), routePromotionScan,
                       ValueRange{});
  LLVM::BrOp::create(builder, module.getLoc(), ValueRange{}, boundaryReturn);
  builder.setInsertionPointToStart(boundaryReturn);
  LLVM::ReturnOp::create(builder, module.getLoc(),
                         boundaryEntry->getArgument(0));

  // Periodic preparation may drain startup or a checkpoint. Scan only the
  // proofs invalidated by actual writes, and only after a successful boundary.
  // A failed preparation must not rescan every route on each checkpoint retry.
  if (prepare) {
    builder.setInsertionPointAfter(prepare);
    auto boundaryCall =
        LLVM::CallOp::create(builder, prepare.getLoc(), routePromotionBoundary,
                             ValueRange{prepare.getResult()});
    for (OpOperand &use :
         llvm::make_early_inc_range(prepare.getResult().getUses()))
      if (use.getOwner() != boundaryCall.getOperation())
        use.set(boundaryCall.getResult());
  }
  SmallVector<LLVM::ReturnOp> coordinatorReturns;
  auto coordinator =
      inputSymbols.lookup<LLVM::LLVMFuncOp>(detail::evalDispatchName);
  if (coordinator)
    coordinator.walk([&](LLVM::ReturnOp returnOp) {
      if (returnOp.getNumOperands() == 1)
        coordinatorReturns.push_back(returnOp);
    });
  for (LLVM::ReturnOp returnOp : coordinatorReturns) {
    builder.setInsertionPoint(returnOp);
    auto boundaryCall =
        LLVM::CallOp::create(builder, returnOp.getLoc(), routePromotionBoundary,
                             ValueRange{returnOp.getOperand(0)});
    returnOp->setOperand(0, boundaryCall.getResult());
  }

  llvm::StringMap<Route *> routesByFunction;
  for (Route &route : routes) {
    routesByFunction[route.fourState.getSymName()] = &route;
    routesByFunction[route.twoState.getSymName()] = &route;
  }

  // An asynchronous X/Z handoff clears the model-wide promotion latch. Reset
  // every non-vacuous local route in the same generated invalidator so the
  // four-state coordinator cannot retain a stale two-state leaf selection.
  if (LLVM::LLVMFuncOp invalidate = inputSymbols.lookup<LLVM::LLVMFuncOp>(
          "__talos_eval_promotion_invalidate_v1")) {
    SmallVector<LLVM::ReturnOp> returns;
    invalidate.walk(
        [&](LLVM::ReturnOp returnOp) { returns.push_back(returnOp); });
    for (LLVM::ReturnOp returnOp : returns) {
      builder.setInsertionPoint(returnOp);
      resetRoutePending(returnOp.getLoc());
      if (needsRouteSummary)
        LLVM::StoreOp::create(
            builder, returnOp.getLoc(),
            detail::llvmConstant(builder, returnOp.getLoc(), i8, 1),
            LLVM::AddressOfOp::create(builder, returnOp.getLoc(), pointer,
                                      routePromotionDirtyName),
            1);
      for (Route &route : routes) {
        if (!hasIndependentSelector(route))
          continue;
        LLVM::StoreOp::create(
            builder, returnOp.getLoc(),
            detail::llvmConstant(builder, returnOp.getLoc(), i8, 0),
            LLVM::AddressOfOp::create(builder, returnOp.getLoc(), pointer,
                                      route.selectorName),
            1);
      }
    }
  }

  // A whole-model proof may fail while independent routes are already
  // promotable. At this quiescent query, consume the same pending local
  // proofs used by other boundaries; a global latch is not their evidence.
  if (LLVM::LLVMFuncOp promotion = inputSymbols.lookup<LLVM::LLVMFuncOp>(
          "__talos_eval_promotion_ready_v1")) {
    SmallVector<LLVM::ReturnOp> promotionReturns;
    promotion.walk([&](LLVM::ReturnOp returnOp) {
      if (returnOp.getNumOperands() == 1 &&
          !isa_and_nonnull<LLVM::ConstantOp>(
              returnOp.getOperand(0).getDefiningOp()))
        promotionReturns.push_back(returnOp);
    });
    for (LLVM::ReturnOp returnOp : promotionReturns) {
      builder.setInsertionPoint(returnOp);
      LLVM::CallOp::create(builder, returnOp.getLoc(), routePromotionBoundary,
                           ValueRange{detail::llvmConstant(
                               builder, returnOp.getLoc(), i32, TALOS_RT_OK)});
    }
  }

  // Consume the selected owner's proof at its call boundary. Sharing a
  // mutable wrapper with four-state entries must not reintroduce a route
  // lookup after this exact call has already selected the two-state body.
  // IEEE 1800-2023 6.3.1: unproven entries must retain X/Z-aware selection.
  // A closed executable can reuse a wrapper when every reference is a proven
  // call. Address uses, unproven calls, and unknown uses require a clone.
  SymbolTable wrapperSymbols(module);
  llvm::MapVector<Operation *, SmallVector<LLVM::CallOp>> trustedWrapperCalls;
  auto trustedWrapperOf = [&](LLVM::CallOp call) -> LLVM::LLVMFuncOp {
    if (!::talos::schedule::has<
            ::talos::schedule::Field::EvalProvenTwoStateCall>(call) ||
        !call.getCallee())
      return {};
    auto callee = wrapperSymbols.lookup<LLVM::LLVMFuncOp>(*call.getCallee());
    if (callee &&
        ::talos::schedule::has<schedule::Field::EvalTwoStateWrapper>(callee))
      return callee;
    return {};
  };
  for (LLVM::CallOp call : analysis::collectInWalkOrder<LLVM::CallOp>(
           module,
           [&](LLVM::CallOp call) { return bool(trustedWrapperOf(call)); }))
    trustedWrapperCalls[trustedWrapperOf(call).getOperation()].push_back(call);
  llvm::DenseMap<StringAttr, size_t> referenceCounts;
  llvm::DenseSet<StringAttr> referencesFromWrappers;
  bool canReuse = native::has<native::ClosedExecutable>(module);
  if (canReuse) {
    // Symbol-use enumeration stops at nested symbol tables. The executable
    // pipeline has flattened designs; retain cloning for any other layout.
    if (analysis::anyNested<Operation *>(module, [&](Operation *operation) {
          return operation != module &&
                 operation->hasTrait<OpTrait::SymbolTable>();
        }))
      canReuse = false;
    auto uses = detail::collectNativeSymbolUses(module.getContext(),
                                                {&module.getBodyRegion()});
    canReuse &= uses.has_value();
    if (canReuse)
      for (const SymbolTable::SymbolUse &use : *uses) {
        ++referenceCounts[use.getSymbolRef().getRootReference()];
        // Cloning a caller would create references absent from this snapshot.
        if (auto caller = use.getUser()->getParentOfType<LLVM::LLVMFuncOp>();
            caller && trustedWrapperCalls.contains(caller.getOperation()))
          referencesFromWrappers.insert(use.getSymbolRef().getRootReference());
      }
  }
  size_t reused = 0;
  SmallVector<std::pair<LLVM::LLVMFuncOp, ArrayRef<LLVM::CallOp>>>
      trustedClones;
  for (auto &[operation, calls] : trustedWrapperCalls) {
    auto wrapper = cast<LLVM::LLVMFuncOp>(operation);
    bool recursive = false;
    wrapper.walk([&](LLVM::CallOp nested) {
      recursive |=
          nested.getCallee() && *nested.getCallee() == wrapper.getSymName();
    });
    if (recursive)
      return wrapper.emitError(
          "cannot specialize a recursive trusted eval wrapper");
    SmallString<128> base(wrapper.getSymName());
    base.append(".__talos_trusted");
    unsigned suffix = 0;
    SmallString<128> name(base);
    while (wrapperSymbols.lookup<LLVM::LLVMFuncOp>(name)) {
      name = base;
      (Twine("_") + Twine(++suffix)).toVector(name);
    }
    LLVM::LLVMFuncOp clone;
    if (canReuse &&
        !referencesFromWrappers.contains(wrapper.getSymNameAttr()) &&
        referenceCounts.lookup(wrapper.getSymNameAttr()) == calls.size()) {
      wrapperSymbols.remove(wrapper);
      wrapper->moveBefore(module.getBody(), module.getBody()->end());
      clone = wrapper;
      ++reused;
    } else {
      clone = cast<LLVM::LLVMFuncOp>(wrapper->clone());
    }
    clone.setSymName(name);
    ::talos::schedule::set<
        ::talos::schedule::Field::EvalTrustedTwoStateClosure>(
        clone, builder.getUnitAttr());
    wrapperSymbols.insert(clone);
    for (LLVM::CallOp call : calls)
      call.setCallee(clone.getSymName());
    trustedClones.emplace_back(clone, calls);
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos trusted executor wrappers: reused=" << reused
                 << " cloned=" << trustedWrapperCalls.size() - reused << '\n';

  SmallVector<LLVM::CallOp> calls = analysis::collectInWalkOrder<LLVM::CallOp>(
      module, [&](LLVM::CallOp call) {
        return call.getCallee() && routesByFunction.contains(*call.getCallee());
      });
  for (LLVM::CallOp call : calls) {
    Route &route = *routesByFunction.lookup(*call.getCallee());
    // Certified ranked groups already selected this exact value-domain
    // branch. Replacing it with a mutable route would undo the boundary proof
    // and reintroduce an indirect dispatch for each internal computation.
    if (::talos::schedule::has<
            ::talos::schedule::Field::EvalGroupDomainSelected>(call))
      continue;
    LLVM::LLVMFuncOp caller = call->getParentOfType<LLVM::LLVMFuncOp>();
    if (caller &&
        (caller == route.dispatcher || caller == route.fourStateFallback))
      continue;
    // A path-guarded route never changes its entry function: the dispatcher
    // itself performs the exact two-state/four-state/checkpoint decision.
    // Preserve a direct symbol edge so normal LLVM inlining can outline by
    // module instance without an indirect function-pointer load per clock.
    if (route.dispatcher) {
      call.setCallee(route.dispatcher.getSymName());
      continue;
    }
    bool selectedTwoStateClosure =
        caller &&
        (::talos::schedule::has<::talos::schedule::Field::EvalFourStateSource>(
             caller) ||
         ::talos::schedule::has<
             ::talos::schedule::Field::EvalTrustedTwoStateClosure>(caller));
    if (selectedTwoStateClosure && !route.dispatcher) {
      // The selected call has already established the owner proof
      // at its execution boundary. Preserve a direct edge so LLVM can inline
      // across module instances, but retain a nested owner's path predicate:
      // the outer closure certificate deliberately excludes ranges owned by
      // that independently guarded checkpoint.
      call.setCallee(route.twoState.getSymName());
      continue;
    }
    // IEEE 1800-2023 4.5/4.6: keep selection at this execution boundary.
    Location location = call.getLoc();
    SmallVector<Value> arguments(call.getArgOperands());
    Block *entry = call->getBlock();
    Block *continuation = entry->splitBlock(call);
    for (Value result : call.getResults())
      result.replaceAllUsesWith(
          continuation->addArgument(result.getType(), location));
    Block *twoState = builder.createBlock(continuation);
    Block *fourState = builder.createBlock(continuation);
    builder.setInsertionPointToEnd(entry);
    Value known = routeKnown(builder, location, route);
    LLVM::CondBrOp::create(builder, location, known, twoState, fourState);
    auto emitCall = [&](Block *block, LLVM::LLVMFuncOp callee) {
      builder.setInsertionPointToStart(block);
      auto selectedCall =
          LLVM::CallOp::create(builder, location, callee, arguments);
      LLVM::BrOp::create(builder, location, selectedCall.getResults(),
                         continuation);
    };
    emitCall(twoState, route.twoState);
    emitCall(fourState, route.fourStateFallback);
    call.erase();
  }

  // A trusted wrapper is now its selected body's call plus a constant status.
  // Its callers are dispatch segments in other native partitions, where its
  // alwaysinline attribute cannot apply, so each activation would take an
  // extra out-of-line branch. Inline such a trivial body at its proven call
  // sites; the wrapper then stays only for address uses.
  auto forwardedCall = [](LLVM::LLVMFuncOp wrapper) -> LLVM::CallOp {
    if (wrapper.isExternal() || !wrapper.getBody().hasOneBlock())
      return {};
    LLVM::CallOp forwarded;
    for (Operation &operation : wrapper.getBody().front()) {
      if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
        if (forwarded || !call.getCallee() || !call.getOpBundleSizes().empty())
          return {};
        forwarded = call;
      } else if (!isa<LLVM::ConstantOp, LLVM::ZeroOp, LLVM::UndefOp,
                      LLVM::ReturnOp>(operation)) {
        return {};
      }
    }
    return forwarded;
  };
  auto inlineWrapper = [&](LLVM::LLVMFuncOp wrapper, LLVM::CallOp call) {
    Block &body = wrapper.getBody().front();
    IRMapping mapping;
    mapping.map(body.getArguments(), call.getArgOperands());
    builder.setInsertionPoint(call);
    for (Operation &operation : body.without_terminator()) {
      Operation *copy = builder.clone(operation, mapping);
      // A cold caller shares the code of what it calls
      // (materializeNativeEvalDispatch), so it shares the selected body too.
      if (auto forwarded = dyn_cast<LLVM::CallOp>(copy);
          forwarded && call.getNoInline())
        forwarded.setNoInline(true);
    }
    for (auto [result, value] : llvm::zip_equal(
             call.getResults(), body.getTerminator()->getOperands()))
      result.replaceAllUsesWith(mapping.lookupOrDefault(value));
    call.erase();
  };
  for (auto [wrapper, wrapperCalls] : trustedClones)
    if (forwardedCall(wrapper))
      for (LLVM::CallOp call : wrapperCalls)
        inlineWrapper(wrapper, call);

  // The wrapper of a four-state entry forwards to the same dispatcher.
  llvm::StringSet<> dispatchers;
  for (Route &route : routes)
    if (route.dispatcher)
      dispatchers.insert(route.dispatcher.getSymName());
  if (!dispatchers.empty()) {
    DenseMap<Operation *, bool> forwards;
    SmallVector<std::pair<LLVM::LLVMFuncOp, LLVM::CallOp>> forwardingCalls;
    module.walk([&](LLVM::CallOp call) {
      auto callee =
          call.getCallee()
              ? wrapperSymbols.lookup<LLVM::LLVMFuncOp>(*call.getCallee())
              : LLVM::LLVMFuncOp{};
      if (!callee)
        return;
      auto [found, inserted] = forwards.try_emplace(callee, false);
      if (inserted)
        if (LLVM::CallOp forwarded = forwardedCall(callee))
          found->second = dispatchers.contains(*forwarded.getCallee());
      if (found->second)
        forwardingCalls.push_back({callee, call});
    });
    for (auto [wrapper, call] : forwardingCalls)
      inlineWrapper(wrapper, call);
    // What remains of such a wrapper is its address, by which the runtime
    // enters a single owner. It needs no second copy of the dispatcher.
    for (auto wrapper : module.getOps<LLVM::LLVMFuncOp>())
      if (LLVM::CallOp forwarded = forwardedCall(wrapper);
          forwarded && dispatchers.contains(*forwarded.getCallee()))
        forwarded.setNoInline(true);
    joinRouteDispatcherCalls(module, dispatchers);

    // A direct clock activation already inlines its dispatcher in the run
    // loop. Keep the coordinator's copy for pending work out of line.
    llvm::StringSet<> direct;
    for (auto call : run.getBody().getOps<LLVM::CallOp>())
      if (auto callee = call.getCallee();
          callee && dispatchers.contains(*callee) && !call.getNoInline())
        direct.insert(*callee);

    // A dispatcher is inlined into its hot callers, and LLVM may inline a
    // small body along with it. The cold callers share one function, which
    // calls that body: otherwise the body would exist there once more.
    llvm::MapVector<StringRef, std::array<SmallVector<LLVM::CallOp>, 2>> uses;
    module.walk([&](LLVM::CallOp call) {
      auto callee = call.getCallee();
      if (!callee || !dispatchers.contains(*callee))
        return;
      if (call->getParentOp() == coordinator && direct.contains(*callee))
        call.setNoInline(true);
      uses[*callee][call.getNoInline()].push_back(call);
    });
    for (Route &route : routes) {
      if (!route.dispatcher)
        continue;
      auto found = uses.find(route.dispatcher.getSymName());
      if (found == uses.end() || found->second[0].empty() ||
          found->second[1].empty())
        continue;
      builder.setInsertionPointAfter(route.dispatcher);
      auto shared = cast<LLVM::LLVMFuncOp>(builder.clone(*route.dispatcher));
      shared.setSymName((route.dispatcher.getSymName() + ".shared").str());
      shared.setAlwaysInline(false);
      shared.setPassthroughAttr(builder.getStrArrayAttr({"cold", "noinline"}));
      shared.walk([&](LLVM::CallOp call) {
        if (call.getCallee() == route.twoState.getSymName())
          call.setNoInline(true);
      });
      for (LLVM::CallOp call : found->second[1])
        call.setCallee(shared.getSymName());
    }
  }

  // IEEE 1800-2023 6.8, 6.11.2, 9.4.2, 38.34: access-level inductive proofs
  // were consumed during packed/state lowering.
  // A selected two-state RHS does not prove that its destination is already
  // known: the first activation can replace X, and VPI can restore X later.
  // Retain remaining canonical unknown-plane accesses, including the old
  // destination used to publish X-to-known transitions and partial writes.

  return success();
}

/// Give the barrier of the promoted clock loop its own code of the ordered
/// queue drain when the drain is compact. Every cycle of the steady state
/// enters it, where a call costs as much as the commit of several records; a
/// large switch table is kept shared to avoid duplicating codegen work.
static void inlineOrderedNBADrain(ModuleOp module, LLVM::LLVMFuncOp barrier) {
  auto drain =
      module.lookupSymbol<LLVM::LLVMFuncOp>(detail::orderedNBADrainName);
  if (!drain || drain.getBody().getBlocks().size() > 32)
    return;
  SmallVector<LLVM::CallOp> calls;
  barrier.walk([&](LLVM::CallOp call) {
    if (call.getCallee() == drain.getSymName())
      calls.push_back(call);
  });
  for (LLVM::CallOp call : calls) {
    Block *before = call->getBlock();
    Block *after = before->splitBlock(call->getNextNode());
    Value status =
        after->addArgument(call.getResult().getType(), call.getLoc());
    call.getResult().replaceAllUsesWith(status);
    IRMapping mapping;
    drain.getBody().cloneInto(&barrier.getBody(), after->getIterator(),
                              mapping);
    for (Block &block : drain.getBody())
      if (auto result = dyn_cast<LLVM::ReturnOp>(
              mapping.lookup(&block)->getTerminator())) {
        OpBuilder builder(result);
        cf::BranchOp::create(builder, result.getLoc(), after,
                             result.getOperands());
        result.erase();
      }
    // A stack slot stays in the frame of the function.
    Block *entry = mapping.lookup(&drain.getBody().front());
    Block &frame = barrier.getBody().front();
    SmallVector<LLVM::AllocaOp> slots(entry->getOps<LLVM::AllocaOp>());
    for (LLVM::AllocaOp slot : slots) {
      Operation *size = slot.getArraySize().getDefiningOp();
      OpBuilder builder = OpBuilder::atBlockBegin(&frame);
      slot.getArraySizeMutable().assign(builder.clone(*size)->getResult(0));
      slot->moveBefore(&frame, builder.getInsertionPoint());
    }
    OpBuilder builder(call);
    cf::BranchOp::create(builder, call.getLoc(), entry, call.getArgOperands());
    call.erase();
  }
}

/// Define the two-state variants of an NBA barrier from its source: the fast
/// one always, and the canonical one when the source stages unknown data to
/// zero. Without that, the canonical variant equals its source, and
/// `redirects` maps its declared name to the source's for its callers.
/// Two-state variants, and the source in place of the canonical one, get
/// `twoStateAlignment` when it is nonzero.
LogicalResult materializeEvalNBACommitVariants(
    ModuleOp module, StringRef fourStateName, StringRef twoStateName,
    StringRef fastTwoStateName, bool keepOutOfLine, uint64_t twoStateAlignment,
    llvm::StringMap<StringRef> &redirects) {
  LLVM::LLVMFuncOp source =
      module.lookupSymbol<LLVM::LLVMFuncOp>(fourStateName);
  if (!source || source.isExternal()) {
    // A caller that named a variant needs its source.
    for (StringRef variant : {twoStateName, fastTwoStateName})
      if (auto declared = module.lookupSymbol<LLVM::LLVMFuncOp>(variant))
        return declared.emitError("NBA barrier variant has no defined source ")
               << fourStateName;
    return success();
  }

  OpBuilder builder(source);
  builder.setInsertionPointAfter(source);
  // The canonical two-state variant differs from its source only in the
  // staged unknown loads it zeroes. A two-state build zeroes every load of
  // staged unknown data module-wide (eliminateTwoStateUnknownPlane), and a
  // source without such loads has nothing to zero: either way the variant
  // would equal its source, so its canonical callers keep calling the source.
  // Staged unknown data is what a commit reads from an accumulator record's
  // X/Z field. A two-state step stages none, but the field can still hold X/Z
  // bits an earlier four-state step staged. The two-state variants read it as
  // zero, which is exact only because their callers prove the two-state
  // domain: the eval dispatch enters one only when no NBA it commits staged
  // X/Z bits, and the canonical variant is defined only for a caller that
  // declared it. A commit applies the value each NBA staged (IEEE 1800-2023
  // 4.9.4, 10.4.2).
  auto readsStagedUnknown = [](schedule::NativeNBAAccumulatorLoadOp load) {
    return load.getField() == schedule::NBAAccumulatorField::Unknown;
  };
  bool twoStateBuild = native::has<native::TwoState>(module);
  bool stagesUnknown =
      !twoStateBuild &&
      source
          .walk([&](schedule::NativeNBAAccumulatorLoadOp load) {
            return readsStagedUnknown(load) ? WalkResult::interrupt()
                                            : WalkResult::advance();
          })
          .wasInterrupted();
  // A variant defined here goes right after its source (the canonical one
  // before the fast one); an earlier definition of the fast one stays.
  LLVM::LLVMFuncOp fastClone =
      detail::defineNBABarrierVariant(module, source, fastTwoStateName);
  // A canonical variant that zeroes staged X/Z data is correct only where its
  // caller selected the two-state domain; define it only for such a caller.
  LLVM::LLVMFuncOp clone;
  if (!stagesUnknown)
    redirects[twoStateName] = fourStateName;
  else if (module.lookupSymbol(twoStateName))
    clone = detail::defineNBABarrierVariant(module, source, twoStateName);
  SmallVector<schedule::NativeNBAAccumulatorLoadOp> stagedUnknownLoads;
  for (auto variant : {clone, fastClone})
    if (variant)
      variant.walk([&](schedule::NativeNBAAccumulatorLoadOp load) {
        if (readsStagedUnknown(load))
          stagedUnknownLoads.push_back(load);
      });
  for (schedule::NativeNBAAccumulatorLoadOp load : stagedUnknownLoads) {
    builder.setInsertionPoint(load);
    load.replaceAllUsesWith(
        LLVM::ZeroOp::create(builder, load.getLoc(), load.getType())
            .getResult());
    load.erase();
  }
  // The promoted coordinator enters this clone only for the NBA update
  // region.  AOT partitioning deliberately keeps the (large) barrier out of
  // the coordinator's object, so LLVM cannot propagate that constant across
  // the call boundary.  Specialize it here instead: otherwise every scalar
  // root repeats an exec-region comparison on every clock.
  builder.setInsertionPointToStart(&fastClone.getBody().front());
  fastClone.getBody().front().getArgument(2).replaceAllUsesWith(
      detail::llvmConstant(builder, fastClone.getLoc(), builder.getI32Type(),
                           TALOS_RT_REGION_NBA));
  SmallVector<Operation *> canonicalUnknownLoads, canonicalUnknownStores;
  fastClone.walk([&](Operation *operation) {
    // Fixed-root promotion evidence says nothing about a per-site latch's
    // selected destination. It can overwrite previously unknown bits, even
    // when its new value is known and the fixed dirty bitmap is empty. Keep
    // both planes for these publications until a separate destination proof
    // exists; preserving only the value would leave stale canonical X bits.
    auto access = detail::getNativeMemoryAccess(operation);
    if (!access || detail::isNativeLatchDestination(operation) ||
        detail::getStatePlaneOfAccess(*access) !=
            schedule::StatePlane::Unknown)
      return;
    (access->isWrite() ? canonicalUnknownStores : canonicalUnknownLoads)
        .push_back(operation);
  });
  for (Operation *load : canonicalUnknownLoads) {
    builder.setInsertionPoint(load);
    load->replaceAllUsesWith(
        LLVM::ZeroOp::create(builder, load->getLoc(),
                             load->getResult(0).getType()));
    load->erase();
  }
  for (Operation *store : canonicalUnknownStores)
    store->erase();
  // After the rewrites above: they hold for the fixed roots, while a queued
  // record can meet a destination whose old value is still unknown.
  inlineOrderedNBADrain(module, fastClone);
  // Keep the generated eval loop's hottest call boundaries on an I-cache line
  // regardless of unrelated runtime/string table growth: their placement at
  // the target's minimum function alignment would make steady-state
  // throughput depend on incidental section size.
  if (twoStateAlignment)
    for (LLVM::LLVMFuncOp function : {clone ? clone : source, fastClone})
      function.setAlignmentAttr(builder.getI64IntegerAttr(twoStateAlignment));
  for (LLVM::LLVMFuncOp function : {source, clone, fastClone}) {
    if (!function)
      continue;
    // Keep the generic table-dispatch barrier shared. The certified action
    // lists have no dispatch loop; let LLVM decide whether to inline them.
    if (keepOutOfLine)
      function->setAttr(
          "passthrough",
          builder.getArrayAttr({builder.getStringAttr("noinline")}));
    else if (auto passthrough =
                 function->getAttrOfType<ArrayAttr>("passthrough")) {
      SmallVector<Attribute> attributes;
      for (Attribute attribute : passthrough) {
        auto name = dyn_cast<StringAttr>(attribute);
        if (name && (name.getValue() == "noinline" ||
                     name.getValue() == "alwaysinline"))
          continue;
        attributes.push_back(attribute);
      }
      if (attributes.empty())
        function->removeAttr("passthrough");
      else
        function->setAttr("passthrough", builder.getArrayAttr(attributes));
    }
    function.walk([](Operation *operation) {
      detail::clearNativeLatchDestination(operation);
    });
  }

  return success();
}

/// A single indexed part-select is one update event (IEEE 1800-2023
/// 11.5.1, lrm-2023.txt:19012-19013,19022-19035 and 4.9.4, 3924-3929).
/// Enter `capture` from `from` unless the record at the queue loop's cursor
/// continues the assignment of the record before it; enter `resume` then.
/// Sparse staging can omit even the first or last lane. Within a group the
/// site is constant and lane numbers increase. A later execution of the same
/// site finds the root pending and stages every lane starting at zero
/// (pendingBeforeCapture).
static void guardNBAChunkBoundary(OpBuilder &builder, LLVM::LoadOp size,
                                  Block *from, Block *capture, Block *resume) {
  Location loc = size.getLoc();
  Value cursor = size->getBlock()->getArgument(0);
  Block *compare = builder.createBlock(capture);
  builder.setInsertionPointToEnd(from);
  Value zero = detail::llvmConstant(builder, loc, builder.getI32Type(), 0);
  Value first = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq,
                                      cursor, zero);
  Value end = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::uge,
                                    cursor, size);
  cf::CondBranchOp::create(builder, loc,
                           arith::OrIOp::create(builder, loc, first, end),
                           capture, compare);

  builder.setInsertionPointToStart(compare);
  Type i64 = builder.getI64Type();
  detail::EvalNBARecords records(builder, loc);
  Value index = arith::ExtUIOp::create(builder, loc, i64, cursor);
  Value prior = arith::SubIOp::create(
      builder, loc, index, detail::llvmConstant(builder, loc, i64, 1));
  Value previous = records.loadSite(records.at(prior));
  Value next = records.loadSite(records.at(index));
  // Compare the source and chunk tag together. Two scalar records of
  // the same site have equal keys, so they always start separate updates.
  Value mask =
      detail::llvmConstant(builder, loc, i64, ~detail::evalNBAChunkMask);
  Value previousKey = arith::AndIOp::create(builder, loc, previous, mask);
  Value nextKey = arith::AndIOp::create(builder, loc, next, mask);
  Value same = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq,
                                     previousKey, nextKey);
  Value advances = arith::CmpIOp::create(
      builder, loc, arith::CmpIPredicate::ult, previous, next);
  cf::CondBranchOp::create(builder, loc,
                           arith::AndIOp::create(builder, loc, same, advances),
                           resume, capture);
}

/// Define the publishing barrier, which captures the changes between
/// assignments (38.36.1, lrm-2023.txt:74042-74048; 4.6(b), 9.4.2). It is the
/// four-state barrier with a flag set: the barrier and its queue drain test
/// the flag at each boundary of an assignment, so that no second copy of
/// their commits exists for the few slots that begin with a new watch.
/// The two-state variants never publish. Call this after they are defined.
static LogicalResult materializeEvalPublishingNBACommit(ModuleOp module) {
  auto lookup = [&](StringRef name) {
    return module.lookupSymbol<LLVM::LLVMFuncOp>(name);
  };
  LLVM::LLVMFuncOp source = lookup(detail::staticNBACommitName);
  LLVM::LLVMFuncOp drain = lookup(detail::orderedNBADrainName);
  LLVM::LLVMFuncOp publishing = lookup(detail::staticNBACommitPublishingName);
  const bool publishes = publishing && publishing.isExternal();
  if (publishes && (!source || source.isExternal()))
    return publishing.emitError("NBA barrier variant has no defined source ")
           << detail::staticNBACommitName;

  // Each boundary, and whether it lies between the chunks of one queue.
  SmallVector<std::pair<LLVM::LoadOp, bool>> boundaries;
  for (LLVM::LLVMFuncOp function :
       {source, drain, lookup(detail::staticNBACommitTwoStateName),
        lookup(detail::staticNBACommitFastName)}) {
    if (!function)
      continue;
    const bool captures =
        publishes && (function == source || function == drain);
    function.walk([&](LLVM::LoadOp load) {
      bool record(
          schedule::remove<schedule::Field::EvalNbaRecordBoundary>(load));
      bool chunk(schedule::remove<schedule::Field::EvalNbaChunkBoundary>(load));
      if (captures && (record || chunk))
        boundaries.emplace_back(load, chunk);
    });
  }
  if (!publishes)
    return success();

  constexpr StringLiteral flagName = "__talos_eval_nba_publishing_v1";
  OpBuilder builder(source);
  Type i8 = builder.getI8Type(), i32 = builder.getI32Type();
  LLVM::GlobalOp::create(builder, source.getLoc(), i8, false,
                         LLVM::Linkage::Internal, flagName,
                         builder.getI8IntegerAttr(0), 1);
  auto flag = [&](Location location) -> Value {
    return LLVM::AddressOfOp::create(
        builder, location, LLVM::LLVMPointerType::get(module.getContext()),
        flagName);
  };
  auto isPublishing = [&](Location location) -> Value {
    Value value =
        LLVM::LoadOp::create(builder, location, i8, flag(location), 1);
    Value zero = detail::llvmConstant(builder, location, i8, 0);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 value, zero);
  };

  // Runs only in a slot with a new watch: keep it out of the hot layout.
  publishing.setLinkage(LLVM::Linkage::Internal);
  publishing->setAttr("passthrough",
                      builder.getArrayAttr({builder.getStringAttr("noinline"),
                                            builder.getStringAttr("cold")}));
  Block *entry = publishing.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  Location loc = publishing.getLoc();
  auto setFlag = [&](bool value) {
    Value bit = detail::llvmConstant(builder, loc, i8, value);
    LLVM::StoreOp::create(builder, loc, bit, flag(loc), 1);
  };
  setFlag(true);
  Value status =
      LLVM::CallOp::create(builder, loc, source, entry->getArguments())
          .getResult();
  setFlag(false);
  LLVM::ReturnOp::create(builder, loc, status);

  // The capture before the first record also separates the updates of this
  // barrier from the changes before it, so a publishing barrier enters the
  // drain with an empty queue too.
  source.walk([&](LLVM::CallOp call) {
    if (call.getCallee() != detail::orderedNBADrainName)
      return;
    auto test = cast<cf::CondBranchOp>(
        call->getBlock()->getSinglePredecessor()->getTerminator());
    assert(test.getTrueDest() == call->getBlock() &&
           "the barrier drains a queue that is not empty");
    builder.setInsertionPoint(test);
    Value publishes = isPublishing(test.getLoc());
    test.getConditionMutable().assign(arith::OrIOp::create(
        builder, test.getLoc(), test.getCondition(), publishes));
  });

  // The coordinator's capture after the barrier has declared its entry.
  const bool toVPI = bool(module.lookupSymbol(
      getNativeRuntimeSymbol(NativeRuntimeEntry::VpiCaptureNbaCommit)));
  // A failed capture stops the barrier where it stands, as a failed record
  // commit does: no later record is applied past a lost publication.
  for (auto [boundary, chunked] : boundaries) {
    Location location = boundary->getLoc();
    Block *before = boundary->getBlock();
    auto function = boundary->getParentOfType<LLVM::LLVMFuncOp>();
    Value context = function.getArgument(function == source ? 1 : 0);
    // The head of the queue's loop carries the index of the next record. A
    // fixed latch has none.
    Value next;
    if (!before->isEntryBlock() && before->getNumArguments() == 1 &&
        before->getArgument(0).getType() == i32)
      next = before->getArgument(0);
    Block *rest = before->splitBlock(chunked ? boundary->getNextNode()
                                             : boundary.getOperation());
    Block *capture = builder.createBlock(rest);
    Block *failed = builder.createBlock(rest);
    Block *taken = capture;
    if (chunked) {
      taken = builder.createBlock(capture);
      guardNBAChunkBoundary(builder, boundary, taken, capture, rest);
    }
    builder.setInsertionPointToEnd(before);
    cf::CondBranchOp::create(builder, location, isPublishing(location), taken,
                             ValueRange{}, rest, ValueRange{});
    builder.setInsertionPointToEnd(capture);
    Value captured = detail::emitNBACommitCapture(
        builder, location, module, context, toVPI, /*last=*/false, next);
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, captured,
        detail::llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, ok, rest, ValueRange{}, failed,
                             ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, captured);
  }
  return success();
}

LogicalResult materializeEvalTwoStateNBACommit(ModuleOp module) {
  llvm::StringMap<StringRef> redirects;
  if (failed(materializeEvalNBACommitVariants(
          module, detail::staticNBACommitName,
          detail::staticNBACommitTwoStateName, detail::staticNBACommitFastName,
          /*keepOutOfLine=*/true, /*twoStateAlignment=*/128, redirects)) ||
      failed(materializeEvalNBACommitVariants(
          module, detail::staticNBAPublicationName,
          detail::staticNBAPublicationTwoStateName,
          detail::staticNBAPublicationFastName, /*keepOutOfLine=*/false,
          /*twoStateAlignment=*/0, redirects)) ||
      failed(materializeEvalPublishingNBACommit(module)))
    return failure();
  // One walk over the barrier calls: callers of a canonical variant equal to
  // its source call the source, and a fast variant runs only in the NBA
  // region its specialization assumes.
  WalkResult calls = module.walk([&](LLVM::CallOp call) {
    std::optional<StringRef> callee = call.getCallee();
    if (!callee)
      return WalkResult::advance();
    if (auto redirect = redirects.find(*callee); redirect != redirects.end()) {
      call.setCallee(redirect->second);
      return WalkResult::advance();
    }
    if (*callee != detail::staticNBACommitFastName &&
        *callee != detail::staticNBAPublicationFastName)
      return WalkResult::advance();
    APInt region;
    if (call.getArgOperands().size() > 2 &&
        matchPattern(call.getArgOperands()[2], m_ConstantInt(&region)) &&
        region == TALOS_RT_REGION_NBA)
      return WalkResult::advance();
    call.emitError("a fast two-state NBA barrier runs only in the NBA region");
    return WalkResult::interrupt();
  });
  if (calls.wasInterrupted())
    return failure();
  for (const auto &redirect : redirects)
    if (auto declared =
            module.lookupSymbol<LLVM::LLVMFuncOp>(redirect.getKey()))
      if (declared.isExternal())
        declared.erase();
  return detail::materializeNativeNBAStaticPublicationCalls(module);
}

struct NativeBodyConversionInputs {
  NativeBodyConversionInputs(Operation *operation, AnalysisManager &)
      : layout("") {
    auto attribute = operation->getAttrOfType<StringAttr>("llvm.data_layout");
    if (attribute) {
      auto parsed = llvm::DataLayout::parse(attribute.getValue());
      if (parsed) {
        layout = std::move(*parsed);
        valid = true;
      } else {
        llvm::consumeError(parsed.takeError());
      }
    }
  }
  llvm::DataLayout layout;
  bool valid = false;
};

class ConvertNativeFunctionBodyPass final
    : public impl::ConvertNativeFunctionBodyPassBase<
          ConvertNativeFunctionBodyPass> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ConvertNativeFunctionBodyPass)
  ConvertNativeFunctionBodyPass() = default;
  ConvertNativeFunctionBodyPass(const ConvertNativeFunctionBodyPass &other)
      : ConvertNativeFunctionBodyPassBase(other) {}
  StringRef getArgument() const final {
    return "convert-native-function-body-to-llvm";
  }
  void runOnOperation() override {
    auto function = getOperation();
    if (function.isExternal()) {
      markAllAnalysesPreserved();
      return;
    }
    SmallVector<Operation *> integerPowers;
    function.walk([&](math::IPowIOp power) {
      integerPowers.push_back(power.getOperation());
    });
    if (!integerPowers.empty()) {
      RewritePatternSet powerPatterns(&getContext());
      powerPatterns.add<ExpandIntegerPower>(&getContext());
      GreedyRewriteConfig config;
      config.setStrictness(GreedyRewriteStrictness::ExistingOps)
          .setRegionSimplificationLevel(GreedySimplifyRegionLevel::Disabled)
          .enableFolding(false)
          .enableConstantCSE(false);
      if (failed(applyOpPatternsGreedily(
              integerPowers, FrozenRewritePatternSet(std::move(powerPatterns)),
              config)))
        return signalPassFailure();
    }
    Dialect *llvmDialect = getContext().getLoadedDialect<LLVM::LLVMDialect>();
    auto inventory = function.walk([&](Operation *operation) {
      if (operation != function.getOperation() &&
          operation->getDialect() != llvmDialect)
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (!inventory.wasInterrupted()) {
      if (integerPowers.empty())
        markAllAnalysesPreserved();
      return;
    }
    auto cached = getCachedParentAnalysis<NativeBodyConversionInputs>(
        function->getParentOfType<ModuleOp>());
    if (!cached || !cached->get().valid) {
      function.emitError("native body conversion requires cached ABI inputs");
      return signalPassFailure();
    }
    auto &inputs = cached->get();
    // A pass clone belongs to one MLIR worker. Reuse its conversion caches
    // between functions, without sharing mutable type caches across workers.
    if (!converter) {
      LowerToLLVMOptions options(&getContext());
      options.dataLayout = inputs.layout;
      converter = std::make_unique<LLVMTypeConverter>(&getContext(), options);
      converter->addConversion([this](Type type) -> std::optional<Type> {
        Type converted = convertProcessType(type, &getContext());
        return converted != type ? std::optional<Type>(converted)
                                 : std::nullopt;
      });
      addRuntimeToLLVMTypeConversions(*converter);
      RewritePatternSet localPatterns(&getContext());
      // The module pass already converted the entire func dialect. Its
      // call patterns look up ABI attributes on sibling functions.
      populateNativeBodyPatterns(*converter, localPatterns);
      patterns.emplace(std::move(localPatterns));
      target = std::make_unique<ConversionTarget>(getContext());
      target->addLegalDialect<LLVM::LLVMDialect>();
      target->addLegalOp<
          schedule::NativeByteAddressOp, schedule::NativeReadyReadOp,
          schedule::NativeReadyUpdateOp, schedule::NativeReadyCommitOp,
          schedule::NativeReadyMergeOp, schedule::NativeReadyWordLoadOp,
          schedule::NativeReadyWordStoreOp, schedule::NativeMaskLoadOp,
          schedule::NativeMaskStoreOp, schedule::NativeStateAddressOp,
          schedule::NativeStateWindowAddressOp, schedule::NativeStateLoadOp,
          schedule::NativeStateStoreOp, schedule::NativeNBAAccumulatorAddressOp,
          schedule::NativeNBAAccumulatorLoadOp,
          schedule::NativeNBAAccumulatorStoreOp, schedule::NativeNBAIndexLoadOp,
          schedule::NativeNBAIndexStoreOp, schedule::NativeLifecycleStartOp,
          schedule::NativeLifecycleFinishOp,
          schedule::NativeLifecycleShutdownOp, UnrealizedConversionCastOp>();
      target->markUnknownOpDynamicallyLegal([](Operation *operation) {
        return isa<LLVM::LLVMFuncOp>(operation);
      });
    }
    SmallVector<Operation *> roots;
    for (Block &block : function.getFunctionBody())
      for (Operation &operation : block)
        roots.push_back(&operation);
    if (failed(applyFullConversion(roots, *target, *patterns)))
      signalPassFailure();
  }

private:
  std::unique_ptr<LLVMTypeConverter> converter;
  std::optional<FrozenRewritePatternSet> patterns;
  std::unique_ptr<ConversionTarget> target;
};

class PrepareNativeLLVMFunctionsPass final
    : public impl::PrepareNativeLLVMFunctionsPassBase<
          PrepareNativeLLVMFunctionsPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    // The preparation pipeline's analysis ends with materialization, and
    // function passes may run in between, so take the stage, target and
    // timing facts from the module.
    if (!native::has<native::ProcessesMaterialized>(module)) {
      module.emitError(
          "LLVM coroutine conversion requires the native preparation pipeline");
      return signalPassFailure();
    }
    auto layoutAttr = module->getAttrOfType<StringAttr>("llvm.data_layout");
    if (!layoutAttr) {
      module.emitError("LLVM coroutine conversion requires a target layout");
      return signalPassFailure();
    }
    llvm::Expected<llvm::DataLayout> targetLayout =
        llvm::DataLayout::parse(layoutAttr.getValue());
    if (!targetLayout) {
      module.emitError() << "invalid LLVM data layout: "
                         << llvm::toString(targetLayout.takeError());
      return signalPassFailure();
    }
    // Keep readiness semantic until generated member calls have been inlined.
    // Otherwise each call/leaf inspection prematurely flushes its region.
    materializeNativeScheduleActions(module, /*coalesce=*/false,
                                     /*preserveReadiness=*/true);
    const llvm::DataLayout *parsed = &*targetLayout;
    bool detailedTiming = native::has<native::DebugTiming>(module);
    auto lastTiming = std::chrono::steady_clock::now();
    auto markTiming = [&](StringRef name) {
      if (!detailedTiming)
        return;
      auto now = std::chrono::steady_clock::now();
      llvm::errs() << "talos native preparation timing: " << name << ": "
                   << std::chrono::duration<double>(now - lastTiming).count()
                   << " s\n";
      lastTiming = now;
    };
    LowerToLLVMOptions options(&getContext());
    options.dataLayout = *parsed;
    LLVMTypeConverter converter(&getContext(), options);
    converter.addConversion([&](Type type) -> std::optional<Type> {
      Type converted = convertProcessType(type, &getContext());
      if (converted != type)
        return converted;
      return std::nullopt;
    });
    addRuntimeToLLVMTypeConversions(converter);
    if (failed(prepareRuntimeToLLVMByteGlobals(module))) {
      signalPassFailure();
      return;
    }
    markTiming("runtime byte-global inventory");

    // Runtime materializers may create immutable byte globals and runtime
    // calls may declare their C ABI entry points. Lower them serially before
    // converting independent function bodies so parallel workers only mutate
    // their own functions and symbol/global order remains deterministic.
    {
      RewritePatternSet runtimePatterns(&getContext());
      populateRuntimeToLLVMPatterns(converter, runtimePatterns);
      detail::populateNativeManagedRootToLLVMConversionPatterns(
          runtimePatterns);
      ConversionTarget runtimeTarget(getContext());
      runtimeTarget.addLegalDialect<LLVM::LLVMDialect>();
      runtimeTarget.addLegalOp<ModuleOp>();
      runtimeTarget.addIllegalDialect<runtime::TalosRuntimeDialect>();
      runtimeTarget.addIllegalOp<schedule::NativeScratchOp,
                                 schedule::NativeManagedRootPushOp,
                                 schedule::NativeManagedRootPopOp>();
      runtimeTarget.markUnknownOpDynamicallyLegal(
          [](Operation *) { return true; });
      // The module and every other operation are legal. Converting only the
      // children holding illegal operations visits those in the same order.
      SmallVector<Operation *> runtimeRoots =
          analysis::childrenContaining(module, [](Operation *operation) {
            return isa_and_nonnull<runtime::TalosRuntimeDialect>(
                       operation->getDialect()) ||
                   isa<schedule::NativeScratchOp,
                       schedule::NativeManagedRootPushOp,
                       schedule::NativeManagedRootPopOp>(operation);
          });
      if (!runtimeRoots.empty() &&
          failed(applyPartialConversion(runtimeRoots, runtimeTarget,
                                        std::move(runtimePatterns)))) {
        signalPassFailure();
        return;
      }
    }
    markTiming("serial runtime conversion");

    SmallVector<schedule::NativeObserverOp> deadObservers =
        analysis::collectInWalkOrder<schedule::NativeObserverOp>(
            module, [](schedule::NativeObserverOp observer) {
              return observer->use_empty();
            });
    for (auto observer : deadObservers)
      observer.erase();

    // Publish LLVM function shells before body workers run. Their physical
    // signatures are already fixed; converted calls must resolve to LLVM
    // symbols even while sibling bodies have not yet been converted.
    {
      RewritePatternSet shellPatterns(&getContext());
      populateFuncToLLVMFuncOpConversionPattern(converter, shellPatterns);
      ConversionTarget shellTarget(getContext());
      shellTarget.addIllegalOp<func::FuncOp>();
      shellTarget.markUnknownOpDynamicallyLegal(
          [](Operation *) { return true; });
      SmallVector<Operation *> shellRoots =
          analysis::childrenContaining(module, [](Operation *operation) {
            return isa<func::FuncOp>(operation);
          });
      if (!shellRoots.empty() &&
          failed(applyPartialConversion(shellRoots, shellTarget,
                                        std::move(shellPatterns))))
        return signalPassFailure();
    }
    markTiming("function shell conversion");
    // Calls and returns must change with their function shells: func.return
    // has a func.func parent constraint, and func.call verifies a func.func
    // callee. Leave a verifiable module at this public stage boundary. Every
    // symbol now exists and this step adds or removes none, so call lookups
    // share one symbol table instead of scanning the module per call.
    {
      SymbolTableCollection symbolTables;
      RewritePatternSet patterns(&getContext());
      populateSimulationCoroutineBodyToLLVMPatterns(converter, patterns,
                                                    &symbolTables);
      ConversionTarget signatureTarget(getContext());
      signatureTarget.addIllegalDialect<func::FuncDialect>();
      signatureTarget.markUnknownOpDynamicallyLegal(
          [](Operation *) { return true; });
      SmallVector<Operation *> signatureRoots =
          analysis::childrenContaining(module, [](Operation *operation) {
            return isa_and_nonnull<func::FuncDialect>(operation->getDialect());
          });
      if (!signatureRoots.empty() &&
          failed(applyPartialConversion(signatureRoots, signatureTarget,
                                        std::move(patterns))))
        return signalPassFailure();
    }
    markTiming("function ABI conversion");

    // Publish the immutable ABI inputs at the module barrier. The nested
    // llvm.func pipeline can now run using MLIR's native worker scheduling.
    getAnalysis<NativeBodyConversionInputs>();
    markAnalysesPreserved<NativeBodyConversionInputs>();
  }
};

/// Reports how long each step of a native stage takes, when the module asks
/// for timing diagnostics.
class NativeStepTiming {
public:
  explicit NativeStepTiming(ModuleOp module)
      : enabled(native::has<native::DebugTiming>(module)),
        last(std::chrono::steady_clock::now()) {}
  void mark(StringRef name) {
    if (!enabled)
      return;
    auto now = std::chrono::steady_clock::now();
    llvm::errs() << "talos native preparation timing: " << name << ": "
                 << std::chrono::duration<double>(now - last).count() << " s\n";
    last = now;
  }

private:
  bool enabled;
  std::chrono::steady_clock::time_point last;
};

class FinalizeNativeLLVMWrappersPass final
    : public impl::FinalizeNativeLLVMWrappersPassBase<
          FinalizeNativeLLVMWrappersPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    auto &inputs = getAnalysis<NativeBodyConversionInputs>();
    if (!inputs.valid) {
      module.emitError("native LLVM finalization requires a target layout");
      return signalPassFailure();
    }
    NativeStepTiming timing(module);
    LowerToLLVMOptions options(&getContext());
    options.dataLayout = inputs.layout;
    LLVMTypeConverter converter(&getContext(), options);
    converter.addConversion([&](Type type) -> std::optional<Type> {
      Type converted = convertProcessType(type, &getContext());
      return converted != type ? std::optional<Type>(converted) : std::nullopt;
    });
    addRuntimeToLLVMTypeConversions(converter);
    RewritePatternSet patterns(&getContext());
    populateSimulationCoroutineBodyToLLVMPatterns(converter, patterns);
    ConversionTarget target(getContext());
    target.addLegalDialect<LLVM::LLVMDialect>();
    target.addLegalOp<
        ModuleOp, UnrealizedConversionCastOp, schedule::NativeByteAddressOp,
        schedule::NativeReadyReadOp, schedule::NativeReadyUpdateOp,
        schedule::NativeReadyCommitOp, schedule::NativeReadyMergeOp,
        schedule::NativeReadyWordLoadOp, schedule::NativeReadyWordStoreOp,
        schedule::NativeMaskLoadOp, schedule::NativeMaskStoreOp,
        schedule::NativeStateAddressOp, schedule::NativeStateWindowAddressOp,
        schedule::NativeStateLoadOp, schedule::NativeStateStoreOp,
        schedule::NativeNBAAccumulatorAddressOp,
        schedule::NativeNBAAccumulatorLoadOp,
        schedule::NativeNBAAccumulatorStoreOp, schedule::NativeNBAIndexLoadOp,
        schedule::NativeNBAIndexStoreOp, schedule::NativeLifecycleStartOp,
        schedule::NativeLifecycleFinishOp,
        schedule::NativeLifecycleShutdownOp>();
    target.markUnknownOpDynamicallyLegal(
        [](Operation *operation) { return isa<LLVM::LLVMFuncOp>(operation); });
    FrozenRewritePatternSet frozenPatterns(std::move(patterns));
    // Function bodies are already LLVM IR. Visit only the module children
    // that still hold an illegal operation instead of legalizing every
    // operation of the design serially.
    SmallVector<Operation *> wrapperRoots =
        analysis::childrenContaining(module, [&](Operation *operation) {
          return !target.isLegal(operation);
        });
    if (!wrapperRoots.empty() &&
        failed(applyFullConversion(wrapperRoots, target, frozenPatterns))) {
      signalPassFailure();
      return;
    }
    timing.mark("wrapper conversion");
    SmallVector<UnrealizedConversionCastOp> unrealizedCasts =
        analysis::collectInWalkOrder<UnrealizedConversionCastOp>(module);
    SmallVector<UnrealizedConversionCastOp> remainingCasts;
    reconcileUnrealizedCasts(unrealizedCasts, &remainingCasts);
    if (!remainingCasts.empty()) {
      remainingCasts.front().emitError(
          "failed to reconcile staged runtime type conversion");
      signalPassFailure();
      return;
    }
    timing.mark("conversion cast reconciliation");
  }
};

class MaterializeNativeEvalRoutesPass final
    : public impl::MaterializeNativeEvalRoutesPassBase<
          MaterializeNativeEvalRoutesPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    NativeStepTiming timing(module);
    if (failed(materializeEvalFunctionRoutes(module))) {
      signalPassFailure();
      return;
    }
    timing.mark("eval function route materialization");
    if (failed(detail::materializeNativePromotionRangeIndex(module))) {
      signalPassFailure();
      return;
    }
    timing.mark("promotion range index materialization");
    if (failed(materializeEvalTwoStateNBACommit(module))) {
      signalPassFailure();
      return;
    }
    timing.mark("two-state NBA commit materialization");
    if (failed(materializeNativeObserverThunks(module))) {
      signalPassFailure();
      return;
    }
    if (failed(materializeNativeDPIExportThunks(module))) {
      signalPassFailure();
      return;
    }
    timing.mark("observer and DPI thunk materialization");
  }
};

class PublishNativeProofsPass final
    : public impl::PublishNativeProofsPassBase<PublishNativeProofsPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    NativeStepTiming timing(module);
    if (failed(detail::prepareNativeProofPublicationInputs(
            module, getAnalysisManager())) ||
        failed(detail::prepareNativeUnknownSummaryPublication(
            module, getAnalysisManager())))
      return signalPassFailure();
    // Unknown summary reports read the dynamic write ranges that proof
    // publication consumes.
    OpPassManager publications(ModuleOp::getOperationName());
    publications.nest<LLVM::LLVMFuncOp>().addPass(
        detail::createPublishNativeUnknownSummaryPass());
    publications.nest<LLVM::LLVMFuncOp>().addPass(
        detail::createPublishNativeFunctionProofsPass());
    if (failed(runPipeline(publications, module)) ||
        failed(detail::materializeNativePromotionWindows(module))) {
      signalPassFailure();
      return;
    }
    timing.mark("promotion write materialization");
  }
};

class MaterializeNativeEvalGroupBodiesPass final
    : public impl::MaterializeNativeEvalGroupBodiesPassBase<
          MaterializeNativeEvalGroupBodiesPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    NativeStepTiming timing(module);
    auto groupPromotions =
        detail::materializeNativeEvalGroupBodies(module, getAnalysisManager());
    if (failed(groupPromotions))
      return signalPassFailure();
    timing.mark("native activation group materialization");
    if (failed(lowerNativeScheduleActionsToLLVM(module)))
      return signalPassFailure();
    if (failed(materializeEvalGcLanes(module)) ||
        failed(verifyGeneratedEvalCallClosures(module)))
      return signalPassFailure();
    timing.mark("eval call closure verification");
    if (!(*groupPromotions)->diagnostics.empty()) {
      OpPassManager promotion(ModuleOp::getOperationName());
      promotion.nest<LLVM::LLVMFuncOp>().addPass(
          detail::createPromoteNativeGroupFunctionPass());
      if (failed(runPipeline(promotion, module)))
        return signalPassFailure();
    }
    // Results have independent ownership beyond the analysis manager's
    // pipeline lifetime. Workers only publish into their own stable slots.
    for (const auto &diagnostic : (*groupPromotions)->diagnostics)
      llvm::errs() << diagnostic;
    timing.mark("residual group promotion");
  }
};

class MaterializeNativeEvalTransactionsPass final
    : public impl::MaterializeNativeEvalTransactionsPassBase<
          MaterializeNativeEvalTransactionsPass> {
public:
  void getDependentDialects(DialectRegistry &registry) const override {
    Base::getDependentDialects(registry);
    registerBuiltinDialectTranslation(registry);
    registerLLVMDialectTranslation(registry);
  }

  void runOnOperation() override {
    ModuleOp module = getOperation();
    NativeStepTiming timing(module);
    if (failed(detail::materializeNativeEvalTransactions(module)))
      return signalPassFailure();
    detail::reuseQuietNBACuts(module);
    detail::elideQuietOwnerPolls(module);
    detail::lowerNativePrioritySignalPolls(module);
    detail::eliminateTwoStateUnknownPlane(module);
    timing.mark("native eval transaction materialization");
    schedule::specializeNativeValueFunctions(module);
    detail::materializeSmallValueTables(module);
    schedule::cacheNativePureCones(module);
    timing.mark("pure cone caching");
  }
};

class FinalizeNativeFunctionsPass final
    : public impl::FinalizeNativeFunctionsPassBase<
          FinalizeNativeFunctionsPass> {
public:
  void runOnOperation() override {
    ModuleOp module = getOperation();
    NativeStepTiming timing(module);
    // Last point where every state-plane write is a typed access.
    if (failed(detail::verifyNativeWriteFootprints(module, /*emitMarks=*/true)))
      return signalPassFailure();
    timing.mark("write footprint verification");
    auto partitionInventory =
        detail::prepareNativePartitionManifest(module, getAnalysisManager());
    if (failed(partitionInventory))
      return signalPassFailure();
    timing.mark("partition manifest inventory");
    // The remaining rewrites only inspect and mutate one function. Run them
    // as a nested pass so MLIR owns scheduling and the single-threaded path
    // uses precisely the same transformation.
    if (failed(detail::prepareNativeFunctionFinalizationInputs(
            module, getAnalysisManager())))
      return signalPassFailure();
    OpPassManager finalization(ModuleOp::getOperationName());
    auto &functions = finalization.nest<LLVM::LLVMFuncOp>();
    // Function finalization and LLVM translation see state and NBA
    // accumulator accesses as the LLVM memory accesses they stand for.
    functions.addPass(
        createLowerNativeStateAccessPass(LowerNativeStateAccessPassOptions{
            native::has<native::TwoState>(module)}));
    if (*partitionInventory)
      functions.addPass(detail::createInventoryNativeFunctionSymbolsPass());
    functions.addPass(detail::createNativeFunctionFinalizationPass());
    // Compact generated addresses, masks and repeated loads before LLVM IR
    // export. Scheduling, continuation frames and size-based inlining policy
    // must be finalized first: moving constants across a suspension earlier
    // would introduce live values missing from the canonical frame plan.
    if (auto optimization = native::get<native::OptimizationLevel>(module);
        optimization && optimization.getInt() > 0) {
      // Lowered predicates merge constant answers ahead of their branch; take
      // each constant edge to its successor before canonicalization drops
      // the bypassed blocks.
      functions.addPass(createTalosThreadConstantBranchesPass());
      functions.addPass(createTalosCanonicalizePass());
      functions.addPass(createCSEPass());
      functions.addPass(createWeightNativeClockedGuardsPass());
    }
    if (failed(runPipeline(finalization, module))) {
      signalPassFailure();
      return;
    }
    // Local NBA frames, priority polls and value helpers can all change
    // the call graph. Check the functions that will actually be emitted.
    if (failed(verifyGeneratedEvalCallClosures(module)))
      return signalPassFailure();
    schedule::remove<schedule::Field::EvalClosureRetryAllowed>(module);
    timing.mark("final eval call closure verification");
    if (*partitionInventory && failed(detail::publishNativePartitionManifest(
                                   module, **partitionInventory)))
      return signalPassFailure();
    native::remove<native::ProcessesMaterialized>(module);
    native::remove<native::OptimizationLevel>(module);
    ::talos::schedule::remove<::talos::schedule::Field::MaxInlineOps>(module);
    native::remove<native::MaxStateDomainFunctions>(module);
    native::remove<native::DisableTwoStateSpecialization>(module);
    native::remove<native::TwoState>(module);
    native::remove<native::DebugTiming>(module);
    timing.mark("native function finalization");
    if (failed(verify(module)))
      signalPassFailure();
    else
      timing.mark("final verification");
  }
};

class FinalizeNativeLLVMPass final
    : public impl::FinalizeNativeLLVMPassBase<FinalizeNativeLLVMPass> {
public:
  void runOnOperation() override {
    OpPassManager pipeline(ModuleOp::getOperationName());
    buildNativeLLVMFinalizationPipeline(pipeline);
    if (failed(runPipeline(pipeline, getOperation())))
      signalPassFailure();
  }
};

// Keep the original module entry point as a composition for existing explicit
// pipelines; production exposes the same stages to the pass manager.
class ConvertPreparedSimProcessesToLLVMCoroutinesPass final
    : public impl::ConvertPreparedSimProcessesToLLVMCoroutinesPassBase<
          ConvertPreparedSimProcessesToLLVMCoroutinesPass> {
public:
  void runOnOperation() override {
    OpPassManager pipeline(ModuleOp::getOperationName());
    pipeline.addPass(createPrepareNativeLLVMFunctionsPass());
    pipeline.nest<LLVM::LLVMFuncOp>().addPass(
        createConvertNativeFunctionBodyPass());
    buildNativeLLVMFinalizationPipeline(pipeline);
    if (failed(runPipeline(pipeline, getOperation())))
      signalPassFailure();
  }
};

} // namespace

void populateSimulationCoroutineToLLVMPatterns(
    const LLVMTypeConverter &converter, RewritePatternSet &patterns) {
  populateRuntimeToLLVMPatterns(converter, patterns);
  populateSimulationCoroutineBodyToLLVMPatterns(converter, patterns);
}

static void populateSimulationCoroutineBodyToLLVMPatterns(
    const LLVMTypeConverter &converter, RewritePatternSet &patterns,
    SymbolTableCollection *symbolTables) {
  populateNativeBodyPatterns(converter, patterns);
  populateFuncToLLVMConversionPatterns(converter, patterns, symbolTables);
}

namespace {
/// Calls the runtime for a real math function without an LLVM intrinsic.
template <typename OpTy>
class RealMathCallLowering final : public ConvertOpToLLVMPattern<OpTy> {
public:
  using ConvertOpToLLVMPattern<OpTy>::ConvertOpToLLVMPattern;

  LogicalResult
  matchAndRewrite(OpTy op, typename OpTy::Adaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (!op.getType().isF64())
      return failure();
    uint32_t function = TALOS_RT_DB_FMATH_HYPOT;
    if constexpr (std::is_same_v<OpTy, math::AsinhOp>)
      function = TALOS_RT_DB_FMATH_ASINH;
    else if constexpr (std::is_same_v<OpTy, math::AcoshOp>)
      function = TALOS_RT_DB_FMATH_ACOSH;
    else if constexpr (std::is_same_v<OpTy, math::AtanhOp>)
      function = TALOS_RT_DB_FMATH_ATANH;
    ValueRange operands = adaptor.getOperands();
    Value selector =
        LLVM::ConstantOp::create(rewriter, op.getLoc(), rewriter.getI32Type(),
                                 rewriter.getI32IntegerAttr(function));
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        op, TypeRange{rewriter.getF64Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::RealMath),
        ValueRange{selector, operands.front(), operands.back()});
    return success();
  }
};
} // namespace

static void populateNativeBodyPatterns(const LLVMTypeConverter &converter,
                                       RewritePatternSet &patterns) {
  populateContextRuntimeToLLVMConversionPattern(patterns, converter);
  arith::populateArithToLLVMConversionPatterns(converter, patterns);
  cf::populateControlFlowToLLVMConversionPatterns(converter, patterns);
  populateMathToLLVMConversionPatterns(converter, patterns);
  // Every other function of IEEE 1800-2023 Table 20-4 reaches an LLVM
  // intrinsic through the patterns above. The expansions of the math dialect
  // for these overflow or lose all digits where the C function does not.
  patterns.add<RealMathCallLowering<math::AsinhOp>,
               RealMathCallLowering<math::AcoshOp>,
               RealMathCallLowering<math::AtanhOp>,
               RealMathCallLowering<sim::SimRealHypotOp>>(converter);
  populateSCFToControlFlowConversionPatterns(patterns);
}

} // namespace talos

namespace talos {
#define GEN_PASS_DEF_PREPARENATIVESCHEDULEINPUTSPASS
#define GEN_PASS_DEF_PREPARENATIVEPROCESSFRAMESPASS
#define GEN_PASS_DEF_PREPARENATIVEMANAGEDROOTSPASS
#define GEN_PASS_DEF_PREPARENATIVEFRAGMENTSPASS
#define GEN_PASS_DEF_MATERIALIZENATIVEPROCESSESPASS
#include "talos/Conversion/Passes.h.inc"
namespace {
class PrepareNativeScheduleInputsPass final
    : public impl::PrepareNativeScheduleInputsPassBase<
          PrepareNativeScheduleInputsPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    if (auto cached = getCachedAnalysis<Analysis>();
        cached && cached->get().stage != Analysis::Stage::Empty) {
      getOperation().emitError("prepare-native-schedule-inputs requires native "
                               "pipeline phase Empty");
      return signalPassFailure();
    }
    // Lowering reuses a predeclared runtime entry (declareNativeRuntime), so
    // one of another type fails here, before anything calls it.
    if (failed(verifyNativeRuntimeDeclarations(getOperation())))
      return signalPassFailure();
    analysis::prepareIntegerRangeIPO(getOperation());
    auto &state = getAnalysis<Analysis>();
    if (state.stage != Analysis::Stage::Empty) {
      getOperation().emitError("prepare-native-schedule-inputs requires native "
                               "pipeline phase Empty");
      return signalPassFailure();
    }
    if (failed(state.initialize()))
      return signalPassFailure();
    state.stage = Analysis::Stage::Inputs;
    markAnalysesPreserved<Analysis>();
  }
};
// This worker is an ordinary function pass. MLIR controls scheduling and
// cloning, including --mlir-disable-threading and pass instrumentation.
class ThreadNativeProcessCFGPass final
    : public PassWrapper<ThreadNativeProcessCFGPass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ThreadNativeProcessCFGPass)
  StringRef getArgument() const final { return "thread-native-process-cfg"; }
  void runOnOperation() override {
    auto suspensions = getOperation().walk([](Operation *operation) {
      return sim::isSuspensionOp(operation) ? WalkResult::interrupt()
                                            : WalkResult::advance();
    });
    if (!suspensions.wasInterrupted()) {
      markAllAnalysesPreserved();
      return;
    }
    if (failed(threadProcessStateThroughCFG(getOperation())))
      signalPassFailure();
  }
};

class PrepareNativeFunctionFramePass final
    : public PassWrapper<PrepareNativeFunctionFramePass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PrepareNativeFunctionFramePass)
  StringRef getArgument() const final {
    return "prepare-native-function-frame";
  }
  void runOnOperation() override {
    auto &prepared = getAnalysis<detail::PreparedNativeProcessFrame>();
    if (!prepared.valid)
      return signalPassFailure();
    if (prepared.frame) {
      Builder builder(&getContext());
      for (const ProcessSuspension &suspension :
           prepared.frame->getSuspensions()) {
        schedule::set<schedule::Field::NativeContinuation>(
            suspension.operation,
            builder.getI32IntegerAttr(suspension.continuationID));
        schedule::set<schedule::Field::NativeWaitOffset>(
            suspension.operation,
            builder.getI64IntegerAttr(suspension.waitOffset));
        schedule::set<schedule::Field::NativeWaitSize>(
            suspension.operation,
            builder.getI64IntegerAttr(suspension.waitSize));
      }
    }
    markAnalysesPreserved<detail::PreparedNativeProcessFrame>();
  }
};

class PublishNativeFunctionFramePass final
    : public PassWrapper<PublishNativeFunctionFramePass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PublishNativeFunctionFramePass)
  StringRef getArgument() const final {
    return "publish-native-function-frame";
  }
  void runOnOperation() override {
    auto prepared = getCachedAnalysis<detail::PreparedNativeProcessFrame>();
    auto cached = getCachedParentAnalysis<detail::NativePipelineAnalysis>(
        getOperation()->getParentOfType<ModuleOp>());
    if (!prepared || !cached) {
      getOperation().emitError(
          "native frame publication requires the cached function analysis");
      return signalPassFailure();
    }
    const auto &state = cached->get();
    auto found = state.frameResults.find(getOperation());
    if (found == state.frameResults.end()) {
      getOperation().emitError("native frame publication has no result slot");
      return signalPassFailure();
    }
    // Preserve the canonical snapshot beyond the function pipeline lifetime.
    // Only this function's result object changes; the parent map is frozen.
    auto &result = *found->second;
    result.frame = std::move(prepared->get().frame);
    result.table = std::move(prepared->get().table);
    result.published = true;
    markAllAnalysesPreserved();
  }
};

void addNativeFunctionFramePasses(OpPassManager &functions) {
  functions.addPass(createTalosSimInstrumentReferenceLifetimesPass());
  functions.addPass(std::make_unique<ThreadNativeProcessCFGPass>());
  functions.addPass(std::make_unique<PrepareNativeFunctionFramePass>());
  functions.addPass(std::make_unique<PublishNativeFunctionFramePass>());
}

class PrepareNativeProcessFramesPass final
    : public impl::PrepareNativeProcessFramesPassBase<
          PrepareNativeProcessFramesPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("prepare-native-process-frames requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::State) {
      getOperation().emitError(
          "prepare-native-process-frames requires native pipeline phase State");
      return signalPassFailure();
    }
    if (failed(state.prepareFrameInputs()))
      return signalPassFailure();
    state.stage = Analysis::Stage::FrameInputs;
    OpPassManager pipeline(sim::SimDesignOp::getOperationName());
    addNativeFunctionFramePasses(pipeline.nest<sim::SimFuncOp>());
    for (auto design : getOperation().getOps<sim::SimDesignOp>())
      if (failed(runPipeline(pipeline, design)))
        return signalPassFailure();
    OpPassManager directFunctions(sim::SimFuncOp::getOperationName());
    addNativeFunctionFramePasses(directFunctions);
    for (auto function : getOperation().getOps<sim::SimFuncOp>())
      if (failed(runPipeline(directFunctions, function)))
        return signalPassFailure();
    if (failed(state.collectFrames()))
      return signalPassFailure();
    state.stage = Analysis::Stage::Frames;
    markAnalysesPreserved<Analysis>();
  }
};
class PrepareNativeManagedRootsPass final
    : public impl::PrepareNativeManagedRootsPassBase<
          PrepareNativeManagedRootsPass> {
public:
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("prepare-native-managed-roots requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Schedule) {
      getOperation().emitError("prepare-native-managed-roots requires native "
                               "pipeline phase Schedule");
      return signalPassFailure();
    }
    detail::elideFreshConstructorStores(getOperation());
    detail::specializePrivateClassFields(getOperation());
    detail::fuseManagedElementAccesses(getOperation());
    TalosSimInstrumentManagedRootsPassOptions rootOptions;
    rootOptions.polled = sim::has<sim::metadata::GCPolled>(getOperation());
    auto instrumentFunctions = [&]() -> LogicalResult {
      OpPassManager pipeline(sim::SimDesignOp::getOperationName());
      pipeline.nest<sim::SimFuncOp>().addPass(
          createTalosSimInstrumentManagedRootsPass(rootOptions));
      for (auto design : getOperation().getOps<sim::SimDesignOp>())
        if (failed(runPipeline(pipeline, design)))
          return failure();
      OpPassManager directFunctions(sim::SimFuncOp::getOperationName());
      directFunctions.addPass(
          createTalosSimInstrumentManagedRootsPass(rootOptions));
      for (auto function : getOperation().getOps<sim::SimFuncOp>())
        if (failed(runPipeline(directFunctions, function)))
          return failure();
      return success();
    };
    if (failed(state.prepareRoots(instrumentFunctions)))
      return signalPassFailure();
    state.stage = Analysis::Stage::Roots;
    markAnalysesPreserved<Analysis>();
  }
};
class PrepareNativeFragmentsPass final
    : public impl::PrepareNativeFragmentsPassBase<PrepareNativeFragmentsPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("prepare-native-fragments requires the native "
                               "preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::EvalVariants) {
      getOperation().emitError("prepare-native-fragments requires native "
                               "pipeline phase EvalVariants");
      return signalPassFailure();
    }
    if (!state.bytecodeOnly) {
      // Publish semantic call facts and fold after actor/frame/schedule proofs
      // have consumed the canonical SSA. Rewriting its phi inputs earlier
      // weakens activation memory facts and changes native scheduling quality.
      analysis::prepareIntegerRangeIPO(getOperation());
      // Anchor the dynamic pipelines below the module, retaining its frozen
      // NativePipelineAnalysis just as frame and root workers do.
      OpPassManager folding(sim::SimDesignOp::getOperationName());
      folding.nest<sim::SimFuncOp>().addPass(
          createFoldNativeScalarValuesPass());
      for (auto design : getOperation().getOps<sim::SimDesignOp>())
        if (failed(runPipeline(folding, design)))
          return signalPassFailure();
      OpPassManager directFunctions(sim::SimFuncOp::getOperationName());
      directFunctions.addPass(createFoldNativeScalarValuesPass());
      for (auto function : getOperation().getOps<sim::SimFuncOp>())
        if (failed(runPipeline(directFunctions, function)))
          return signalPassFailure();
    }
    auto threadStatuses = [&]() -> LogicalResult {
      return detail::threadRuntimeStatuses(getOperation(),
                                           getAnalysisManager());
    };
    if (failed(state.prepareFragments(threadStatuses)))
      return signalPassFailure();
    state.stage = Analysis::Stage::Fragments;
    markAnalysesPreserved<Analysis>();
  }
};
class MaterializeNativeProcessesPass final
    : public impl::MaterializeNativeProcessesPassBase<
          MaterializeNativeProcessesPass> {
  void runOnOperation() override {
    using Analysis = detail::NativePipelineAnalysis;
    auto cached = getCachedAnalysis<Analysis>();
    if (!cached) {
      getOperation().emitError("materialize-native-processes requires the "
                               "native preparation pipeline analysis");
      return signalPassFailure();
    }
    auto &state = cached->get();
    if (state.stage != Analysis::Stage::Resolved) {
      getOperation().emitError("materialize-native-processes requires native "
                               "pipeline phase Resolved");
      return signalPassFailure();
    }
    if (failed(state.materialize()))
      return signalPassFailure();
    if (succeeded(state.resolvedEval))
      state.resolvedEval->rankTrial = nullptr;
    state.stage = Analysis::Stage::Materialized;
    // Function passes may run before LLVM function preparation and end this
    // analysis; the module carries the stage instead.
    native::mark<native::ProcessesMaterialized>(getOperation());
    markAnalysesPreserved<Analysis>();
  }
};
} // namespace

} // namespace talos
