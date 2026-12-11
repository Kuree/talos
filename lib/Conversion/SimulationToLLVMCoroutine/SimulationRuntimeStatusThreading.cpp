//===- SimulationRuntimeStatusThreading.cpp - Thread runtime statuses ---===//

#include "NativeRuntimeCalls.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Pass/AnalysisManager.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMTHREADRUNTIMESTATUSESPASS
#include "talos/Conversion/Passes.h.inc"

namespace detail {

struct RuntimeStatusInputs {
  explicit RuntimeStatusInputs(Operation *operation) {
    auto module = cast<ModuleOp>(operation);
    sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
      orderedFunctions.push_back(function);
    });

    DenseMap<Operation *, llvm::StringMap<sim::SimFuncOp>> functionsByScope;
    for (sim::SimFuncOp function : orderedFunctions)
      functionsByScope[function->getParentOp()].try_emplace(
          function.getSymName(), function);
    auto lookupFunction = [&](sim::SimFuncOp caller,
                              StringRef name) -> sim::SimFuncOp {
      auto scope = functionsByScope.find(caller->getParentOp());
      if (scope == functionsByScope.end())
        return {};
      auto found = scope->second.find(name);
      return found == scope->second.end() ? sim::SimFuncOp{} : found->second;
    };

    DenseMap<Operation *, SmallVector<Operation *>> callers;
    llvm::SetVector<Operation *> mayFail;
    bool kills = false;
    bool disablesForks = false;
    for (sim::SimFuncOp function : orderedFunctions) {
      bool hasCheck = false;
      function.walk([&](Operation *operation) {
        // A kill, or a checked status that may already report one.
        auto check = dyn_cast<sim::SimStatusCheckOp>(operation);
        kills |= analysis::isProcessKill(operation) ||
                 (check && check.getCallerKill());
        // Control lowering has turned a disable fork into its runtime call
        // by now.
        disablesForks |=
            isa<sim::SimDisableChildrenOp>(operation) ||
            callsNativeRuntime(operation,
                               NativeRuntimeEntry::SchedulerDisableChildren);
        hasCheck |= isa<sim::SimStatusCheckOp, sim::SimProcessControlOp,
                        schedule::NativeProcessControlOp>(operation);
        // A pending deferred assertion report (IEEE 1800-2023 16.4.1) is a
        // cold runtime exit like $error, unless a generated activation queues
        // it inline (analysis::isDirectOutput); either route keeps the status
        // channel. Control lowering has already turned the enqueue into its
        // ABI call.
        hasCheck |=
            hasNativeRuntimeEffect(operation, native_runtime::ReportsStatus);
        // A $strobe display (21.2.2) is started the same way, as a cold
        // runtime exit of the activation. The spawn is a schedule.spawn by
        // now and keeps its marker.
        hasCheck |= sim::has<sim::metadata::PostponedDisplay>(operation);
        if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
          calls.push_back(call);
          if (sim::SimFuncOp callee =
                  lookupFunction(function, call.getCallee())) {
            callees[call.getOperation()] = callee.getOperation();
            callers[callee.getOperation()].push_back(function.getOperation());
          }
        } else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(operation)) {
          directCalls.push_back(call);
          if (sim::SimFuncOp callee =
                  lookupFunction(function, call.getCallee())) {
            callees[call.getOperation()] = callee.getOperation();
            callers[callee.getOperation()].push_back(function.getOperation());
          }
        }
      });
      if (hasCheck)
        mayFail.insert(function.getOperation());
    }
    for (size_t index = 0; index != mayFail.size(); ++index)
      for (Operation *caller : callers[mayFail[index]])
        mayFail.insert(caller);
    // IEEE 1800-2023 9.7: a kill may name the process that called it, also
    // from an exported subroutine a DPI call reenters (35.5.3), whose status
    // the call reports.
    if (kills)
      for (auto &[scope, functions] : functionsByScope) {
        analysis::TaskActivationAnalysis activations(
            scope, [](sim::SimDPICallOp) { return true; });
        bool exportsKill = activations.getDPIReentryFacts() &
                           analysis::TaskActivationAnalysis::KillsCaller;
        for (const auto &entry : functions) {
          sim::SimFuncOp function = entry.getValue();
          if (activations.has(function,
                              analysis::TaskActivationAnalysis::KillsCaller))
            mayKillCaller.insert(function);
          if (exportsKill)
            function.walk([&](sim::SimStatusCheckOp check) {
              if (check.getStatus().getDefiningOp<sim::SimDPICallOp>())
                reentryChecks.push_back(check);
            });
        }
      }
    // IEEE 1800-2023 35.5.1.5, 9.7, 9.6.3, 24.7: an exported task that a
    // context import task calls runs on the calling thread and may wait, so
    // another thread's kill, disable fork or $exit may end the caller while
    // its import call is still running; the call then reports that kill too.
    if (kills || disablesForks)
      for (sim::SimFuncOp function : orderedFunctions)
        function.walk([&](sim::SimStatusCheckOp check) {
          auto call = check.getStatus().getDefiningOp<sim::SimDPICallOp>();
          if (call && call.getIsContext() && call.getIsTask() &&
              !check.getCallerKill())
            reentryChecks.push_back(check);
        });

    for (sim::SimFuncOp function : orderedFunctions)
      if (mayFail.contains(function) &&
          (function.getEntryKind() == sim::EntryKind::Function ||
           function.getEntryKind() == sim::EntryKind::Observer))
        statusReturning.insert(function);
  }
  SmallVector<sim::SimFuncOp> orderedFunctions;
  DenseMap<Operation *, Operation *> callees;
  SmallVector<sim::SimCallOp> calls;
  SmallVector<sim::SimClassDirectCallOp> directCalls;
  llvm::DenseSet<Operation *> statusReturning;
  /// Functions that may kill the process that called them, directly or
  /// through a call: they may return TALOS_RT_PROCESS_KILLED_CURRENT.
  llvm::DenseSet<Operation *> mayKillCaller;
  /// Status checks of DPI calls whose reentry may kill the calling process.
  SmallVector<sim::SimStatusCheckOp> reentryChecks;
};

