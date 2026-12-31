//===- Inline.cpp - Talos-owned simulation inlining policy ------------===//

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/OperationAttributes.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Analysis/CallGraph.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/Inliner.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMINLINEPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

struct InlinePreset {
  uint64_t tinyCost;
  uint64_t specializationCost;
  uint64_t callerGrowthPercent;
  uint64_t callerGrowthConstant;
  uint64_t designGrowthPercent;
  uint64_t designGrowthConstant;
  unsigned iterations;
};

InlinePreset getPreset(unsigned level) {
  switch (level) {
  case 0:
    return {0, 0, 0, 0, 0, 0, 0};
  case 1:
    return {8, 0, 10, 8, 2, 32, 1};
  case 2:
    return {12, 48, 25, 24, 10, 128, 2};
  default:
    return {24, 96, 50, 64, 20, 512, 4};
  }
}

uint64_t addSaturating(uint64_t lhs, uint64_t rhs) {
  return rhs > std::numeric_limits<uint64_t>::max() - lhs
             ? std::numeric_limits<uint64_t>::max()
             : lhs + rhs;
}

uint64_t growthLimit(uint64_t baseline, uint64_t percent, uint64_t constant) {
  uint64_t proportional =
      percent && baseline > std::numeric_limits<uint64_t>::max() / percent
          ? std::numeric_limits<uint64_t>::max()
          : baseline * percent / 100;
  return addSaturating(baseline, addSaturating(proportional, constant));
}

uint64_t replaceCost(uint64_t current, uint64_t removed, uint64_t added) {
  if (removed > current)
    return std::numeric_limits<uint64_t>::max();
  return addSaturating(current - removed, added);
}

template <typename Callback>
void forEachDirectCall(sim::SimFuncOp function, Callback &&callback) {
  function.getBody().walk([&](Operation *operation) {
    if (isa<sim::SimFuncOp>(operation))
      return WalkResult::skip();
    if (auto call = dyn_cast<sim::SimCallOp>(operation))
      callback(call);
    return WalkResult::advance();
  });
}

llvm::DenseSet<Operation *>
computeRecursiveFunctions(const llvm::StringMap<sim::SimFuncOp> &functions) {
  DenseMap<Operation *, SmallVector<Operation *>> callees;
  for (const auto &entry : functions) {
    sim::SimFuncOp function = entry.getValue();
    if (function.isExternal())
      continue;
    forEachDirectCall(function, [&](sim::SimCallOp call) {
      auto callee = functions.find(call.getCallee());
      if (callee != functions.end())
        callees[function].push_back(callee->second);
    });
  }

  DenseMap<Operation *, unsigned> indices;
  DenseMap<Operation *, unsigned> lowlinks;
  llvm::SmallPtrSet<Operation *, 32> onStack;
  SmallVector<Operation *> stack;
  llvm::DenseSet<Operation *> recursive;
  unsigned nextIndex = 0;
  std::function<void(Operation *)> visit = [&](Operation *function) {
    unsigned index = nextIndex++;
    indices[function] = index;
    lowlinks[function] = index;
    stack.push_back(function);
    onStack.insert(function);

    // A copy: the map can grow in visit().
    for (Operation *callee : callees.lookup(function)) {
      auto found = indices.find(callee);
      if (found == indices.end()) {
        visit(callee);
        lowlinks[function] = std::min(lowlinks[function], lowlinks[callee]);
      } else if (onStack.contains(callee)) {
        lowlinks[function] = std::min(lowlinks[function], found->second);
      }
    }
    if (lowlinks[function] != index)
      return;

    SmallVector<Operation *> component;
    Operation *member;
    do {
      member = stack.pop_back_val();
      onStack.erase(member);
      component.push_back(member);
    } while (member != function);
    bool isRecursive = component.size() > 1;
    if (!isRecursive)
      for (Operation *callee : callees[function])
        isRecursive |= callee == function;
    if (isRecursive)
      recursive.insert(component.begin(), component.end());
  };

  for (const auto &entry : functions) {
    sim::SimFuncOp functionOp = entry.getValue();
    Operation *function = functionOp;
    if (!functionOp.isExternal() && !indices.contains(function))
      visit(function);
  }
  return recursive;
}

