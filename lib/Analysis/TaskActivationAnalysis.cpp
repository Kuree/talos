//===- TaskActivationAnalysis.cpp - What running a subroutine may do ------===//

#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

using namespace mlir;

namespace talos::analysis {
namespace {

using Fact = TaskActivationAnalysis::Fact;

/// Facts a task enable passes from the task to its caller, those a dynamic
/// dispatch or a DPI reentry passes through the status the callee returns,
/// and those an ordinary call passes, which the inliner can also give the
/// block exits of its callee.
constexpr uint16_t enableFacts =
    Fact::Suspends | Fact::KeepsActivation | Fact::LatchesTermination |
    Fact::ControlsProcesses | Fact::Writes | Fact::FollowsTime;
constexpr uint16_t indirectFacts = Fact::KillsCaller | Fact::ControlsProcesses |
                                   Fact::Writes | Fact::FollowsTime;
constexpr uint16_t callFacts = indirectFacts | Fact::ExitsCaller;

class SubroutineAnchor final
    : public GenericLatticeAnchorBase<SubroutineAnchor, Operation *> {
public:
  using Base::Base;
  Location getLoc() const override { return getValue()->getLoc(); }
  void print(raw_ostream &os) const override {
    os << "activation facts of "
       << cast<sim::SimFuncOp>(getValue()).getSymName();
  }
};

/// The subroutines of a symbol table that a call may run without naming
/// them: every class method body for a dynamic dispatch, whatever the
/// receiver's class (IEEE 1800-2023 8.20, 8.26), and every exported
/// subroutine for a DPI call that may reenter the design (35.5.3).
enum class IndirectCall : unsigned { Dispatch, DPIReentry };

class IndirectCallAnchor final
    : public GenericLatticeAnchorBase<IndirectCallAnchor,
                                      std::pair<Operation *, unsigned>> {
public:
  using Base::Base;
  Location getLoc() const override { return getValue().first->getLoc(); }
  void print(raw_ostream &os) const override {
    os << "activation facts of "
       << (getValue().second == unsigned(IndirectCall::Dispatch)
               ? "a dynamic dispatch"
               : "a DPI reentry");
  }
};

/// The facts of one subroutine: a bit set ordered by inclusion.
class SubroutineFacts final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  ChangeResult join(uint16_t more) {
    uint16_t next = facts | more;
    if (next == facts)
      return ChangeResult::NoChange;
    facts = next;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override { os << unsigned(facts); }
  uint16_t facts = 0;
};

/// A subroutine's own facts and the subroutines it reaches.
struct Summary {
  uint16_t local = 0;
  SmallVector<Operation *> enabled, called;
  /// Calls a class method through dynamic dispatch.
  bool dispatches = false;
  /// Makes a DPI call that may reenter the design.
  bool reenters = false;
};

/// The subroutines of a symbol table, its class method bodies and its
/// exported subroutines.
struct Subroutines {
  Operation *symbolTable = nullptr;
  llvm::MapVector<Operation *, Summary> summaries;
  DenseSet<Operation *> methods, exports;
  /// A class method implementation the symbol table cannot resolve to a body.
  bool unknownMethod = false;
};

/// Each subroutine anchors its facts: its own facts joined with the enable
/// facts of the tasks it enables and the call facts of the functions it
/// calls. A subroutine's entry depends on its callees' anchors. A dynamic
/// dispatch anchors the join of every class method body's facts, and a DPI
/// reentry that of every exported subroutine's; each passes its
/// indirect facts to the subroutines that make such calls.
class SubroutineFactsAnalysis final : public DataFlowAnalysis {
public:
  SubroutineFactsAnalysis(DataFlowSolver &solver,
                          const Subroutines &subroutines)
      : DataFlowAnalysis(solver), subroutines(subroutines) {
    registerAnchorKind<SubroutineAnchor>();
    registerAnchorKind<IndirectCallAnchor>();
  }

  LogicalResult initialize(Operation *) override {
    if (subroutines.unknownMethod)
      join(indirect(IndirectCall::Dispatch), TaskActivationAnalysis::allFacts);
    for (auto &[subroutine, summary] : subroutines.summaries)
      visitSubroutine(subroutine, summary);
    return success();
  }