static LogicalResult threadFunctionRuntimeStatuses(sim::SimFuncOp function) {
  MLIRContext *context = function.getContext();
  IRRewriter localRewriter(context);
  SmallVector<sim::SimReturnOp> returns;
  SmallVector<sim::SimStatusCheckOp> checks;
  function.walk([&](Operation *operation) {
    if (auto returnOp = dyn_cast<sim::SimReturnOp>(operation))
      returns.push_back(returnOp);
    else if (auto check = dyn_cast<sim::SimStatusCheckOp>(operation))
      checks.push_back(check);
  });
  for (sim::SimReturnOp operation : returns) {
    localRewriter.setInsertionPoint(operation);
    Value zero = arith::ConstantOp::create(localRewriter, operation.getLoc(),
                                           localRewriter.getI32Type(),
                                           localRewriter.getI32IntegerAttr(0));
    SmallVector<Value> operands(operation.getOperands());
    operands.push_back(zero);
    auto replacement =
        sim::SimReturnOp::create(localRewriter, operation.getLoc(), operands);
    replacement->setDiscardableAttrs(operation->getDiscardableAttrDictionary());
    localRewriter.eraseOp(operation);
  }

  // Split after each check from the last one backwards. Every operation then
  // moves once, even when a fused block holds thousands of checks; splitting
  // forwards would move the remainder of the block again at every check.
  DenseMap<Operation *, Block *> continuations;
  for (sim::SimStatusCheckOp check : llvm::reverse(checks))
    continuations[check] =
        check->getBlock()->splitBlock(std::next(check->getIterator()));
  Value rootRecord =
      checks.empty() ? Value() : findManagedRootRangeRecord(function);
  for (sim::SimStatusCheckOp check : checks) {
    Block *continuation = continuations.lookup(check);
    Block *failure = new Block;
    function.getBody().push_back(failure);
    localRewriter.setInsertionPoint(check);
    Value ok = runtime::RTStatusIsOp::create(
        localRewriter, check.getLoc(), localRewriter.getI1Type(),
        check.getStatus(), runtime::StatusCode::Ok);
    cf::CondBranchOp::create(localRewriter, check.getLoc(), ok, continuation,
                             ValueRange{}, failure, ValueRange{});
    Value status = check.getStatus();
    bool pushFailure = check.getRootRangePush();
    localRewriter.eraseOp(check);

    localRewriter.setInsertionPointToStart(failure);
    SmallVector<Value> values;
    for (Type type : function.getResultTypes().drop_back()) {
      if (auto integer = dyn_cast<IntegerType>(type)) {
        values.push_back(arith::ConstantOp::create(
            localRewriter, function.getLoc(), integer,
            localRewriter.getIntegerAttr(integer, 0)));
        continue;
      }
      if (auto floating = dyn_cast<FloatType>(type)) {
        values.push_back(arith::ConstantOp::create(
            localRewriter, function.getLoc(), floating,
            localRewriter.getFloatAttr(floating, 0.0)));
        continue;
      }
      return function.emitError()
             << "cannot materialize a failure result for " << type;
    }
    values.push_back(runtime::RTStatusToBitsOp::create(
        localRewriter, function.getLoc(), localRewriter.getI32Type(), status));
    if (!pushFailure)
      emitManagedRootRangePop(localRewriter, function.getLoc(), function,
                              rootRecord);
    sim::SimReturnOp::create(localRewriter, function.getLoc(), values);
  }
  return success();
}