/// IEEE 1800-2023 13.3: a task without time control runs to completion inside
/// its caller's activation. Without VPI its activation has no observable
/// frame (37.12, 37.43), so enabling it is an ordinary call of a function copy
/// of the task, which every tier runs inside the caller's activation and the
/// inliner treats like any other function. Returns the enables replaced.
uint64_t callNonSuspendingTasks(sim::SimDesignOp design) {
  analysis::DPIEffectAnalysis effects(design);
  analysis::TaskActivationAnalysis activations(
      design, [&](sim::SimDPICallOp call) {
        return effects.mayReachDesignThroughExports(call);
      });
  // A task that may end its program (24.7) keeps its own activation, and so
  // does every task that enables it, although its $exit also ends its
  // caller as a kill of the caller does (9.7). A task that may end
  // the simulation (20.2, 20.10) becomes a copy whose caller polls instead,
  // below. Likewise for a disable of a named block outside the task
  // (9.6.2), whose exit the runtime takes through the caller's frame, for an
  // output format without a frozen scope (%m, 21.2.1.5), which names the code
  // unit it runs in, and for a class task, which has a synchronous native body
  // of its own (PrepareSynchronousNativeTasks).
  SymbolTable symbols(design);
  auto isPlain = [&](StringRef name) {
    auto task = symbols.lookup<sim::SimFuncOp>(name);
    return activations.isNonSuspending(task) &&
           !activations.has(task, analysis::TaskActivationAnalysis::
                                      KeepsActivation);
  };

  uint64_t nextCodeUnit = 1;
  DenseMap<uint64_t, uint64_t> scopes;
  for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>()) {
    if (unit.getId() == std::numeric_limits<uint64_t>::max())
      return 0;
    nextCodeUnit = std::max(nextCodeUnit, unit.getId() + 1);
    scopes[unit.getId()] = unit.getScopeId();
  }
  // The function copy of each task, created on first use.
  DenseMap<Operation *, sim::SimFuncOp> copies;
  auto getCopy = [&](sim::SimFuncOp task) {
    sim::SimFuncOp &copy = copies[task.getOperation()];
    if (copy)
      return copy;
    OpBuilder builder(task.getContext());
    builder.setInsertionPointAfter(task);
    copy = cast<sim::SimFuncOp>(builder.clone(*task));
    SmallString<64> base;
    (task.getSymName() + ".__talos_call").toVector(base);
    unsigned counter = 0;
    copy.setSymName(SymbolTable::generateSymbolName<64>(
        base,
        [&](StringRef candidate) { return symbols.lookup(candidate) != nullptr; },
        counter));
    symbols.insert(copy);
    SymbolTable::setSymbolVisibility(copy, SymbolTable::Visibility::Private);
    copy.setEntryKind(sim::EntryKind::Function);
    copy.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextCodeUnit));
    // Source bindings describe the task frame (static formals, output
    // destinations) for VPI (37.43); the copy has no frame to describe. Nor
    // is it a DPI export: C still enables the task itself (35.8).
    sim::remove<sim::metadata::Bindings>(copy);
    for (NamedAttribute attribute :
         llvm::to_vector(copy->getDiscardableAttrs()))
      if (isa_and_nonnull<dpi::DPIDialect>(attribute.getNameDialect()))
        copy->removeDiscardableAttr(attribute.getName());
    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimCodeUnitDeclOp::create(
        builder, task.getLoc(), nextCodeUnit,
        scopes.lookup(task.getCodeUnitId().value_or(0)),
        sim::EntryKind::Function, builder.getStringAttr(copy.getSymName()),
        builder.getStringAttr("nonsuspending task called as a function"),
        builder.getUnitAttr());
    ++nextCodeUnit;
    return copy;
  };
  // An always_comb or always_latch procedure is sensitive to what its tasks
  // write, unlike what its own statements and functions write (9.2.2.2.1).
  // Its implicit wait omits only the latter, so its enables keep the task's
  // own activation, which writes before the procedure waits again.
  SmallVector<sim::SimTaskCallOp> calls;
  design.walk([&](sim::SimTaskCallOp call) {
    auto caller = call->getParentOfType<sim::SimFuncOp>();
    if (caller.getEntryKind() != sim::EntryKind::AlwaysComb &&
        caller.getEntryKind() != sim::EntryKind::AlwaysLatch &&
        !call.getArguments().empty() &&
        isa<sim::ContextType>(call.getArguments().front().getType()) &&
        isPlain(call.getCallee()))
      calls.push_back(call);
  });
  uint64_t replaced = 0;
  // A copy's own enables join the worklist as the copy is created.
  while (!calls.empty()) {
    sim::SimTaskCallOp call = calls.pop_back_val();
    auto task = symbols.lookup<sim::SimFuncOp>(call.getCallee());
    bool created = !copies.contains(task.getOperation());
    sim::SimFuncOp copy = getCopy(task);
    if (created)
      copy.walk([&](sim::SimTaskCallOp nested) { calls.push_back(nested); });
    // A $finish, $stop or $fatal in the task, or in a subroutine it calls or
    // enables, ends the caller too (20.2, 20.10). The copy returns to the
    // caller like a function, so the caller polls as after any call that may
    // latch termination and skips the rest, its output copy-out included
    // (13.5).
    Location location = call.getLoc();
    OpBuilder builder(call);
    sim::SimCallOp::create(builder, location, TypeRange{},
                           FlatSymbolRefAttr::get(copy.getSymNameAttr()),
                           call.getArguments(), ArrayAttr{}, ArrayAttr{});
    if (activations.has(task, analysis::TaskActivationAnalysis::
                                  LatchesTermination)) {
      Block *terminate = builder.createBlock(call->getParentRegion());
      sim::SimReturnOp::create(builder, location, ValueRange{});
      builder.setInsertionPoint(call);
      Value requested = sim::SimTerminationRequestedOp::create(
          builder, location, builder.getI1Type(), call.getArguments().front());
      cf::CondBranchOp::create(builder, location, requested, terminate,
                               ValueRange{}, call.getContinuation(),
                               call.getContinuationOperands());
    } else {
      cf::BranchOp::create(builder, location, call.getContinuation(),
                           call.getContinuationOperands());
    }
    call.erase();
    ++replaced;
  }
  return replaced;
}