  LogicalResult visit(ProgramPoint *point) override {
    if (!point->isBlockStart())
      return success();
    Operation *subroutine = point->getBlock()->getParentOp();
    auto found = subroutines.summaries.find(subroutine);
    if (found != subroutines.summaries.end())
      visitSubroutine(found->first, found->second);
    return success();
  }

private:
  void visitSubroutine(Operation *subroutine, const Summary &summary) {
    ProgramPoint *entry = getProgramPointBefore(
        &cast<sim::SimFuncOp>(subroutine).getBody().front());
    auto of = [&](LatticeAnchor anchor) {
      return getOrCreateFor<SubroutineFacts>(entry, anchor)->facts;
    };
    uint16_t facts = summary.local;
    for (Operation *task : summary.enabled)
      facts |= of(getLatticeAnchor<SubroutineAnchor>(task)) & enableFacts;
    for (Operation *function : summary.called)
      facts |= of(getLatticeAnchor<SubroutineAnchor>(function)) & callFacts;
    if (summary.dispatches)
      facts |= of(indirect(IndirectCall::Dispatch)) & indirectFacts;
    if (summary.reenters)
      facts |= of(indirect(IndirectCall::DPIReentry)) & indirectFacts;
    if (facts & Fact::ExitsCaller)
      facts |= Fact::KeepsActivation;
    auto *state = getOrCreate<SubroutineFacts>(
        getLatticeAnchor<SubroutineAnchor>(subroutine));
    join(state, facts);
    if (subroutines.methods.contains(subroutine))
      join(indirect(IndirectCall::Dispatch), state->facts);
    if (subroutines.exports.contains(subroutine))
      join(indirect(IndirectCall::DPIReentry), state->facts);
  }

  LatticeAnchor indirect(IndirectCall kind) {
    return getLatticeAnchor<IndirectCallAnchor>(
        std::pair{subroutines.symbolTable, unsigned(kind)});
  }
  void join(LatticeAnchor anchor, uint16_t facts) {
    join(getOrCreate<SubroutineFacts>(anchor), facts);
  }
  void join(SubroutineFacts *state, uint16_t facts) {
    propagateIfChanged(state, state->join(facts));
  }

  const Subroutines &subroutines;
};

/// Whether `reference` selects from storage that this activation allocated.
bool isOwnStorage(Value reference) {
  while (Operation *definition = reference.getDefiningOp()) {
    if (isa<sim::SimRefAllocOp>(definition))
      return true;
    if (!isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
             sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(definition))
      return false;
    reference = definition->getOperand(0);
  }
  return false;
}

} // namespace

bool mayWriteState(Operation *operation) {
  if (auto call = dyn_cast<sim::SimDPICallOp>(operation))
    return !call.getIsPure();
  if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp,
          sim::SimClassVirtualCallOp, schedule::NativeSynchronousClassCallOp>(
          operation))
    return false;
  if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
    return !isOwnStorage(store.getReference());
  // An evaluation that ends the simulation with an error message, as the use of
  // a null virtual interface does, is not made again.
  if (isa<sim::SimFatalOp, sim::SimDisplayOp>(operation))
    return llvm::none_of(*operation->getBlock(), [](Operation &other) {
      return isa<sim::SimFatalOp>(other);
    });
  // These only state that they count samples in order.
  if (isa<sim::SimCoverageQueryDefinitionOp, sim::SimCoverageQueryInstanceOp,
          sim::SimCovergroupInstanceQueryOp, sim::SimCovergroupTypeQueryOp,
          sim::SimFunctionalCoverageGetOp>(operation))
    return false;
  // Bookkeeping of the activation or the evaluation, and fresh strings.
  if (isa<sim::SimRefReleaseOwnerOp, sim::SimStatusCheckOp,
          sim::SimTerminationRequestedOp, sim::SimControlEnterOp,
          sim::SimControlBoundaryOp, sim::SimControlLeaveOp,
          sim::SimControlEscapePendingOp, sim::SimObserverReadsBeginOp,
          sim::SimObserverReadsDiscardOp, sim::SimObserverManagedReadOp>(
          operation) ||
      sim::isInlineStringOperation(operation))
    return false;
  // Nested operations are visited on their own.
  if (operation->hasTrait<OpTrait::HasRecursiveMemoryEffects>())
    return false;
  auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!effects)
    return !isa<sim::SimReturnOp, cf::BranchOp, cf::CondBranchOp, cf::SwitchOp>(
        operation);
  SmallVector<MemoryEffects::EffectInstance> instances;
  effects.getEffects(instances);
  return llvm::any_of(instances,
                      [](const MemoryEffects::EffectInstance &instance) {
                        return isa<MemoryEffects::Write>(instance.getEffect());
                      });
}