LogicalResult threadRuntimeStatuses(ModuleOp module, AnalysisManager manager) {
  MLIRContext *context = module.getContext();
  context->getOrLoadDialect<cf::ControlFlowDialect>();
  const auto &inputs = manager.getAnalysis<RuntimeStatusInputs>();
  // A DPI call reports the kill of its calling process by an exported
  // subroutine it reentered (IEEE 1800-2023 9.7, 35.5.3).
  for (sim::SimStatusCheckOp check : inputs.reentryChecks)
    check.setCallerKill(true);
  // Publish the complete call ABI before independent function CFG rewrites.
  OpBuilder builder(context);
  Type statusBitsType = builder.getI32Type();
  for (sim::SimFuncOp function : inputs.orderedFunctions) {
    if (!inputs.statusReturning.contains(function.getOperation()))
      continue;
    SmallVector<Type> results(function.getResultTypes());
    results.push_back(statusBitsType);
    function.setType(
        FunctionType::get(context, function.getArgumentTypes(), results));
    SmallVector<Attribute> resultAttrs;
    if (auto attrs = function.getResAttrs())
      llvm::append_range(resultAttrs, *attrs);
    while (resultAttrs.size() != results.size())
      resultAttrs.push_back(builder.getDictionaryAttr({}));
    function.setResAttrsAttr(builder.getArrayAttr(resultAttrs));
  }

  IRRewriter rewriter(context);
  for (sim::SimCallOp call : inputs.calls) {
    sim::SimFuncOp callee = dyn_cast_or_null<sim::SimFuncOp>(
        inputs.callees.lookup(call.getOperation()));
    if (!callee || !inputs.statusReturning.contains(callee.getOperation()))
      continue;
    SmallVector<Type> results(call.getResultTypes());
    results.push_back(statusBitsType);
    SmallVector<Attribute> resultAttrs;
    if (auto attrs = call.getResAttrs())
      llvm::append_range(resultAttrs, *attrs);
    while (resultAttrs.size() != results.size())
      resultAttrs.push_back(rewriter.getDictionaryAttr({}));
    rewriter.setInsertionPoint(call);
    auto replacement = sim::SimCallOp::create(
        rewriter, call.getLoc(), results, call.getCalleeAttr(),
        call.getOperands(), call.getArgAttrsAttr(),
        rewriter.getArrayAttr(resultAttrs));
    if (auto site = sim::get<sim::metadata::VpiCallSite>(call))
      sim::set<sim::metadata::VpiCallSite>(replacement, site);
    for (auto [oldResult, newResult] : llvm::zip_equal(
             call.getResults(), replacement.getResults().drop_back()))
      oldResult.replaceAllUsesWith(newResult);
    rewriter.setInsertionPointAfter(replacement);
    Value status = runtime::RTStatusFromBitsOp::create(
        rewriter, call.getLoc(), runtime::StatusType::get(context),
        replacement.getResults().back());
    sim::SimStatusCheckOp::create(
        rewriter, call.getLoc(), status, /*root_range_push=*/false,
        /*caller_kill=*/inputs.mayKillCaller.contains(callee.getOperation()));
    rewriter.eraseOp(call);
  }
  for (sim::SimClassDirectCallOp call : inputs.directCalls) {
    sim::SimFuncOp callee = dyn_cast_or_null<sim::SimFuncOp>(
        inputs.callees.lookup(call.getOperation()));
    if (!callee || !inputs.statusReturning.contains(callee.getOperation()))
      continue;
    SmallVector<Type> results(call.getResultTypes());
    results.push_back(statusBitsType);
    rewriter.setInsertionPoint(call);
    auto replacement = sim::SimClassDirectCallOp::create(
        rewriter, call.getLoc(), results, call.getCalleeAttr(),
        call.getReceiver(), call.getArguments());
    if (auto site = sim::get<sim::metadata::VpiCallSite>(call))
      sim::set<sim::metadata::VpiCallSite>(replacement, site);
    for (auto [oldResult, newResult] : llvm::zip_equal(
             call.getResults(), replacement.getResults().drop_back()))
      oldResult.replaceAllUsesWith(newResult);
    rewriter.setInsertionPointAfter(replacement);
    Value status = runtime::RTStatusFromBitsOp::create(
        rewriter, call.getLoc(), runtime::StatusType::get(context),
        replacement.getResults().back());
    sim::SimStatusCheckOp::create(
        rewriter, call.getLoc(), status, /*root_range_push=*/false,
        /*caller_kill=*/inputs.mayKillCaller.contains(callee.getOperation()));
    rewriter.eraseOp(call);
  }

  // Packed bodies still contain module-scoped LLVM symbols inside design
  // scopes. Keep this rewrite in the owning module phase until those ABI
  // references have a native representation that function verification can
  // resolve. Do not bypass verification with a manual parallel loop.
  for (sim::SimFuncOp function : inputs.orderedFunctions)
    if (inputs.statusReturning.contains(function) &&
        failed(threadFunctionRuntimeStatuses(function)))
      return failure();
  return success();
}

} // namespace detail

namespace {

class TalosSimThreadRuntimeStatusesPass
    : public impl::TalosSimThreadRuntimeStatusesPassBase<
          TalosSimThreadRuntimeStatusesPass> {
public:
  void runOnOperation() override {
    if (failed(detail::threadRuntimeStatuses(getOperation(),
                                             getAnalysisManager())))
      signalPassFailure();
  }
};

} // namespace
} // namespace talos