class TalosSimInlinePass final
    : public impl::TalosSimInlinePassBase<TalosSimInlinePass> {
public:
  using Base = impl::TalosSimInlinePassBase<TalosSimInlinePass>;
  using Base::Base;
  TalosSimInlinePass(const TalosSimInlinePass &other) : Base(other) {}

  void runOnOperation() override;

  static LogicalResult runPipelineHelper(Pass &pass, OpPassManager &pipeline,
                                         Operation *operation) {
    return cast<TalosSimInlinePass>(pass).runPipeline(pipeline, operation);
  }

private:
  Statistic considered{this, "considered", "direct calls considered"};
  Statistic inlined{this, "inlined", "calls selected and inlined"};
  Statistic emptyTasksEliminated{
      this, "empty-tasks-eliminated",
      "effect-free task transfers replaced by direct continuations"};
  Statistic synchronousTaskCalls{
      this, "synchronous-task-calls",
      "nonsuspending task enables replaced by function calls"};
  Statistic legalityRejected{this, "legality-rejected",
                             "calls rejected by simulation legality"};
  Statistic unprofitable{this, "unprofitable",
                         "legal calls rejected by profitability"};
  Statistic budgetRejected{this, "budget-rejected",
                           "profitable calls rejected by growth budgets"};
};