namespace {

/// Whether `value` reaches displays only. No result depends on it then.
bool onlyDisplayed(Value value) {
  SmallVector<Value> work{value};
  DenseSet<Value> visited{value};
  while (!work.empty())
    for (Operation *user : work.pop_back_val().getUsers()) {
      if (isa<sim::SimDisplayOp>(user))
        continue;
      if (user->getNumRegions() != 0 || user->getNumResults() == 0 ||
          !isMemoryEffectFree(user))
        return false;
      for (Value result : user->getResults())
        if (visited.insert(result).second)
          work.push_back(result);
    }
  return true;
}

/// Clocked-sample site IDs produced by a Preponed dynamic sampler (IEEE
/// 1800-2023 16.5.1): its entry block seeds the ring of depth 1, and a
/// Postponed observer wait updates the same site whenever its source changes.
DenseSet<int64_t> collectSampledDynamicSites(Region &body) {
  DenseSet<int64_t> sites;
  for (sim::SimFuncOp function : body.getOps<sim::SimFuncOp>()) {
    if (function.getBody().empty())
      continue;
    DenseSet<int64_t> initialized;
    for (Operation &operation : function.getBody().front())
      if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(operation);
          update && update.getDepth() == 1)
        initialized.insert(update.getId());
    if (initialized.empty())
      continue;
    function.walk([&](sim::SimSuspendObserveOp wait) {
      if (!wait.getConditions().empty() || wait.getPrimaries().size() != 1)
        return;
      auto region = wait.getResumeRegion();
      if (!region || *region != sim::EventRegion::Postponed)
        return;
      for (Operation &operation : *wait.getContinuation())
        if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(operation);
            update && update.getDepth() == 1 &&
            initialized.contains(update.getId()))
          sites.insert(update.getId());
    });
  }
  return sites;
}

/// Whether a result of `operation` may differ from one time step to the next
/// while no state that it names changes. Calls pass on what their callees do.
bool mayFollowTime(Operation *operation,
                   const DenseSet<int64_t> &sampledDynamicSites) {
  if (operation->getNumResults() == 0 || isa<CallOpInterface>(operation))
    return false;
  // These name the activation or what it watches, or attempt an action.
  if (isa<sim::SimManagedWatchOp, sim::SimManagedWatchNullOp,
          sim::SimTerminationRequestedOp, sim::SimProcessCurrentOp,
          sim::SimProgramOwnedOp, sim::SimSemaphoreTryGetOp,
          sim::SimStochasticQueueOp, sim::SimClassDirectCallOp,
          sim::SimClassVirtualCallOp, sim::SimClassDispatchTargetsOp,
          sim::SimCallOp, sim::SimDPICallOp, sim::SimTaskCallOp,
          sim::SimSpawnOp>(operation))
    return false;
  // The event is a dependency: a monitor looks again in the time step after a
  // trigger, when the state has ended (15.5.3). It follows sampled values,
  // strengths, random states, and process status changes on its own
  // (simulation.monitor.read, managed process_state watches; IEEE 1800-2023
  // 9.7, 18.13.4, 21.2.3).
  if (isa<sim::SimEventTriggeredOp, sim::SimSampledReadOp,
          sim::SimProcessStatusOp, sim::SimProcessRandomStateOp,
          sim::SimStringOutputFormatOp, sim::SimObserverBindOp,
          sim::SimMonitorCurrentOp, sim::SimMonitorEnabledOp,
          sim::SimMonitorChangedOp>(operation))
    return false;
  if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(operation);
      read && read.getStrictlyPrior() && read.getDepth() == 1 &&
      read.getAge() == 0 && sampledDynamicSites.contains(read.getId()))
    return false;
  auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!effects)
    return false;
  SmallVector<MemoryEffects::EffectInstance> instances;
  effects.getEffectsOnResource(sim::SchedulerResource::get(), instances);
  return llvm::any_of(instances,
                      [](const MemoryEffects::EffectInstance &instance) {
                        return isa<MemoryEffects::Read>(instance.getEffect());
                      }) &&
         !llvm::all_of(operation->getResults(), onlyDisplayed);
}

/// The facts `operation` gives the subroutine that contains it.
uint16_t localFacts(Operation *operation,
                    llvm::function_ref<bool(sim::SimDPICallOp)> dpiMayReenter,
                    const DenseSet<int64_t> &sampledDynamicSites) {
  uint16_t facts = 0;
  if (isa<sim::SimTaskCallOp>(operation))
    facts |= Fact::EnablesTask;
  else if (sim::isSuspensionOp(operation) ||
           isa<sim::SimSpawnOp, sim::SimClassVirtualTaskCallOp,
               sim::SimControlEnterOp, sim::SimControlDisableOp,
               sim::SimProcessControlOp>(operation))
    facts |= Fact::Suspends;
  else if (auto call = dyn_cast<sim::SimDPICallOp>(operation);
           call && dpiMayReenter(call))
    facts |= Fact::Suspends;
  auto display = dyn_cast<sim::SimDisplayOp>(operation);
  auto format = dyn_cast<sim::SimStringOutputFormatOp>(operation);
  if ((display && !display.getScopeAttr()) ||
      (format && !format.getScopeAttr()) ||
      isa<sim::SimProgramExitOp>(operation))
    facts |= Fact::KeepsActivation;
  if (isa<sim::SimControlNonlocalExitOp>(operation))
    facts |= Fact::ExitsCaller;
  // IEEE 1800-2023 20.2, 20.10: $finish and $fatal end the simulation; $stop
  // suspends it, which ends it under the batch policy that the synchronous
  // task rewrite requires (no interactive VPI client). The rest of the caller
  // must not run then; a poll after the call ends it as after a function
  // that may request termination.
  if (isa<sim::SimFinishOp, sim::SimStopOp, sim::SimFatalOp,
          sim::SimTerminationRequestedOp>(operation))
    facts |= Fact::LatchesTermination;
  // A checked status that may report a killed caller is returned in turn.
  auto check = dyn_cast<sim::SimStatusCheckOp>(operation);
  if (isProcessKill(operation) || (check && check.getCallerKill()))
    facts |= Fact::KillsCaller | Fact::ControlsProcesses;
  // IEEE 1800-2023 9.6.2: a lexical disable of an activation the subroutine
  // entered itself exits a block of its own activation; any other disable may
  // end another process's block or task.
  auto ownActivation = [](bool hierarchical, Value activation) {
    return !hierarchical && activation &&
           activation.getDefiningOp<sim::SimControlEnterOp>();
  };
  auto disable = dyn_cast<sim::SimControlDisableOp>(operation);
  auto selected = dyn_cast<sim::SimControlDisableSelectedOp>(operation);
  // $exit kills every process of its program (24.7).
  if (isa<sim::SimProcessControlOp, schedule::NativeProcessControlOp,
          sim::SimDisableChildrenOp, sim::SimProgramExitOp>(operation) ||
      (disable &&
       !ownActivation(disable.getHierarchical(), disable.getActivation())) ||
      (selected &&
       !ownActivation(selected.getHierarchical(), selected.getActivation())))
    facts |= Fact::ControlsProcesses;
  if (mayWriteState(operation))
    facts |= Fact::Writes;
  if (mayFollowTime(operation, sampledDynamicSites))
    facts |= Fact::FollowsTime;
  return facts;
}

} // namespace

bool isProcessKill(Operation *operation) {
  auto control = dyn_cast<sim::SimProcessControlOp>(operation);
  auto native = dyn_cast<schedule::NativeProcessControlOp>(operation);
  // IEEE 1800-2023 24.7: $exit terminates every thread of its program, the
  // one running it included.
  return (control && control.getKind() == sim::ProcessControlKind::Kill) ||
         (native && native.getKind() == sim::ProcessControlKind::Kill) ||
         isa<sim::SimProgramExitOp>(operation);
}