void TalosSimInlinePass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  if (optLevel > 3) {
    design.emitOpError("inliner optimization level must be between 0 and 3");
    return signalPassFailure();
  }
  // A retained graph proves that body fusion made no executable change. Late
  // site metadata makes every call intentionally ineligible for inlining, so
  // avoid rebuilding the call graph and rescanning every function only to
  // reject the complete inventory.
  if (design.getComputeGraphAttr())
    return;
  // A task call is a scheduler boundary, so MLIR's ordinary call inliner does
  // not see it.  An empty task has no activation state or effects to preserve:
  // transfer directly to the caller continuation before compute-graph
  // construction.  This also keeps harmless assertion stubs from forcing an
  // otherwise native actor through bytecode scheduling.
  if (optLevel != 0) {
    SymbolTable symbols(design);
    SmallVector<sim::SimTaskCallOp> emptyTaskCalls;
    design.walk([&](sim::SimTaskCallOp call) {
      sim::SimFuncOp callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (!callee || callee.isExternal() ||
          callee.getEntryKind() != sim::EntryKind::Task ||
          callee.getBody().getBlocks().size() != 1)
        return;
      Block &entry = callee.getBody().front();
      if (entry.getOperations().size() == 1 &&
          isa<sim::SimReturnOp>(entry.getTerminator()))
        emptyTaskCalls.push_back(call);
    });
    for (sim::SimTaskCallOp call : emptyTaskCalls) {
      OpBuilder builder(call);
      cf::BranchOp::create(builder, call.getLoc(), call.getContinuation(),
                           call.getContinuationOperands());
      call.erase();
      ++emptyTasksEliminated;
    }
    if (synchronousTasks)
      synchronousTaskCalls += callNonSuspendingTasks(design);
  }

  InlinePreset preset = getPreset(optLevel);
  auto overrideValue = [](int64_t option, uint64_t &value) {
    if (option >= 0)
      value = static_cast<uint64_t>(option);
  };
  overrideValue(tinyCost, preset.tinyCost);
  overrideValue(specializationCost, preset.specializationCost);
  overrideValue(callerGrowthPercent, preset.callerGrowthPercent);
  overrideValue(callerGrowthConstant, preset.callerGrowthConstant);
  overrideValue(designGrowthPercent, preset.designGrowthPercent);
  overrideValue(designGrowthConstant, preset.designGrowthConstant);
  if (maxIterations >= 0) {
    if (static_cast<uint64_t>(maxIterations) >
        std::numeric_limits<unsigned>::max()) {
      design.emitOpError("inliner max-iterations exceeds unsigned range");
      return signalPassFailure();
    }
    preset.iterations = static_cast<unsigned>(maxIterations);
  }

  llvm::StringMap<sim::SimFuncOp> functions;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    functions[function.getSymName()] = function;

  // A process control can dynamically suspend or kill the caller. It must be
  // moved into the process CFG before backend lowering, independent of the
  // requested optimization level. Compute the transitive zero-time call
  // closure so every boundary on a path to process.control is mandatory.
  llvm::SmallPtrSet<Operation *, 32> controlFunctions;
  DenseMap<Operation *, SmallVector<Operation *>> directCallers;
  SmallVector<Operation *> controlWorklist;
  for (auto &entry : functions) {
    sim::SimFuncOp function = entry.getValue();
    if (function.isExternal())
      continue;
    bool containsControl = false;
    function.getBody().walk([&](Operation *operation) {
      if (isa<sim::SimFuncOp>(operation))
        return WalkResult::skip();
      if (auto control = dyn_cast<sim::SimProcessControlOp>(operation))
        containsControl |=
            control.getKind() == sim::ProcessControlKind::Suspend;
      containsControl |= isa<sim::SimControlNonlocalExitOp>(operation);
      FlatSymbolRefAttr calleeAttr;
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        calleeAttr = call.getCalleeAttr();
      else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(operation))
        calleeAttr = call.getCalleeAttr();
      if (calleeAttr) {
        auto callee = functions.find(calleeAttr.getValue());
        // The update of a procedural assignment runs in a detached
        // process (4.9.2). A named disable in its observer cannot unwind
        // the statement that started it (9.6.2). Resolve the exit there.
        if (callee != functions.end() &&
            !schedule::has<schedule::Field::OverrideEvaluator>(callee->second))
          directCallers[callee->second.getOperation()].push_back(
              function.getOperation());
      }
      return WalkResult::advance();
    });
    if (containsControl && controlFunctions.insert(function).second)
      controlWorklist.push_back(function);
  }
  while (!controlWorklist.empty()) {
    Operation *callee = controlWorklist.pop_back_val();
    for (Operation *caller : directCallers[callee])
      if (controlFunctions.insert(caller).second)
        controlWorklist.push_back(caller);
  }
  llvm::StringSet<> controlFunctionNames;
  for (auto &entry : functions)
    if (controlFunctions.contains(entry.getValue()) &&
        !schedule::has<schedule::Field::OverrideEvaluator>(entry.getValue()))
      controlFunctionNames.insert(entry.getKey());
  if (optLevel == 0 && controlFunctions.empty())
    return;

  if (optLevel != 0) {
    if (failed(sim::normalizeClassDirectCalls(design)))
      return signalPassFailure();
  } else {
    SmallVector<sim::SimClassDirectCallOp> mandatoryDirectCalls;
    design.walk([&](sim::SimClassDirectCallOp call) {
      auto callee = functions.find(call.getCallee());
      if (callee != functions.end() &&
          controlFunctions.contains(callee->second.getOperation()))
        mandatoryDirectCalls.push_back(call);
    });
    for (sim::SimClassDirectCallOp call : mandatoryDirectCalls)
      if (failed(sim::normalizeClassDirectCall(call)))
        return signalPassFailure();
  }

  DenseMap<Operation *, uint64_t> callerBaselines;
  for (auto &entry : functions) {
    sim::SimFuncOp function = entry.getValue();
    if (!function.isExternal())
      callerBaselines[function.getOperation()] =
          analysis::getSimulationRegionCost(function.getBody());
  }

  uint64_t designBaseline = 0;
  for (auto [function, cost] : callerBaselines)
    designBaseline = addSaturating(designBaseline, cost);
  DenseMap<Operation *, uint64_t> callerCurrentCosts = callerBaselines;
  uint64_t currentDesignCost = designBaseline;
  DenseMap<Operation *, analysis::HandleFacts> provenanceCache;
  // Inlining rewrites function bodies only, so one driver index serves every
  // caller.
  std::optional<analysis::HandleDataflowAnalysis> designHandles;
  DenseMap<Operation *, uint64_t> regionCostCache;
  DenseMap<Operation *, bool> leafCache;
  llvm::DenseSet<uint64_t> selectedInlineIDs;
  static constexpr StringLiteral selectedInlineAttr =
      "__talos_inline_selection";

  CallGraph &callGraph = getAnalysis<CallGraph>();
  llvm::DenseSet<Operation *> recursiveFunctions =
      computeRecursiveFunctions(functions);
  bool designHasLateMetadata = sim::hasLateInlineMetadata(design);
  DenseMap<Operation *, sim::InlineLegality> calleeLegalities;
  for (auto &entry : functions) {
    sim::SimFuncOp function = entry.getValue();
    if (function.isExternal())
      continue;
    // These markers are consumed entirely during semantic lowering. They
    // normally remain unknown to optional inlining so existing optimization
    // choices stay stable, but they must not block the mandatory nonlocal-exit
    // closure. Preserve ClassMethod on the function itself for downstream
    // class-method passes after checking legality.
    FlatSymbolRefAttr savedClassMethod;
    if (controlFunctions.contains(function)) {
      sim::remove<sim::metadata::VoidFunction>(function);
      sim::remove<sim::metadata::ThisArgument>(function);
      sim::remove<sim::metadata::Constructor>(function);
      sim::remove<sim::metadata::PassesWritableReference>(function);
      savedClassMethod = sim::get<sim::metadata::ClassMethod>(function);
      if (savedClassMethod)
        sim::remove<sim::metadata::ClassMethod>(function);
    }
    sim::InlineLegality legality = sim::getInlineCalleeLegality(
        function, recursiveFunctions.contains(function), designHasLateMetadata);
    if (savedClassMethod)
      sim::set<sim::metadata::ClassMethod>(function, savedClassMethod);
    calleeLegalities[function] = legality;
    sim::set<sim::metadata::InlineLegalityCache>(
        function, IntegerAttr::get(IntegerType::get(function.getContext(), 32),
                                   static_cast<uint32_t>(legality)));
  }
  struct SymbolUseSummary {
    uint64_t count = 0;
    Operation *onlyUser = nullptr;
    bool invalidated = false;
  };
  DenseMap<Operation *, SymbolUseSummary> symbolUses;
  design.walk([&](Operation *user) {
    for (NamedAttribute named : analysis::collectAttributes(user))
      named.getValue().walk([&](SymbolRefAttr reference) {
        if (!reference.getNestedReferences().empty())
          return;
        auto function = functions.find(reference.getRootReference());
        if (function == functions.end())
          return;
        SymbolUseSummary &summary = symbolUses[function->second];
        ++summary.count;
        summary.onlyUser = summary.count == 1 ? user : nullptr;
      });
  });
  auto isOnlyDiscardableUse = [&](sim::SimFuncOp callee, sim::SimCallOp call) {
    if (SymbolTable::getSymbolVisibility(callee) !=
        SymbolTable::Visibility::Private)
      return false;
    SymbolUseSummary &summary = symbolUses[callee];
    return !summary.invalidated && summary.count == 1 &&
           summary.onlyUser == call;
  };
  auto invalidateClonedUses = [&](sim::SimFuncOp callee) {
    forEachDirectCall(callee, [&](sim::SimCallOp nestedCall) {
      auto nested = functions.find(nestedCall.getCallee());
      if (nested != functions.end())
        symbolUses[nested->second].invalidated = true;
    });
  };
  InlinerConfig config;
  unsigned mandatoryIterations =
      controlFunctions.empty() ? 0
                               : static_cast<unsigned>(std::min<size_t>(
                                     controlFunctions.size() + 1,
                                     std::numeric_limits<unsigned>::max()));
  config.setMaxInliningIterations(
      std::max(preset.iterations, mandatoryIterations));

  auto remark = [&](sim::SimCallOp call, const Twine &reason) {
    if (missedRemarks)
      call.emitRemark() << "not inlined: " << reason;
  };

  auto getLegality = [&](sim::SimCallOp call) {
    auto calleeIt = functions.find(call.getCallee());
    sim::SimFuncOp callee =
        calleeIt == functions.end() ? sim::SimFuncOp{} : calleeIt->second;
    auto legality = callee ? calleeLegalities.find(callee.getOperation())
                           : calleeLegalities.end();
    return sim::getInlineLegality(call, callee,
                                  legality == calleeLegalities.end()
                                      ? sim::InlineLegality::NotDefinedFunction
                                      : legality->second);
  };

  // MLIR rejects some calls (notably self-recursive calls and declarations)
  // before consulting the profitability callback. Classify the original call
  // inventory up front so every SimCall contributes deterministic policy
  // statistics and every legality miss can produce an Talos remark.
  llvm::SmallPtrSet<Operation *, 32> initialCalls;
  llvm::SmallPtrSet<Operation *, 32> initiallyRejected;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.isExternal())
      continue;
    forEachDirectCall(function, [&](sim::SimCallOp call) {
      initialCalls.insert(call);
      ++considered;
      sim::InlineLegality legality = getLegality(call);
      if (legality == sim::InlineLegality::Legal)
        return;
      initiallyRejected.insert(call);
      ++legalityRejected;
      remark(call, sim::getInlineLegalityReason(legality));
    });
  }

  auto profitability = [&](const Inliner::ResolvedCall &resolved) {
    CallOpInterface callInterface = resolved.call;
    auto call = dyn_cast<sim::SimCallOp>(callInterface.getOperation());
    if (!call)
      return false; // A spawn is an independent process edge.
    if (!initialCalls.contains(call))
      ++considered;
    if (initiallyRejected.contains(call))
      return false;
    sim::SimFuncOp caller = call->getParentOfType<sim::SimFuncOp>();
    auto calleeIt = functions.find(call.getCallee());
    sim::SimFuncOp callee =
        calleeIt == functions.end() ? sim::SimFuncOp{} : calleeIt->second;

    sim::InlineLegality legality = getLegality(call);
    if (legality != sim::InlineLegality::Legal) {
      ++legalityRejected;
      remark(call, sim::getInlineLegalityReason(legality));
      return false;
    }

    // At O0 only process-control propagation is enabled. Reject every other
    // call before computing region costs or walking the callee body; doing
    // that work for a large support library dominates mandatory inlining.
    if (optLevel == 0 && !controlFunctions.contains(callee.getOperation())) {
      ++unprofitable;
      remark(call, "optional inlining is disabled at optimization level 0");
      return false;
    }

    auto cost = regionCostCache.find(callee.getOperation());
    if (cost == regionCostCache.end())
      cost =
          regionCostCache
              .try_emplace(callee.getOperation(),
                           analysis::getSimulationRegionCost(callee.getBody()))
              .first;
    uint64_t calleeCost = cost->second;
    if (controlFunctions.contains(callee.getOperation())) {
      uint64_t callCost = analysis::getSimulationOperationCost(*call);
      uint64_t callerCurrent = callerCurrentCosts.lookup(caller.getOperation());
      uint64_t projectedCaller =
          replaceCost(callerCurrent, callCost, calleeCost);
      uint64_t projectedDesign =
          replaceCost(currentDesignCost, callCost, calleeCost);
      if (isOnlyDiscardableUse(callee, call) && calleeCost <= projectedDesign)
        projectedDesign -= calleeCost;
      uint64_t selectionID = selectedInlineIDs.size() + 1;
      selectedInlineIDs.insert(selectionID);
      call->setAttr(selectedInlineAttr,
                    IntegerAttr::get(IntegerType::get(call.getContext(), 64),
                                     selectionID));
      callerCurrentCosts[caller.getOperation()] = projectedCaller;
      currentDesignCost = projectedDesign;
      invalidateClonedUses(callee);
      regionCostCache.erase(caller.getOperation());
      leafCache.erase(caller.getOperation());
      provenanceCache.erase(caller.getOperation());
      return true;
    }

    auto [leafEntry, insertedLeaf] = leafCache.try_emplace(callee, true);
    if (insertedLeaf)
      forEachDirectCall(callee, [&, &leafEntry = leafEntry](sim::SimCallOp) {
        leafEntry->second = false;
      });
    bool leaf = leafEntry->second;
    bool tiny = leaf && calleeCost <= preset.tinyCost;
    bool specializes = false;
    if (preset.specializationCost && calleeCost <= preset.specializationCost) {
      auto cached = provenanceCache.find(caller.getOperation());
      if (cached == provenanceCache.end())
        cached =
            provenanceCache
                .try_emplace(caller.getOperation(),
                             (designHandles ? *designHandles
                                            : designHandles.emplace(design))
                                 .derive(caller))
                .first;
      const analysis::HandleFacts &actuals = cached->second;
      Block &entry = callee.getBody().front();
      for (auto [index, argument] : llvm::enumerate(entry.getArguments())) {
        if (argument.use_empty() || index >= call.getNumOperands())
          continue;
        Value actual = call.getOperand(index);
        auto provenance = actuals.find(actual);
        bool concreteDescriptor = provenance != actuals.end() &&
                                  (provenance->second.descriptor ||
                                   provenance->second.resource ==
                                       schedule::ComputeResourceKind::Local);
        if (matchPattern(actual, m_Constant()) || concreteDescriptor) {
          specializes = true;
          break;
        }
      }
      // Expose a conditional simulation exit to the caller's eval path
      // probe. The canonical activation must still take the exit on that
      // path (IEEE 1800-2023 20.2, 20.10), including when its argument is X.
      // The ordinary caller and design growth budgets apply to this clone.
      if (!tiny && !specializes && optLevel >= 3 && leaf &&
          !callee.getBody().hasOneBlock())
        specializes =
            callee
                .walk([](Operation *op) {
                  return isa<sim::SimStopOp, sim::SimFinishOp, sim::SimFatalOp>(
                             op)
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                })
                .wasInterrupted();
    }
    if (!tiny && !specializes) {
      ++unprofitable;
      remark(call,
             "callee is neither a tiny leaf nor a specialization candidate");
      return false;
    }

    uint64_t callCost = analysis::getSimulationOperationCost(*call);
    uint64_t callerCurrent = callerCurrentCosts.lookup(caller.getOperation());
    uint64_t projectedCaller = replaceCost(callerCurrent, callCost, calleeCost);
    uint64_t projectedDesign =
        replaceCost(currentDesignCost, callCost, calleeCost);
    bool eraseCallee = isOnlyDiscardableUse(callee, call);
    if (eraseCallee) {
      if (calleeCost > projectedDesign) {
        ++budgetRejected;
        remark(call, "weighted design cost accounting overflowed");
        return false;
      }
      projectedDesign -= calleeCost;
    }
    uint64_t callerLimit =
        growthLimit(callerBaselines.lookup(caller.getOperation()),
                    preset.callerGrowthPercent, preset.callerGrowthConstant);
    // An instance coordinator starts as a short call list, so a percentage of
    // its syntactic baseline is not a meaningful growth budget.  Individual
    // callees have already passed the normal tiny/specialization threshold;
    // allow a bounded instance body to form while leaving genuinely large RTL
    // processes outlined.
    if (::talos::schedule::has<
            ::talos::schedule::Field::EvalInstanceCoordinator>(caller))
      callerLimit = std::max(
          callerLimit,
          addSaturating(callerBaselines.lookup(caller.getOperation()), 4096));
    uint64_t designLimit =
        growthLimit(designBaseline, preset.designGrowthPercent,
                    preset.designGrowthConstant);
    if (projectedCaller > callerLimit || projectedDesign > designLimit) {
      ++budgetRejected;
      remark(call, "caller or design weighted-growth budget is exhausted");
      return false;
    }

    uint64_t selectionID = selectedInlineIDs.size() + 1;
    selectedInlineIDs.insert(selectionID);
    call->setAttr(
        selectedInlineAttr,
        IntegerAttr::get(IntegerType::get(call.getContext(), 64), selectionID));
    callerCurrentCosts[caller.getOperation()] = projectedCaller;
    currentDesignCost = projectedDesign;
    invalidateClonedUses(callee);
    regionCostCache.erase(caller.getOperation());
    leafCache.erase(caller.getOperation());
    provenanceCache.erase(caller.getOperation());
    return true;
  };

  Inliner inliner(design, callGraph, *this, getAnalysisManager(),
                  runPipelineHelper, config, profitability);
  LogicalResult result = inliner.doInlining();
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    sim::remove<sim::metadata::InlineLegalityCache>(function);
  llvm::DenseSet<uint64_t> remainingSelections;
  design.walk([&](sim::SimCallOp call) {
    if (auto selection = call->getAttrOfType<IntegerAttr>(selectedInlineAttr)) {
      remainingSelections.insert(selection.getValue().getZExtValue());
      call->removeAttr(selectedInlineAttr);
    }
  });
  for (uint64_t selection : selectedInlineIDs)
    if (!remainingSelections.contains(selection))
      ++inlined;

  bool residualControl = false;
  SmallVector<sim::SimCallOp> residualCalls;
  llvm::StringSet<> observerCallees;
  design.walk([&](sim::SimCallOp call) {
    if (!controlFunctionNames.contains(call.getCallee()))
      return;
    sim::InlineLegality legality = getLegality(call);
    // A wait observer cannot contain process.control. Keep the callable
    // copy for its evaluations, even when a process also inlines the call.
    if (legality == sim::InlineLegality::ObserverProcessControl) {
      observerCallees.insert(call.getCallee());
      return;
    }
    residualCalls.push_back(call);
  });

  SmallVector<sim::SimControlNonlocalExitOp> nonlocalExits;
  design.walk([&](sim::SimControlNonlocalExitOp exit) {
    nonlocalExits.push_back(exit);
  });

  // Collect functions that remain reachable at runtime after mandatory
  // inlining. A private class method retained solely by a method declaration
  // (e.g. for VPI reflection or a virtual signature whose only event calls
  // went through a read-reporting copy) is uncallable at runtime. Only an
  // exit that is left in a private function needs the search.
  const bool needsCallables =
      llvm::any_of(nonlocalExits, [](sim::SimControlNonlocalExitOp exit) {
        auto function = exit->getParentOfType<sim::SimFuncOp>();
        return function &&
               function.getEntryKind() == sim::EntryKind::Function &&
               SymbolTable::getSymbolVisibility(function) ==
                   SymbolTable::Visibility::Private;
      });
  SmallVector<sim::SimClassMethodDeclOp> classMethods;
  if (needsCallables)
    design.walk([&](sim::SimClassMethodDeclOp method) {
      classMethods.push_back(method);
    });
  auto collectExcludedOwners = [](Block *block, Value receiver) {
    llvm::SmallPtrSet<StringAttr, 8> excluded;
    llvm::SmallPtrSet<Block *, 8> seen;
    Block *cursor = block;
    while (cursor && seen.insert(cursor).second) {
      Block *pred = cursor->getUniquePredecessor();
      if (!pred || pred->empty())
        break;
      auto branch = dyn_cast<cf::CondBranchOp>(pred->getTerminator());
      if (!branch || branch.getFalseDest() != cursor)
        break;
      auto test =
          branch.getCondition().getDefiningOp<sim::SimClassIsInstanceOp>();
      if (!test || test.getObject() != receiver)
        break;
      excluded.insert(test.getTargetAttr().getAttr());
      cursor = pred;
    }
    return excluded;
  };
  llvm::StringSet<> runtimeCallableFunctions;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (dpi::has<dpi::Export>(function))
      runtimeCallableFunctions.insert(function.getSymName());
  }
  design.walk([&](Operation *op) {
    if (!needsCallables)
      return WalkResult::interrupt();
    if (isa<sim::SimFuncOp, sim::SimClassMethodDeclOp>(op))
      return WalkResult::advance();
    auto markVirtualTargets = [&](uint64_t signatureId, Value receiver) {
      auto excluded = collectExcludedOwners(op->getBlock(), receiver);
      for (sim::SimClassMethodDeclOp method : classMethods) {
        if (!method.getSignatureId() || *method.getSignatureId() != signatureId)
          continue;
        // If `is_instance receiver is Owner` was already proven false along the
        // unique path to this call (e.g. ReportCalleeReads' null fallback), no
        // object of Owner or any subclass of Owner can reach this call.
        if (excluded.contains(method.getOwnerAttr().getAttr()))
          continue;
        if (FlatSymbolRefAttr impl = method.getImplementationAttr())
          runtimeCallableFunctions.insert(impl.getValue());
      }
    };
    if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
      markVirtualTargets(call.getSignatureId(), call.getReceiver());
      return WalkResult::advance();
    }
    if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
      markVirtualTargets(call.getSignatureId(), call.getReceiver());
      return WalkResult::advance();
    }
    for (NamedAttribute named : analysis::collectAttributes(op))
      named.getValue().walk([&](SymbolRefAttr reference) {
        if (!reference.getNestedReferences().empty())
          return;
        if (functions.contains(reference.getRootReference()))
          runtimeCallableFunctions.insert(reference.getRootReference());
      });
    return WalkResult::advance();
  });

  // A function that performs a nonlocal named-block disable is inlined
  // mandatorily through its complete zero-time call chain. Resolve the
  // exceptional return only after that inlining: a dominating boundary is a
  // block owned by this activation, while a marker left in a task exits the
  // task without copyout so the runtime can restore an older caller frame.
  DominanceInfo dominance(design);
  for (sim::SimControlNonlocalExitOp exit : nonlocalExits) {
    sim::SimFuncOp function = exit->getParentOfType<sim::SimFuncOp>();
    if (!function)
      continue;
    sim::SimControlBoundaryOp target;
    function.walk([&](sim::SimControlBoundaryOp boundary) {
      auto enter =
          boundary.getActivation().getDefiningOp<sim::SimControlEnterOp>();
      if (!target && enter && enter.getTargetId() == exit.getTargetId() &&
          dominance.dominates(boundary.getBody(), exit->getBlock()))
        target = boundary;
    });
    if (target) {
      Operation *terminator = exit->getBlock()->getTerminator();
      OpBuilder builder(terminator);
      cf::BranchOp::create(builder, exit.getLoc(), target.getResume(),
                           target.getResumeOperands());
      terminator->erase();
      exit.erase();
      continue;
    }
    if (function.getEntryKind() != sim::EntryKind::Function) {
      // With no locally dominating target, the escape edge is reachable only
      // in a task whose runtime has prepared an older caller boundary, or in
      // a fork child, or a task it runs, that the disable killed with the
      // task or block it inherited (IEEE 1800-2023 9.6.2, 9.7). Either way
      // the activation ends here, a task without copying out its formals.
      // For a process entry the condition stays false (the target is
      // inactive or belongs to another logical process), so its inlined
      // return edge is simply the ordinary call continuation.
      if (function.getEntryKind() == sim::EntryKind::Task ||
          function.getEntryKind() == sim::EntryKind::Fork) {
        Operation *terminator = exit->getBlock()->getTerminator();
        OpBuilder builder(terminator);
        sim::SimReturnOp::create(builder, exit.getLoc(), ValueRange{});
        terminator->erase();
      }
      exit.erase();
      continue;
    }
    // An observer has no resumable control boundary. Disabling a sibling
    // leaves this call running (IEEE 1800-2023 9.6.2). If the waiter itself
    // ends, the runtime discards the result of the observer. The callable
    // escape edge already returns, just as it would in an inlined observer.
    // Likewise, a private function retained solely by an uncalled method
    // declaration cannot execute its escape edge at runtime.
    if (observerCallees.contains(function.getSymName()) ||
        (SymbolTable::getSymbolVisibility(function) ==
             SymbolTable::Visibility::Private &&
         !runtimeCallableFunctions.contains(function.getSymName()))) {
      exit.erase();
      continue;
    }
    result = failure();
    exit.emitOpError("nonlocal named-block exit did not inline into its owning "
                     "process or task activation");
  }
  design.walk([&](sim::SimProcessControlOp control) {
    sim::SimFuncOp function = control->getParentOfType<sim::SimFuncOp>();
    if (!function || function.getEntryKind() != sim::EntryKind::Function)
      return;
    // Kill can unwind the bytecode call stack and resume always continues
    // synchronously. Suspend alone requires a persistent callable CPS frame.
    if (control.getKind() != sim::ProcessControlKind::Suspend)
      return;
    residualControl = true;
    emitError(control.getLoc(), "cannot suspend a process from this function");
  });
  for (auto call : residualCalls) {
    StringRef reason = sim::getInlineLegalityReason(getLegality(call));
    // A suspension already diagnosed above explains the surviving call.
    if (residualControl && reason.empty())
      continue;
    call.emitOpError("cannot safely propagate process control through this "
                     "zero-time call: ")
        << (reason.empty() ? "mandatory inlining did not converge" : reason);
  }
  if (failed(result) || residualControl || !residualCalls.empty())
    signalPassFailure();
}

} // namespace
} // namespace talos