TaskActivationAnalysis::TaskActivationAnalysis(
    Operation *symbolTable,
    llvm::function_ref<bool(sim::SimDPICallOp)> dpiMayReenter) {
  if (!symbolTable || !symbolTable->hasTrait<OpTrait::SymbolTable>() ||
      symbolTable->getRegion(0).empty())
    return;
  Region &body = symbolTable->getRegion(0);
  SymbolTable symbols(symbolTable);
  // The subroutine with a body that `name` resolves to, if any.
  auto resolve = [&](StringRef name, bool task) -> Operation * {
    auto callee = symbols.lookup<sim::SimFuncOp>(name);
    if (!callee || callee.isExternal() ||
        (task && callee.getEntryKind() != sim::EntryKind::Task))
      return nullptr;
    return callee;
  };
  Subroutines subroutines;
  subroutines.symbolTable = symbolTable;
  auto &summaries = subroutines.summaries;
  const DenseSet<int64_t> sampledDynamicSites =
      collectSampledDynamicSites(body);
  DenseMap<Operation *, SmallVector<Operation *>> enables;
  SmallVector<Operation *> functions;
  for (auto function : body.getOps<sim::SimFuncOp>()) {
    if (function.isExternal())
      continue;
    Summary &summary = summaries[function];
    functions.push_back(function);
    function.getBody().walk([&](Operation *operation) {
      summary.local |=
          localFacts(operation, dpiMayReenter, sampledDynamicSites);
      if (auto call = dyn_cast<sim::SimTaskCallOp>(operation)) {
        // An enable the design cannot resolve suspends like a time control.
        if (Operation *task = resolve(call.getCallee(), /*task=*/true))
          summary.enabled.push_back(task);
        else
          summary.local |= Fact::Suspends | Fact::Writes | Fact::FollowsTime;
      } else if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        if (Operation *callee = resolve(call.getCallee(), /*task=*/false))
          summary.called.push_back(callee);
        else
          summary.local |= Fact::Writes | Fact::FollowsTime;
      } else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(operation)) {
        if (Operation *callee = resolve(call.getCallee(), /*task=*/false))
          summary.called.push_back(callee);
        else
          summary.local |= Fact::Writes | Fact::FollowsTime;
      } else if (isa<sim::SimClassVirtualCallOp,
                     schedule::NativeSynchronousClassCallOp>(operation)) {
        summary.dispatches = true;
      } else if (auto call = dyn_cast<sim::SimDPICallOp>(operation)) {
        summary.reenters |= dpiMayReenter(call);
      }
    });
    enables[function] = summary.enabled;
    if (dpi::has<dpi::Export>(function) || dpi::has<dpi::ExportBody>(function))
      subroutines.exports.insert(function);
  }
  // Class methods, declared before or after native lowering. Class tasks have
  // synchronous native bodies of their own (PrepareSynchronousNativeTasks).
  auto addMethod = [&](std::optional<StringRef> implementation) {
    if (!implementation)
      return;
    auto found = summaries.find(symbols.lookup(*implementation));
    if (found == summaries.end()) {
      subroutines.unknownMethod = true;
      return;
    }
    found->second.local |= Fact::KeepsActivation;
    subroutines.methods.insert(found->first);
  };
  for (Operation &operation : body.getOps()) {
    if (auto method = dyn_cast<sim::SimClassMethodDeclOp>(operation))
      addMethod(method.getImplementation());
    else if (auto method = dyn_cast<schedule::NativeMethodOp>(operation))
      addMethod(method.getImplementation());
  }
  // A recursive enable never settles into a finite chain of activations.
  for (const auto &component :
       computeStronglyConnectedComponents<Operation *>(functions, enables))
    if (component.size() > 1 ||
        llvm::is_contained(enables[component.front()], component.front()))
      for (Operation *task : component)
        summaries[task].local |= Fact::Suspends;

  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<SubroutineFactsAnalysis>(subroutines);
  if (failed(solver.initializeAndRun(symbolTable))) {
    for (auto &[subroutine, summary] : summaries)
      facts[subroutine] = TaskActivationAnalysis::allFacts;
    dispatchFacts = reentryFacts = TaskActivationAnalysis::allFacts;
    return;
  }
  for (auto &[subroutine, summary] : summaries)
    if (const auto *state = solver.lookupState<SubroutineFacts>(
            solver.getLatticeAnchor<SubroutineAnchor>(subroutine)))
      facts[subroutine] = state->facts;
  auto factsOf = [&](IndirectCall kind) -> uint16_t {
    const auto *state = solver.lookupState<SubroutineFacts>(
        solver.getLatticeAnchor<IndirectCallAnchor>(
            std::pair{symbolTable, unsigned(kind)}));
    return state ? state->facts : 0;
  };
  dispatchFacts = factsOf(IndirectCall::Dispatch);
  reentryFacts = factsOf(IndirectCall::DPIReentry);
}

uint16_t TaskActivationAnalysis::getFacts(Operation *subroutine) const {
  auto found = facts.find(subroutine);
  return found == facts.end() ? TaskActivationAnalysis::allFacts
                              : found->second;
}

bool TaskActivationAnalysis::isNonSuspending(sim::SimFuncOp task,
                                             bool taskEnables) const {
  if (!task || task.getEntryKind() != sim::EntryKind::Task)
    return false;
  uint16_t blocking = Fact::Suspends | (taskEnables ? 0 : Fact::EnablesTask);
  return !(getFacts(task) & blocking);
}

} // namespace talos::analysis
