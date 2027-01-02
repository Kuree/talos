//===- FuseClockedKernels.cpp - One activation per clock edge ===//
//
// Groups edge-triggered processes by proven clock alias and edge, including
// across instances. IEEE 1800 4.7 permits their Active events to run together.
//
// An NBA can become a direct store only when:
//   - Later reads retain the incoming value through snapshots or deferred stores.
//   - The kernel owns the root's writes in its phase; delayed NBAs conflict.
//   - Combinational consumers are glitch-insensitive and no edge, level, event,
//     VPI, or coverage observer can distinguish the earlier publication.
//   - Other activations in the phase cannot access the root or its consumer cone.
// RHS and destination evaluation and NBA source order remain unchanged.
//
// ActivationPhaseAnalysis separates executions by NBA barriers. A direct-store
// kernel must run at most once per phase, with clock changes from one atomic
// source. Clocks that can repeat through Inactive events retain their NBAs.
//
// With `defer`, the kernel runs last in Active, before #0 (IEEE 1800-2023
// 4.4.2.3, 4.5, 4.7). PostKernelAnalysis checks accesses by later activations
// and their consumers. No later work may change the clock. A possible finish
// protects roots read by final procedures.
//
// Processes that no such kernel runs still share one wait if they wait for the
// same edges of the same bits and only capture NBAs, which all stay queued
// (planSharedWaits).
//
// Requires one worker and VPI off. Overrides and DPI calls that may access
// design state disable direct stores; transparent DPI calls are permitted.
//
//===----------------------------------------------------------------------===//

#include "ClockedKernelFusion.h"
#include "ComputeFusion.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/ActivationPhaseAnalysis.h"
#include "talos/Analysis/ActivationSupportAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/raw_ostream.h"

#include <array>
#include <functional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFUSECLOCKEDKERNELSPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {

using analysis::ActivationMemoryAnalysis;

class TalosSimFuseClockedKernelsPass final
    : public impl::TalosSimFuseClockedKernelsPassBase<
          TalosSimFuseClockedKernelsPass> {
public:
  using Base::Base;
  void runOnOperation() override;

private:
  Statistic kernels{this, "kernels", "clocked kernels formed"};
  Statistic fusedMembers{this, "fused-members",
                         "edge-triggered processes fused into kernels"};
  Statistic directRoots{this, "direct-roots",
                        "NBA roots stored at their statements"};
  Statistic snapshotRoots{this, "snapshot-roots",
                          "direct NBA roots read through a snapshot"};
  Statistic delayedRoots{this, "delayed-roots",
                         "direct NBA roots updated at the end of the kernel"};
  Statistic delayedSites{this, "delayed-sites",
                         "NBA statements delayed to the end of the kernel"};
  Statistic retainedRoots{this, "retained-roots",
                          "kernel NBA roots kept on the NBA region"};
  Statistic directSites{this, "direct-sites",
                        "NBA statements replaced by direct stores"};
  Statistic sharedWaits{this, "shared-waits",
                        "kernels of processes with one wait and all NBAs"};
  Statistic gatedRoots{this, "gated-roots",
                       "NBA roots stored directly only in one arming state"};
};

bool collectBodyBlocks(Member &member) {
  SmallVector<Block *> pending{member.body};
  llvm::SmallPtrSet<Block *, 16> visited;
  Block *entry = &member.function.getBody().front();
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (block == member.wait || !visited.insert(block).second)
      continue;
    if (block == entry)
      return false;
    member.bodyBlocks.push_back(block);
    Operation *terminator = block->getTerminator();
    if (isSuspension(terminator))
      return false;
    if (isa<sim::SimReturnOp>(terminator)) {
      // Only termination-poll exits are accepted; they are removed after
      // fusion.
      for (Block *predecessor : block->getPredecessors()) {
        auto branch = dyn_cast<cf::CondBranchOp>(predecessor->getTerminator());
        if (!branch || branch.getTrueDest() != block ||
            !branch.getCondition()
                 .getDefiningOp<sim::SimTerminationRequestedOp>())
          return false;
      }
      if (block->hasNoPredecessors())
        return false;
      continue;
    }
    if (!isa<BranchOpInterface>(terminator))
      return false;
    for (Block *successor : terminator->getSuccessors())
      if (successor != member.wait)
        pending.push_back(successor);
  }
  if (member.bodyBlocks.size() + 2 !=
      member.function.getBody().getBlocks().size())
    return false;
  DenseMap<Block *, unsigned> position;
  for (auto [index, block] : llvm::enumerate(member.function.getBody()))
    position[&block] = index;
  llvm::sort(member.bodyBlocks, [&](Block *lhs, Block *rhs) {
    return position[lhs] < position[rhs];
  });
  return true;
}

/// Operations defined in the entry block and used by the activation.
void collectPreamble(Member &member) {
  Block &entry = member.function.getBody().front();
  llvm::SmallPtrSet<Operation *, 16> needed;
  SmallVector<Value> pending;
  pending.append(member.wait->getTerminator()->operand_begin(),
                 member.wait->getTerminator()->operand_end());
  for (Operation &operation : member.wait->without_terminator())
    pending.append(operation.operand_begin(), operation.operand_end());
  for (Block *block : member.bodyBlocks)
    block->walk([&](Operation *operation) {
      pending.append(operation->operand_begin(), operation->operand_end());
    });
  while (!pending.empty()) {
    Operation *definition = pending.pop_back_val().getDefiningOp();
    if (!definition || definition->getBlock() != &entry ||
        definition == entry.getTerminator() ||
        !needed.insert(definition).second)
      continue;
    pending.append(definition->operand_begin(), definition->operand_end());
  }
  for (Operation &operation : entry.without_terminator())
    if (needed.contains(&operation))
      member.preamble.push_back(&operation);
}

/// Whether an operation may end the simulation (IEEE 1800-2023 20.2, 24.7):
/// `$finish`, `$stop` (batch), `$fatal` and `$exit`, or a call that may.
/// Task calls and spawns start separate activations, whose own blocks are
/// checked where they run; other calls without a known body are opaque.
bool endsSimulation(Operation *operation, const SymbolTable &symbols,
                    function_ref<bool(sim::SimFuncOp)> calleeEnds) {
  if (isa<sim::SimFinishOp, sim::SimStopOp, sim::SimFatalOp,
          sim::SimProgramExitOp>(operation))
    return true;
  if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
    auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
    return !callee || callee.isExternal() || calleeEnds(callee);
  }
  return isa<CallOpInterface>(operation) &&
         !isa<sim::SimSpawnOp, sim::SimTaskCallOp>(operation);
}

/// Whether a function may end the simulation.
class EndsSimulationState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  ChangeResult set() {
    if (ends)
      return ChangeResult::NoChange;
    ends = true;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override { os << ends; }
  bool ends = false;
};

/// Bottom-up over plain calls: a function may end the simulation when one of
/// its operations may (see endsSimulation). States are anchored at function
/// entries.
class EndsSimulationAnalysis final : public DataFlowAnalysis {
public:
  EndsSimulationAnalysis(DataFlowSolver &solver, const SymbolTable &symbols)
      : DataFlowAnalysis(solver), symbols(symbols) {}
  LogicalResult initialize(Operation *top) override {
    sim::forEachDesignOp(top, [&](sim::SimFuncOp function) {
      if (!function.isExternal())
        (void)visit(getProgramPointBefore(&function.getBody().front()));
    });
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    Block *entry = point->getBlock();
    auto function = entry ? dyn_cast<sim::SimFuncOp>(entry->getParentOp())
                          : sim::SimFuncOp{};
    if (!function || entry != &function.getBody().front())
      return success();
    bool ends = function
                    .walk([&](Operation *operation) {
                      return endsSimulation(
                                 operation, symbols,
                                 [&](sim::SimFuncOp callee) {
                                   return getOrCreateFor<EndsSimulationState>(
                                              point, entryOf(callee))
                                       ->ends;
                                 })
                                 ? WalkResult::interrupt()
                                 : WalkResult::advance();
                    })
                    .wasInterrupted();
    if (ends) {
      auto *state = getOrCreate<EndsSimulationState>(point);
      propagateIfChanged(state, state->set());
    }
    return success();
  }
  /// Whether a solved function may end the simulation.
  static bool ends(DataFlowSolver &solver, sim::SimFuncOp function) {
    if (function.isExternal())
      return true;
    const auto *state = solver.lookupState<EndsSimulationState>(
        solver.getProgramPointBefore(&function.getBody().front()));
    return state && state->ends;
  }

private:
  ProgramPoint *entryOf(sim::SimFuncOp function) {
    return getProgramPointBefore(&function.getBody().front());
  }
  const SymbolTable &symbols;
};

} // namespace

bool isSuspension(Operation *operation) {
  return sim::isSuspensionOp(operation);
}

std::optional<uint64_t> effectRoot(schedule::ComputeEffectAttr effect) {
  if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
    return std::nullopt;
  return ActivationMemoryAnalysis::getRoot(effect.getResource(),
                                           effect.getDescriptor());
}

bool isAccess(schedule::ComputeEffectKind kind) {
  return kind == schedule::ComputeEffectKind::Read ||
         kind == schedule::ComputeEffectKind::Write ||
         kind == schedule::ComputeEffectKind::Drive ||
         kind == schedule::ComputeEffectKind::NBA ||
         kind == schedule::ComputeEffectKind::Trigger;
}

bool isWrite(schedule::ComputeEffectKind kind) {
  return kind == schedule::ComputeEffectKind::Write ||
         kind == schedule::ComputeEffectKind::Drive ||
         kind == schedule::ComputeEffectKind::NBA;
}

/// The storage or net root of a whole-object, constant-address handle.
std::optional<uint64_t> wholeRoot(Value value,
                                  const analysis::HandleFacts &facts) {
  auto found = facts.find(value);
  if (found == facts.end() || !found->second.descriptor ||
      found->second.dynamic || found->second.low != 0 ||
      found->second.width != found->second.rootWidth)
    return std::nullopt;
  return ActivationMemoryAnalysis::getRoot(found->second.resource,
                                           *found->second.descriptor);
}

std::optional<uint64_t> wholeStorageRoot(Value value,
                                         const analysis::HandleFacts &facts) {
  auto root = wholeRoot(value, facts);
  return root && *root < ActivationMemoryAnalysis::netRootTag ? root
                                                              : std::nullopt;
}

/// A one-bit clock: four-state `logic` or two-state `bit`.
bool isClockBit(Type type) {
  return isa<sim::LogicType, IntegerType>(type) &&
         sim::getPackedWidth(type) == 1u;
}

std::optional<ClockedControl>
getClockedControl(Value condition, const analysis::HandleFacts &facts) {
  bool high = true;
  if (auto truth = condition.getDefiningOp<sim::SimLogicIsTrueOp>())
    condition = truth.getInput();
  if (auto compare = condition.getDefiningOp<sim::SimLogicCompareOp>()) {
    if (compare.getKind() != sim::CompareKind::CaseEq &&
        compare.getKind() != sim::CompareKind::CaseNe)
      return std::nullopt;
    Value tested = compare.getLhs();
    auto literal = compare.getRhs().getDefiningOp<sim::SimLogicConstantOp>();
    if (!literal) {
      tested = compare.getRhs();
      literal = compare.getLhs().getDefiningOp<sim::SimLogicConstantOp>();
    }
    if (!literal || literal.getValue().getBitWidth() != 1 ||
        !literal.getUnknown().isZero())
      return std::nullopt;
    high = literal.getValue().isOne() !=
           (compare.getKind() == sim::CompareKind::CaseNe);
    condition = tested;
  }
  if (auto negate = condition.getDefiningOp<sim::SimLogicUnaryOp>();
      negate && negate.isBitwiseNegation()) {
    high = !high;
    condition = negate.getInput();
  }
  if (auto invert = condition.getDefiningOp<arith::XOrIOp>()) {
    if (matchPattern(invert.getRhs(), m_One()))
      condition = invert.getLhs();
    else if (matchPattern(invert.getLhs(), m_One()))
      condition = invert.getRhs();
    else
      return std::nullopt;
    high = !high;
  }

  Value handle;
  if (auto load = condition.getDefiningOp<sim::SimRefLoadOp>())
    handle = load.getReference();
  else if (auto read = condition.getDefiningOp<sim::SimNetReadOp>())
    handle = read.getNet();
  if (!handle || !isClockBit(condition.getType()))
    return std::nullopt;
  auto root = wholeRoot(handle, facts);
  if (!root || facts.find(handle)->second.rootWidth != 1)
    return std::nullopt;
  return ClockedControl{*root, high};
}

bool isResetLiteral(Value value) {
  if (auto unflatten = value.getDefiningOp<sim::SimPackedUnflattenOp>())
    value = unflatten.getInput();
  if (auto literal = value.getDefiningOp<sim::SimLogicConstantOp>())
    return literal.getUnknown().isZero();
  return bool(value.getDefiningOp<arith::ConstantIntOp>());
}

/// A constant on the other arm (even an X literal) is not a register's data
/// path. Follow pure expressions to a signal read; opaque calls supply no
/// evidence for this layout heuristic.
bool readsRegisterData(Value value) {
  SmallVector<Value> work{value};
  DenseSet<Value> seen;
  while (!work.empty()) {
    Value current = work.pop_back_val();
    if (!seen.insert(current).second)
      continue;
    Operation *op = current.getDefiningOp();
    if (!op)
      continue;
    if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op))
      return true;
    if (isMemoryEffectFree(op) && !op->getNumRegions())
      llvm::append_range(work, op->getOperands());
  }
  return false;
}

void ClockedKernelFusion::reject(StringRef reason) { ++rejections[reason]; }

void ClockedKernelFusion::bail(StringRef reason) {
  if (report)
    llvm::errs() << "talos clocked kernel: skipped design: " << reason << '\n';
}

sim::SimSpawnOp ClockedKernelFusion::rootSpawn(sim::SimFuncOp function) {
  auto found = spawns.find(function.getSymNameAttr());
  if (found == spawns.end() || found->second.size() != 1)
    return {};
  sim::SimSpawnOp spawn = found->second.front();
  if (spawn->getBlock() != &rootInitializer.getBody().front() ||
      !spawn.getResult().use_empty())
    return {};
  return spawn;
}

Block *ClockedKernelFusion::blockAt(sim::SimFuncOp function, uint32_t index) {
  return analysis::lookupComputeGraphBlock(function, index);
}

std::optional<SmallVector<uint64_t>>
ClockedKernelFusion::effectRoots(StringAttr function,
                                 schedule::ComputeEffectAttr effect) {
  return phases->getEffectRoots(function, effect);
}

void ClockedKernelFusion::computeClockCopies() {
  clockCopiesComputed = true;
  if (!module)
    return;
  // A design the native layout rejects keeps storage clocks only; that
  // rejection is reported by the backend that needs the layout.
  FailureOr<analysis::NativeStateLayoutAnalysis> layout;
  {
    ScopedDiagnosticHandler quiet(design.getContext(),
                                  [](Diagnostic &) { return success(); });
    layout = analysis::NativeStateLayoutAnalysis::compute(module);
  }
  if (failed(layout))
    return;
  clockLayout = std::make_unique<analysis::NativeStateLayoutAnalysis>(*layout);
  clockCopies = std::make_unique<analysis::ClockInferenceAnalysis>(
      module, *clockLayout, ArrayRef<analysis::PeriodicClockSeed>{});
  // One-bit roots by physical bit. Aliased descriptors share a bit; the
  // smallest root identifies it deterministically.
  DenseMap<uint64_t, unsigned> widths;
  for (const auto &bound : clockLayout->bounds)
    if (bound.width)
      widths.try_emplace(bound.offset, bound.width);
  auto index = [&](const DenseMap<uint64_t, uint64_t> &offsets,
                   schedule::ComputeResourceKind resource) {
    for (auto [descriptor, offset] : offsets) {
      std::optional<uint64_t> root =
          ActivationMemoryAnalysis::getRoot(resource, descriptor);
      if (widths.lookup(offset) != 1 || !root)
        continue;
      auto [found, inserted] = clockRootAt.try_emplace(offset, *root);
      if (!inserted)
        found->second = std::min(found->second, *root);
    }
  };
  index(clockLayout->storageOffsets, schedule::ComputeResourceKind::Storage);
  index(clockLayout->netOffsets, schedule::ComputeResourceKind::Net);
}

bool ClockedKernelFusion::resolveNetClock(Value watched,
                                          const analysis::HandleFacts &facts,
                                          Member &member) {
  auto found = facts.find(watched);
  if (found == facts.end() ||
      found->second.resource != schedule::ComputeResourceKind::Net ||
      !found->second.descriptor || found->second.dynamic ||
      found->second.low != 0 || found->second.width != 1 ||
      found->second.rootWidth != 1)
    return false;
  if (!clockCopiesComputed)
    computeClockCopies();
  if (!clockCopies)
    return false;
  std::optional<analysis::ClockBit> bit = clockCopies->getBit(found->second);
  std::optional<uint64_t> clock = ActivationMemoryAnalysis::getRoot(
      schedule::ComputeResourceKind::Net, *found->second.descriptor);
  if (!bit || !clock)
    return false;
  member.clock = *clock;
  member.clockChain = {*clock};
  member.inverted = false;
  DenseSet<analysis::ClockBit> visited{*bit};
  while (std::optional<analysis::ClockOrigin> source =
             clockCopies->getCopySource(*bit)) {
    auto root = clockRootAt.find(source->bit.second);
    if (root == clockRootAt.end() || !visited.insert(source->bit).second)
      return false;
    bit = source->bit;
    member.inverted ^= source->inverted;
    member.clockChain.push_back(root->second);
  }
  member.origin = member.clockChain.back();
  return true;
}

Type ClockedKernelFusion::rootType(uint64_t root) {
  if (root >= ActivationMemoryAnalysis::netRootTag)
    return netTypes.lookup(root & ~ActivationMemoryAnalysis::netRootTag);
  return storageTypes.lookup(root);
}

unsigned ClockedKernelFusion::initialLevel(uint64_t root) {
  if (root >= ActivationMemoryAnalysis::netRootTag)
    return Unknown;
  if (llvm::any_of(writers.lookup(root), [&](const Writer &writer) {
        return writer.function == rootInitializer.getSymNameAttr();
      }))
    return Initialized;
  Type type = storageTypes.lookup(root);
  if (isa_and_nonnull<IntegerType>(type))
    return Low;
  if (isa_and_nonnull<sim::LogicType>(type))
    return Unknown;
  return Initialized;
}

sim::EdgeKind ClockedKernelFusion::groupEdge(const GroupKey &key) {
  return static_cast<sim::EdgeKind>(key.second & 0xff);
}

void ClockedKernelFusion::buildModel(ObserverModel &model, bool assumeArmed) {
  model.combinational = std::make_unique<CombinationalFusionAnalysis>(
      design, *provenance, &*symbols,
      ActivationMemoryAnalysis::DependencyMode::ReachingValues,
      CombinationalFusionAnalysis::ObservationContext::RegionBoundary,
      /*schedulingReadOnlyActivations=*/false, assumeArmed);
  CombinationalFusionAnalysis &combinational = *model.combinational;
  model.glitchInsensitive = &combinational.getGlitchInsensitiveStorage();
  const DenseSet<uint64_t> &glitchInsensitive = *model.glitchInsensitive;
  model.isTransparent = [this, &model](StringAttr name) {
    auto [found, inserted] = model.transparentCache.try_emplace(name, false);
    if (inserted)
      if (auto function = symbols->lookup<sim::SimFuncOp>(name))
        found->second = model.combinational
                            ->analyze(function, *provenance,
                                      /*interleaved=*/true, nullptr,
                                      /*finalValuesOnly=*/true)
                            .has_value();
    return found->second;
  };
  model.hasEnded = [this, assumeArmed](StringAttr name) {
    if (!assumeArmed)
      return false;
    auto function = symbols->lookup<sim::SimFuncOp>(name);
    return function && schedule::has<schedule::Field::ArmingCopy>(function);
  };
  auto &isTransparent = model.isTransparent;
  auto &combinationalProcesses = model.combinationalProcesses;
  auto &exposureProcesses = model.exposureProcesses;
  auto &heldCones = model.heldCones;
  auto &heldObserversOf = model.heldObserversOf;
  auto &heldBlocks = model.heldBlocks;
  auto &fragmentsOf = model.fragmentsOf;
  {
    DenseMap<StringAttr, unsigned> index;
    for (auto &[root, list] : watchers)
      for (StringAttr watcher : list)
        if (isTransparent(watcher)) {
          auto [found, inserted] =
              index.try_emplace(watcher, combinationalProcesses.size());
          if (inserted)
            combinationalProcesses.push_back(
                {symbols->lookup<sim::SimFuncOp>(watcher), {}, {}});
          combinationalProcesses[found->second].watched.push_back(root);
        }
    for (auto &[root, list] : writers)
      for (const Writer &write : list)
        if (auto found = index.find(write.function); found != index.end())
          combinationalProcesses[found->second].written.push_back(root);
    // A process can publish several independent outputs. Access to one must
    // expose only the inputs that can affect that publication (LRM 4.3), not
    // every root on its union wait. Include every intermediate publication;
    // the separate glitch-insensitivity certificate decides what can be hidden.
    for (ConeAnalysis::Process &process : combinationalProcesses) {
      auto body = combinational.analyze(process.function, *provenance,
                                        /*interleaved=*/true, nullptr,
                                        /*finalValuesOnly=*/true);
      if (!body || !body->structured)
        continue;
      const auto &memory = body->structured->getMemory();
      if (!memory.hasValueDependencies())
        continue;
      process.precise = true;
      DenseSet<std::pair<uint64_t, uint64_t>> seen;
      for (const auto &[operation, publications] : memory.getPublications())
        for (const auto &publication : publications)
          for (const auto &input : publication.inputs) {
            auto edge = std::pair{input.root, publication.output.root};
            if (seen.insert(edge).second)
              process.dependencies.push_back(edge);
          }
    }
  }

  // Held-state observers: change-triggered combinational activations that
  // keep some output between activations, such as a `case` whose selector
  // matches no item (12.5); see isHeldStateObserver for the kinds admitted.
  // Seeing a direct store before the NBA region can change what such an
  // observer holds, so a root they watch is not glitch-insensitive. The
  // exception is a root whose observers are all quiescent for the kernel (see
  // planRoots). An observer's cone is the set of written roots that reach its
  // inputs through transparent processes and the held-state observers
  // collected here; any other writer of a cone root is checked as a writer.
  // The processes exposure follows: with held-state observers in play, an
  // activation reading a held observer's output also sees its inputs early.
  exposureProcesses = combinationalProcesses;
  model.heldInsensitive = &combinational.getHeldStateInsensitiveStorage();
  const DenseSet<uint64_t> &heldInsensitive = *model.heldInsensitive;
  if (llvm::any_of(heldInsensitive, [&](uint64_t root) {
        return !glitchInsensitive.contains(root);
      })) {
    for (Attribute attribute : nodes)
      if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute))
        fragmentsOf[fragment.getFunction().getAttr()].push_back(fragment);
    // Observers of at least one root that only held-state observers see.
    DenseMap<StringAttr, bool> heldCache;
    // An armed `always @(list)` block (ArmEventCombinational.cpp) stays an
    // opaque observer, as it was before it was armed. Its arming copy waits on
    // the same list, so the roots it waits on stay observed anyway, and as a
    // held-state observer it would also take the roots it reads without
    // waiting on them (9.4.2) into its cone.
    auto isHeld = [&](StringAttr name) {
      auto [found, inserted] = heldCache.try_emplace(name, false);
      if (inserted && !isTransparent(name))
        if (auto function = symbols->lookup<sim::SimFuncOp>(name);
            function &&
            !schedule::has<schedule::Field::ArmedCombinational>(function))
          found->second = combinational.isHeldStateObserver(function);
      return found->second;
    };
    llvm::SetVector<StringAttr> held;
    for (auto &[root, list] : watchers)
      if (heldInsensitive.contains(root) && !glitchInsensitive.contains(root))
        for (StringAttr watcher : list)
          if (isHeld(watcher))
            held.insert(watcher);
    SmallVector<StringAttr> ordered(held.begin(), held.end());
    llvm::sort(ordered, [](StringAttr a, StringAttr b) {
      return a.getValue() < b.getValue();
    });
    // Every read and watch is an input: a read the observer does not wait on
    // still decides what it holds. An unresolved one leaves its cone open.
    DenseMap<StringAttr, SetVector<uint64_t>> inputs;
    DenseSet<StringAttr> open;
    for (Attribute attribute : nodes) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment)
        continue;
      StringAttr name = fragment.getFunction().getAttr();
      if (!held.contains(name))
        continue;
      heldBlocks[name].push_back(fragment.getBlock());
      for (auto effect :
           fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
        if (effect.getTarget() == schedule::ComputeTargetKind::Local ||
            (effect.getEffect() != schedule::ComputeEffectKind::Read &&
             effect.getEffect() != schedule::ComputeEffectKind::Watch))
          continue;
        if (std::optional<SmallVector<uint64_t>> roots =
                effectRoots(name, effect))
          inputs[name].insert(roots->begin(), roots->end());
        else
          open.insert(name);
      }
    }
    DenseMap<StringAttr, SmallVector<uint64_t>> heldWrites;
    for (auto &[root, list] : writers)
      for (const Writer &write : list)
        if (held.contains(write.function))
          heldWrites[write.function].push_back(root);
    // A change can make a transparent process run and publish again, even
    // where no published value depends on it, and the held-state observer
    // then evaluates again. Its cone therefore follows every watch to every
    // write, as the glitch-insensitivity fixpoint does, not value
    // dependencies alone.
    std::vector<ConeAnalysis::Process> coneProcesses = combinationalProcesses;
    for (ConeAnalysis::Process &process : coneProcesses) {
      process.precise = false;
      process.dependencies.clear();
    }
    for (StringAttr name : ordered)
      coneProcesses.push_back({symbols->lookup<sim::SimFuncOp>(name),
                               inputs[name].takeVector(),
                               heldWrites.lookup(name)});
    SmallVector<uint64_t> writtenRoots;
    for (auto &[root, list] : writers)
      writtenRoots.push_back(root);
    llvm::sort(writtenRoots);
    // An unresolved read may observe any root, so no root is then known to
    // reach only bounded cones.
    ArrayRef<ConeAnalysis::Process> heldProcesses =
        open.empty()
            ? ArrayRef(coneProcesses).drop_front(combinationalProcesses.size())
            : ArrayRef<ConeAnalysis::Process>();
    for (const ConeAnalysis::Process &process : heldProcesses) {
      StringAttr name = sim::SimFuncOp(process.function).getSymNameAttr();
      DataFlowSolver solver;
      solver.load<ConeAnalysis>(design.getOperation(), coneProcesses,
                                process.watched,
                                ConeAnalysis::Direction::Sources);
      if (process.watched.empty() || failed(solver.initializeAndRun(design))) {
        heldCones.clear();
        heldObserversOf.clear();
        break;
      }
      HeldCone &cone = heldCones[name];
      DenseSet<StringAttr> observers{name};
      cone.observers.push_back(name);
      for (uint64_t root : writtenRoots) {
        if (!ConeAnalysis::contains(solver, design.getOperation(), root))
          continue;
        cone.roots.push_back(root);
        heldObserversOf[root].push_back(name);
        for (const Writer &write : writers.lookup(root))
          if (held.contains(write.function) &&
              observers.insert(write.function).second)
            cone.observers.push_back(write.function);
      }
    }
    if (!heldCones.empty())
      llvm::append_range(exposureProcesses, heldProcesses);
  }
}

bool ClockedKernelFusion::isStartupReader(StringAttr name) {
  auto function = symbols->lookup<sim::SimFuncOp>(name);
  if (!function || function.isExternal() ||
      function.getEntryKind() != sim::EntryKind::Initial ||
      !rootSpawn(function) || symbolUseCounts.lookup(name) != 1 ||
      symbolUseCounts.lookup(rootInitializer.getSymNameAttr()) != 0 ||
      !function.getCodeUnitId() || !function.getNumArguments() ||
      !isa<sim::ContextType>(function.getArgument(0).getType()) ||
      EndsSimulationAnalysis::ends(endingSolver, function))
    return false;

  // Only a return from the initial procedure itself ends its execution
  // (IEEE 1800-2023 9.2.1). Keep loops and resumable control on the
  // ordinary path. A child has its own fragments and is never a root spawn.
  for (auto scc = llvm::scc_begin(&function.getBody()); !scc.isAtEnd(); ++scc)
    if (scc.hasCycle())
      return false;
  bool returns = false;
  for (Block &block : function.getBody()) {
    returns |= isa<sim::SimReturnOp>(block.getTerminator());
    for (Operation &op : block)
      if (isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp,
              sim::SimProcessCurrentOp, sim::SimProcessControlOp,
              sim::SimControlEnterOp, sim::SimControlDisableOp,
              sim::SimControlDisableSelectedOp, sim::SimDisableChildrenOp>(op))
        return false;
  }
  return returns;
}

bool ClockedKernelFusion::hasOnlyPositiveDelays(StringAttr name) {
  auto function = symbols->lookup<sim::SimFuncOp>(name);
  if (!function || function.isExternal() || !rootSpawn(function) ||
      symbolUseCounts.lookup(name) != 1)
    return false;
  bool periodic = true;
  function.walk([&](Operation *operation) {
    if (!isSuspension(operation))
      return;
    auto delay = dyn_cast<sim::SimSuspendDelayOp>(operation);
    auto constant =
        delay ? delay.getDelay().getDefiningOp<sim::SimTimeConstantOp>()
              : sim::SimTimeConstantOp{};
    periodic &= constant && constant.getValue() > 0;
  });
  return periodic;
}

ClockedKernelFusion::SlotChanges
ClockedKernelFusion::classSlotChanges(uint64_t classRoot) {
  if (auto found = slotChanges.find(classRoot); found != slotChanges.end())
    return found->second;
  // Memoize a conservative answer while following copy sources. Cycles and
  // excessive capture depth cannot certify a new clock schedule.
  slotChanges[classRoot] = SlotChanges::Any;
  if (slotProofDepth == 128)
    return SlotChanges::Any;
  ++slotProofDepth;
  llvm::scope_exit restoreDepth([&] { --slotProofDepth; });
  bool quietAtZero = true;
  // Returns why the class may change twice in a later slot, or an empty
  // string.
  auto decide = [&]() -> StringRef {
    SmallVector<uint64_t> roots{classRoot};
    if (auto found = classMembers.find(classRoot); found != classMembers.end())
      llvm::append_range(roots, found->second);
    llvm::append_range(roots, classClockRoots.lookup(classRoot));
    static const DenseSet<uint64_t> noNetCopies;
    auto netCopiesFound = classNetCopies.find(classRoot);
    const DenseSet<uint64_t> &netCopies = netCopiesFound != classNetCopies.end()
                                              ? netCopiesFound->second
                                              : noNetCopies;
    // A delayed NBA lands in a later slot whatever its writer's phases
    // (4.9.4).
    auto inLaterSlots = [&](const Writer &write) {
      return write.deferred ||
             phases->getPhases(write.function, write.block).later != 0;
    };
    auto atTimeZero = [&](const Writer &write) {
      return write.deferred ||
             phases->getPhases(write.function, write.block).zero != 0;
    };
    if (llvm::any_of(unknownWriters, inLaterSlots))
      return "unknown writer";
    quietAtZero = llvm::none_of(unknownWriters, atTimeZero);
    DenseSet<uint64_t> sources;
    StringAttr source;
    for (uint64_t root : roots) {
      if (phases->getCopies().count(root) || netCopies.contains(root))
        continue;
      sources.insert(root);
      for (const Writer &write : writers.lookup(root)) {
        if (write.function == rootInitializer.getSymNameAttr())
          continue;
        quietAtZero &= !atTimeZero(write);
        if (!inLaterSlots(write))
          continue;
        if (write.kind == schedule::ComputeEffectKind::NBA)
          return "nba writer";
        if (!hasOnlyPositiveDelays(write.function)) {
          // A clock copied from a statically initialized source has an
          // extra startup evaluation, so it is not a value-sequence alias.
          // It still changes at most once per later slot when its source
          // has that certificate, and the source is quiet during startup.
          // Retain this copy and its original watched root.
          auto copy = phases->getClockCopies().find(root);
          if (copy == phases->getClockCopies().end() ||
              copy->second.process != write.function ||
              classSlotChanges(classes.find(copy->second.source)) !=
                  SlotChanges::Once)
            return "aperiodic writer";
        }
        if (source && source != write.function)
          return "second writer";
        source = write.function;
      }
    }
    for (uint64_t root : netCopies)
      quietAtZero &= root >= ActivationMemoryAnalysis::netRootTag
                         ? isa_and_nonnull<sim::LogicType>(rootType(root))
                         : initialLevel(root) == Unknown;
    if (!source)
      return {};
    // Blocks of the writer that store a source: each holds one blocking
    // store of a resolved source root and no other write.
    auto function = symbols->lookup<sim::SimFuncOp>(source);
    DenseSet<Block *> storing;
    for (Block &block : function.getBody()) {
      unsigned stores = 0;
      for (Operation &operation : block) {
        if (auto store = dyn_cast<sim::SimRefStoreOp>(&operation)) {
          std::optional<uint64_t> root =
              phases->getRoot(function, store.getReference());
          if (!root)
            return "unresolved store";
          stores += sources.contains(*root);
          continue;
        }
        if (isSuspension(&operation) || isMemoryEffectFree(&operation))
          continue;
        auto effects = dyn_cast<MemoryEffectOpInterface>(&operation);
        if (!effects || effects.hasEffect<MemoryEffects::Write>() ||
            effects.hasEffect<MemoryEffects::Allocate>() ||
            effects.hasEffect<MemoryEffects::Free>())
          return "writer effect";
      }
      // An activation that runs only at time zero may change the class more
      // than once: its stores have cleared quietAtZero.
      if (phases->getPhases(&block).later == 0)
        continue;
      if (stores > 1)
        return "two stores";
      if (stores)
        storing.insert(&block);
    }
    // No activation reaches a second store: an activation continues only
    // over plain terminators (a periodic writer makes no task calls).
    using Transfer = analysis::ActivationPhaseAnalysis::BlockInfo::Transfer;
    for (Block *start : storing) {
      SmallVector<Block *> pending;
      DenseSet<Block *> visited;
      auto follow = [&](Block *block) {
        const auto *info = phases->getBlockInfo(block);
        if (!info)
          return false;
        if (info->transfer != Transfer::Plain)
          return true;
        llvm::append_range(pending, info->successors);
        return true;
      };
      if (!follow(start))
        return "unsummarized block";
      while (!pending.empty()) {
        Block *block = pending.pop_back_val();
        if (storing.contains(block))
          return "two stores";
        if (visited.insert(block).second && !follow(block))
          return "unsummarized block";
      }
    }
    return {};
  };
  StringRef blocker = decide();
  SlotChanges result = !blocker.empty() ? SlotChanges::Any
                       : quietAtZero    ? SlotChanges::Once
                                        : SlotChanges::OnceLater;
  if (report)
    llvm::errs() << "talos clocked kernel class " << classRoot << ": "
                 << (result == SlotChanges::Once        ? "once per slot"
                     : result == SlotChanges::OnceLater ? "once per later slot"
                                                        : blocker)
                 << '\n';
  slotChanges[classRoot] = result;
  return result;
}

void ClockedKernelFusion::findUnsupportedAccess() {
  // Force, procedural continuous assignment and foreign code can update or
  // observe any root outside the scheduler regions modeled below. Foreign
  // code reaches the design only through context exports (IEEE 1800-2023
  // 35.5.1.3, 35.5.3).
  analysis::DPIEffectAnalysis dpi(design);
  // Read kernels keep the source NBA events and have no call sites. A context
  // import elsewhere may inspect the design between activations. It cannot
  // modify it via a read handle or a transparent HDL export (35.5, 38.34).
  unsupportedDesign = dpi.anyCallMayAccessDesign() &&
                      !(readable && dpi.exportsAreTransparent());
  design.walk([&](Operation *operation) {
    unsupportedDesign |= isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                             sim::SimReleaseOverrideOp>(operation);
  });
}

void ClockedKernelFusion::findRootInitializer() {
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      rootInitializer = function;
}

void ClockedKernelFusion::indexProcesses() {
  design.walk([&](sim::SimSpawnOp spawn) {
    spawns[spawn.getCalleeAttr().getAttr()].push_back(spawn);
  });
  if (auto uses = analysis::getSymbolUsesConcurrently(&design.getBody()))
    for (const SymbolTable::SymbolUse &use : *uses)
      ++symbolUseCounts[use.getSymbolRef().getRootReference()];

  for (Attribute attribute : nodes)
    if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute))
      fragments[fragment.getFunction().getAttr()].push_back(fragment);

  {
    uint32_t next = 0;
    for (Attribute regionAttribute : graph.getRegions()) {
      auto region = cast<schedule::ComputeRegionAttr>(regionAttribute);
      if (region.getKind() != schedule::ComputeRegionKind::Active)
        continue;
      for (Attribute groupAttribute : region.getGroups())
        for (int64_t member : cast<schedule::ComputeGroupAttr>(groupAttribute)
                                  .getFragments()
                                  .asArrayRef())
          scheduleOrder.try_emplace(static_cast<uint32_t>(member), next++);
    }
  }
}

void ClockedKernelFusion::collectWriters() {
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment)
      continue;
    StringAttr function = fragment.getFunction().getAttr();
    // Ordinary calls execute inside their caller's activation. Their effects
    // are already expanded on the caller's graph fragments; counting the
    // callee again invents an independent writer (notably for static init).
    if (auto callee = symbols->lookup<sim::SimFuncOp>(function);
        callee && callee.getEntryKind() == sim::EntryKind::Function)
      continue;
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getTarget() == schedule::ComputeTargetKind::Local)
        continue;
      bool deferred =
          effect.getDeferred() ||
          effect.getTrigger() == schedule::ComputeTriggerKind::Event;
      std::optional<SmallVector<uint64_t>> roots =
          effectRoots(function, effect);
      if (isWrite(effect.getEffect()) && !roots) {
        unknownWriters.push_back(
            {function, fragment.getBlock(), effect.getEffect(), deferred});
        continue;
      }
      bool reads = effect.getEffect() == schedule::ComputeEffectKind::Read ||
                   effect.getEffect() == schedule::ComputeEffectKind::Watch;
      if (!roots) {
        unknownRead |= reads;
        continue;
      }
      for (uint64_t root : *roots) {
        if (reads)
          readRoots.insert(root);
        if (isWrite(effect.getEffect()))
          writers[root].push_back(
              {function, fragment.getBlock(), effect.getEffect(), deferred});
        if (effect.getEffect() == schedule::ComputeEffectKind::Watch)
          watchers[root].push_back(function);
      }
    }
  }
}

void ClockedKernelFusion::collectFragmentAccesses() {
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment)
      continue;
    StringAttr name = fragment.getFunction().getAttr();
    if (name == rootInitializer.getSymNameAttr())
      continue;
    if (auto function = symbols->lookup<sim::SimFuncOp>(name))
      if (function.getEntryKind() == sim::EntryKind::Final)
        continue;
    FragmentAccesses accesses{name, fragment.getBlock()};
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getTarget() == schedule::ComputeTargetKind::Local)
        continue;
      std::optional<SmallVector<uint64_t>> roots = effectRoots(name, effect);
      auto add = [&](SmallVectorImpl<uint64_t> &list, bool &unknown) {
        if (roots)
          llvm::append_range(list, *roots);
        else
          unknown = true;
      };
      if (effect.getEffect() == schedule::ComputeEffectKind::Watch)
        add(accesses.watched, accesses.unknownWatch);
      else if (effect.getTrigger() == schedule::ComputeTriggerKind::Event)
        add(accesses.atEvent, accesses.unknownAtEvent);
      if (isAccess(effect.getEffect()))
        add(accesses.accessed, accesses.unknown);
    }
    fragmentAccesses.push_back(std::move(accesses));
  }
}

void ClockedKernelFusion::formClockClasses() {
  // Clock alias classes: roots connected by proven copies, which change
  // in exactly the phases of their source.
  for (auto &[destination, copy] : phases->getCopies())
    classes.join(copy.source, destination);
}

void ClockedKernelFusion::indexRootTypes() {
  for (auto declaration :
       design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
    storageTypes[declaration.getId()] = declaration.getType();
    nextStorage = std::max<uint64_t>(nextStorage, declaration.getId() + 1);
  }
  for (auto declaration : design.getBody().front().getOps<sim::SimNetDeclOp>())
    netTypes[declaration.getId()] = declaration.getType();
}

DenseI64ArrayAttr
ClockedKernelFusion::getWaitEvents(Operation *wait,
                                   const analysis::HandleFacts &facts) {
  using Event = std::array<int64_t, 4>;
  SmallVector<Event> events;
  auto add = [&](Value watched, sim::EdgeKind edge) {
    // The facts of a driver name its net. Its own value is only one
    // contribution to that net, which can have other edges (6.6.1).
    if (isa<sim::DriverType>(watched.getType()))
      return false;
    auto found = facts.find(watched);
    if (found == facts.end() || !found->second.descriptor ||
        found->second.formal || found->second.dynamic || !found->second.width ||
        (edge != sim::EdgeKind::Posedge && edge != sim::EdgeKind::Negedge))
      return false;
    std::optional<uint64_t> root = ActivationMemoryAnalysis::getRoot(
        found->second.resource, *found->second.descriptor);
    if (!root)
      return false;
    events.push_back({static_cast<int64_t>(*root),
                      static_cast<int64_t>(found->second.low),
                      static_cast<int64_t>(found->second.width),
                      static_cast<int64_t>(edge)});
    return true;
  };
  if (auto edgeWait = dyn_cast<sim::SimSuspendEdgeOp>(wait)) {
    if (!add(edgeWait.getWatched(), edgeWait.getEdge()))
      return {};
  } else {
    auto anyWait = cast<sim::SimSuspendAnyOp>(wait);
    for (auto [watched, edge] :
         llvm::zip_equal(anyWait.getWatched(), anyWait.getEdges()))
      if (!add(watched, static_cast<sim::EdgeKind>(edge)))
        return {};
  }
  llvm::sort(events);
  events.erase(std::unique(events.begin(), events.end()), events.end());
  SmallVector<int64_t> flat;
  for (const Event &event : events)
    llvm::append_range(flat, event);
  return DenseI64ArrayAttr::get(design.getContext(), flat);
}

bool ClockedKernelFusion::onlyCapturesNBAs(const Member &member) {
  return !member.nbaWrites.empty() && member.writes.empty() &&
         !member.unresolvedUpdate &&
         llvm::all_of(member.bodyBlocks, [](Block *block) {
           return llvm::all_of(*block, [](Operation &op) {
             return isMemoryEffectFree(&op) ||
                    isa<sim::SimRefLoadOp, sim::SimNetReadOp,
                        sim::SimNBAEnqueueOp, sim::SimTerminationRequestedOp,
                        sim::SimReturnOp>(&op);
           });
         });
}

void ClockedKernelFusion::collectMembers() {
  // Clocked members, grouped by clock class, edge, and time-zero
  // behavior.
  DenseMap<GroupKey, unsigned> readGroupSizes;
  // Multi-edge signatures get variants beyond the single-edge startup
  // variants (0..3); their low edge byte remains Change, so opposite-edge
  // exclusion is never applied to a control with independent inputs.
  DenseMap<Attribute, unsigned> multiEventGroups;
  // The bit of a group key for members that need the runtime.
  constexpr unsigned runtimeGroup = 1u << 31;
  rootInitializer.walk([&](sim::SimRandomReserveSourceOp reserve) {
    randomSources.insert(reserve.getSource());
  });
  analysis::ActivationSupportAnalysis support;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.isExternal() ||
        (function.getEntryKind() != sim::EntryKind::AlwaysFF &&
         function.getEntryKind() != sim::EntryKind::Always))
      continue;
    Member member;
    member.function = function;
    member.spawn = rootSpawn(function);
    if (!member.spawn) {
      reject("member spawn");
      continue;
    }
    if (symbolUseCounts.lookup(function.getSymNameAttr()) != 1) {
      reject("member symbol uses");
      continue;
    }
    if (function.getHomeRegion() != sim::EventRegion::Active ||
        function.getDomain() != sim::ExecutionDomain::Design) {
      reject("member region");
      continue;
    }
    Operation *wait = nullptr;
    unsigned suspensions = 0;
    function.walk([&](Operation *operation) {
      if (!isSuspension(operation))
        return;
      ++suspensions;
      wait = operation;
    });
    auto edgeWait = dyn_cast_or_null<sim::SimSuspendEdgeOp>(wait);
    auto anyWait = dyn_cast_or_null<sim::SimSuspendAnyOp>(wait);
    if (suspensions != 1 || (!edgeWait && !anyWait) ||
        wait->hasAttr("resume_region") ||
        !cast<BranchOpInterface>(wait)
             .getSuccessorOperands(0)
             .getForwardedOperands()
             .empty() ||
        wait->getParentRegion() != &function.getBody()) {
      reject("member wait shape");
      continue;
    }
    member.wait = wait->getBlock();
    member.body = wait->getSuccessor(0);
    member.edge = edgeWait ? edgeWait.getEdge() : sim::EdgeKind::Change;
    Block &entry = function.getBody().front();
    auto entryBranch = dyn_cast<cf::BranchOp>(entry.getTerminator());
    if (!entryBranch || entryBranch.getDest() != member.wait ||
        !entryBranch.getDestOperands().empty() ||
        member.wait->getNumArguments() != 0 ||
        member.body->getNumArguments() != 0 || member.body == member.wait ||
        !llvm::all_of(entry.without_terminator(),
                      [](Operation &operation) {
                        return isMemoryEffectFree(&operation);
                      }) ||
        !llvm::all_of(member.wait->without_terminator(),
                      [](Operation &operation) {
                        return isMemoryEffectFree(&operation);
                      })) {
      reject("member entry shape");
      continue;
    }
    if (!collectBodyBlocks(member)) {
      reject("member body shape");
      continue;
    }
    auto source = function.getCodeUnitIdAttr();
    if (!isComputeBodyFusionEligible(
            function, *provenance,
            source && randomSources.contains(source.getUInt()), &*symbols)) {
      reject("member body eligibility");
      continue;
    }
    analysis::HandleFacts facts = provenance->derive(function);
    // Read kernels group their members below (readGroupSizes).
    if (!readable)
      member.waitEvents = getWaitEvents(wait, facts);
    // Whether the clock classes can place the member in a kernel with direct
    // stores.
    bool classed = true;
    // Without that, the member can still share its wait (planSharedWaits).
    auto onlyShare = [&] {
      classed = false;
      member.clockChain.clear();
      member.inverted = false;
      member.eventRoots.clear();
      if (!member.waitEvents)
        return false;
      ArrayRef<int64_t> events = member.waitEvents;
      member.clock = member.origin = events.front();
      if (events.size() > 4) {
        member.eventSignature = member.waitEvents;
        for (size_t index = 0; index != events.size(); index += 4)
          member.eventRoots.push_back(events[index]);
      }
      return true;
    };
    if (!storesDirectly) {
      if (!onlyShare())
        continue;
    } else if (anyWait) {
      struct Event {
        uint64_t root, origin;
        sim::EdgeKind edge;
        unsigned variant;
      };
      SmallVector<Event> events;
      bool supported = true;
      for (auto [watched, encoded] :
           llvm::zip_equal(anyWait.getWatched(), anyWait.getEdges())) {
        Type type = watched.getType();
        auto ref = dyn_cast<sim::RefType>(type);
        auto net = dyn_cast<sim::NetType>(type);
        Type element = ref   ? ref.getElementType()
                       : net ? net.getElementType()
                             : Type{};
        auto root = wholeRoot(watched, facts);
        auto edge = static_cast<sim::EdgeKind>(encoded);
        if (!element || !root || !isClockBit(element) ||
            (edge != sim::EdgeKind::Posedge &&
             edge != sim::EdgeKind::Negedge)) {
          supported = false;
          break;
        }
        unsigned level = initialLevel(*root);
        unsigned variant = level == Initialized             ? level
                           : edge == sim::EdgeKind::Posedge ? level == High
                                                            : level == Low;
        events.push_back({*root, classes.find(*root), edge, variant});
        member.eventRoots.push_back(*root);
      }
      if (!supported || events.empty()) {
        reject("member multi-edge clock");
        if (!onlyShare())
          continue;
      }
      if (classed) {
        llvm::sort(events, [](const Event &a, const Event &b) {
          return std::tie(a.origin, a.edge, a.variant) <
                 std::tie(b.origin, b.edge, b.variant);
        });
        SmallVector<int64_t> signature;
        for (const Event &event : events) {
          signature.push_back(event.origin);
          signature.push_back(static_cast<unsigned>(event.edge));
          signature.push_back(event.variant);
        }
        member.eventSignature =
            DenseI64ArrayAttr::get(design.getContext(), signature);
        member.clock = member.origin = events.front().root;
      }
    } else {
      Type watchedType = edgeWait.getWatched().getType();
      if (auto ref = dyn_cast<sim::RefType>(watchedType)) {
        std::optional<uint64_t> clock =
            wholeStorageRoot(edgeWait.getWatched(), facts);
        if (clock && isClockBit(ref.getElementType())) {
          member.clock = member.origin = *clock;
        } else {
          reject("member clock");
          if (!onlyShare())
            continue;
        }
      } else {
        // An edge event of a copy is an edge event of its source (Table 9-2
        // is symmetric under complement, since `~` maps x and z to x per
        // Table 11-15); a value change is not (`~z` equals `~x`).
        auto net = dyn_cast<sim::NetType>(watchedType);
        if (!net || !isClockBit(net.getElementType()) ||
            member.edge == sim::EdgeKind::Change ||
            !resolveNetClock(edgeWait.getWatched(), facts, member)) {
          reject("member clock");
          if (!onlyShare())
            continue;
        }
      }
    }
    bool native = true;
    llvm::DenseSet<Block *> body(member.bodyBlocks.begin(),
                                 member.bodyBlocks.end());
    for (schedule::ComputeFragmentAttr fragment :
         fragments.lookup(function.getSymNameAttr())) {
      native &= fragment.getTier() == schedule::ComputeTierKind::Native;
      Block *block = blockAt(function, fragment.getBlock());
      if (block && block == member.body) {
        auto order = scheduleOrder.find(fragment.getId());
        if (order != scheduleOrder.end())
          member.order = order->second;
      }
      if (!block || !body.contains(block))
        continue;
      for (auto effect :
           fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
        std::optional<uint64_t> root = effectRoot(effect);
        if (!root) {
          bool shared =
              effect.getTarget() != schedule::ComputeTargetKind::Local;
          member.unresolvedUpdate |=
              shared &&
              (isWrite(effect.getEffect()) ||
               effect.getEffect() == schedule::ComputeEffectKind::Trigger);
          member.unresolvedRead |=
              shared && effect.getEffect() == schedule::ComputeEffectKind::Read;
          continue;
        }
        switch (effect.getEffect()) {
        case schedule::ComputeEffectKind::Read:
          member.reads.insert(*root);
          break;
        case schedule::ComputeEffectKind::NBA:
          member.nbaWrites.insert(*root);
          break;
        case schedule::ComputeEffectKind::Write:
        case schedule::ComputeEffectKind::Drive:
        case schedule::ComputeEffectKind::Trigger:
          member.writes.insert(*root);
          break;
        default:
          break;
        }
      }
    }
    if (!native) {
      reject("member tier");
      continue;
    }
    // The explicit reads of the member's own clock. A message that prints the
    // clock is the common case. Calls and copies may read it without such an
    // operation, which the kernel cannot redirect.
    for (Block *block : member.bodyBlocks)
      block->walk([&](Operation *operation) {
        if (isa<sim::SimCallOp, sim::SimRefCopyOp>(operation)) {
          member.opaqueClockRead = true;
          return;
        }
        std::optional<uint64_t> root;
        if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
          root = wholeStorageRoot(load.getReference(), facts);
        } else if (auto read = dyn_cast<sim::SimNetReadOp>(operation)) {
          auto found = facts.find(read.getNet());
          if (found != facts.end() && found->second.descriptor &&
              found->second.resource == schedule::ComputeResourceKind::Net &&
              !found->second.dynamic && found->second.low == 0 &&
              found->second.width == found->second.rootWidth)
            root = ActivationMemoryAnalysis::getRoot(
                schedule::ComputeResourceKind::Net, *found->second.descriptor);
        }
        if (root && *root == member.clock)
          member.clockReads.push_back(operation);
      });
    bool sharesWait = member.waitEvents && onlyCapturesNBAs(member);
    if (!classed && !sharesWait)
      continue;
    resetLayout.observe(member, facts);
    collectPreamble(member);
    if (sharesWait)
      waitCandidates.push_back(member);
    if (!classed)
      continue;
    if (readable) {
      // Group one actual edge in Active (4.7). Preserve all source NBA
      // captures and commit order (4.6, 10.4.2, 38.36.1). The body may only
      // read operands and enqueue NBAs, so a client cannot reenter halfway
      // through it or distinguish a removed process's local activation.
      if (member.eventSignature || !onlyCapturesNBAs(member))
        continue;
      GroupKey key{member.clock, static_cast<unsigned>(member.edge)};
      // Bound the number of source writers a single subscription can send
      // through a publishing executor. The low byte encodes the edge.
      constexpr unsigned membersPerReadKernel = 32;
      unsigned partition = readGroupSizes[key]++ / membersPerReadKernel;
      key.second |= partition << 8;
      groups[key].push_back(std::move(member));
      continue;
    }
    // The clock loop runs an activation either itself or in the runtime as a
    // whole. So the processes that need the runtime get a kernel of their own:
    // the others do not go there with them, and one activation serves them all.
    // Processes at one edge can run in any order (4.7), and each keeps its own
    // random sequence (18.14).
    auto needsRuntime = [&](Operation *op) {
      return support.classify(op) == analysis::ActivationSupport::Runtime;
    };
    unsigned runtime =
        (support.findRuntimeOperation(member.bodyBlocks,
                                      [&](sim::SimCallOp call) {
                                        return symbols->lookup<sim::SimFuncOp>(
                                            call.getCallee());
                                      }) ||
         llvm::any_of(member.preamble, needsRuntime) ||
         llvm::any_of(member.wait->without_terminator(),
                      [&](Operation &op) { return needsRuntime(&op); }))
            ? runtimeGroup
            : 0;
    if (member.eventSignature) {
      auto group =
          multiEventGroups
              .try_emplace(member.eventSignature, multiEventGroups.size() + 16)
              .first;
      groups[{classes.find(member.origin), group->second << 8 | runtime}]
          .push_back(std::move(member));
      continue;
    }
    // Members are equivalent when their edge events coincide in every time
    // slot, including the time-zero updates of copies (4.9.1, 23.3.3.3).
    // Relative to the class, a complemented chain swaps posedge and negedge.
    // With the class source quiet at time zero (checked per kernel), a
    // variable keeps its initial level then, while a net copy moves once from
    // z to its source's value. A posedge there needs a final 1 from a level
    // other than 1 and a negedge a final 0 from a level other than 0
    // (Table 9-2), so members agree at time zero when their roots agree on
    // whether the initial level rules the edge out; any edge needs the level.
    sim::EdgeKind edge = member.edge;
    unsigned level = initialLevel(member.clock);
    if (member.inverted) {
      if (edge == sim::EdgeKind::Posedge)
        edge = sim::EdgeKind::Negedge;
      else if (edge == sim::EdgeKind::Negedge)
        edge = sim::EdgeKind::Posedge;
      if (level == Low || level == High)
        level = level == Low ? High : Low;
    }
    unsigned variant = level;
    if (level != Initialized && edge == sim::EdgeKind::Posedge)
      variant = level == High;
    else if (level != Initialized && edge == sim::EdgeKind::Negedge)
      variant = level == Low;
    groups[{classes.find(member.origin),
            static_cast<unsigned>(edge) | variant << 8 | runtime}]
        .push_back(std::move(member));
  }
}

void ClockedKernelFusion::buildObserverModels() {
  buildModel(real, /*assumeArmed=*/false);
  armingCounter = schedule::get<schedule::Field::ArmingCounter>(design);
  if (armingCounter && armingCounter.size() == 2) {
    armed = std::make_unique<ObserverModel>();
    buildModel(*armed, /*assumeArmed=*/true);
  }
  // The model that decides a kernel's shape: the state an armed design runs
  // in once every block is armed.
  primary = armed ? armed.get() : &real;
}

void ClockedKernelFusion::findEndingFragments() {
  design.walk([&](sim::SimObserverBindOp binding) {
    auto evaluator = symbols->lookup<sim::SimFuncOp>(binding.getEvaluator());
    conditionEnds |= !evaluator || evaluator.isExternal() ||
                     EndsSimulationAnalysis::ends(endingSolver, evaluator);
  });
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment)
      continue;
    StringAttr name = fragment.getFunction().getAttr();
    auto function = symbols->lookup<sim::SimFuncOp>(name);
    if (!function || function.isExternal())
      continue;
    if (function.getEntryKind() == sim::EntryKind::Final) {
      for (auto effect :
           fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
        if (effect.getEffect() != schedule::ComputeEffectKind::Read ||
            effect.getTarget() == schedule::ComputeTargetKind::Local)
          continue;
        if (std::optional<SmallVector<uint64_t>> roots =
                phases->getEffectRoots(name, effect))
          llvm::append_range(finalReads, *roots);
        else
          unknownFinalRead = true;
      }
      continue;
    }
    Block *block = blockAt(function, fragment.getBlock());
    if (block && llvm::any_of(*block, [&](Operation &operation) {
          return operation
              .walk([&](Operation *nested) {
                return endsSimulation(nested, *symbols,
                                      [&](sim::SimFuncOp callee) {
                                        return EndsSimulationAnalysis::ends(
                                            endingSolver, callee);
                                      })
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted();
        }))
      endingFragments.insert({name, fragment.getBlock()});
  }
}

void ClockedKernelFusion::collectClassMembers() {
  for (auto &[destination, copy] : phases->getCopies()) {
    classMembers[classes.find(destination)].push_back(destination);
    classMembers[classes.find(copy.source)].push_back(copy.source);
  }
}

void ClockedKernelFusion::collectMemberWaits() {
  for (auto &[key, members] : groups)
    for (Member &member : members)
      memberWaits.insert(member.wait->getTerminator());
}

void ClockedKernelFusion::collectMultiEdgeEvents() {
  for (auto &[key, members] : groups)
    for (const Member &member : members) {
      if (!member.eventSignature)
        continue;
      auto wait = cast<sim::SimSuspendAnyOp>(member.wait->getTerminator());
      MultiEdgeEvents &events =
          multiEdgeMembers[sim::SimFuncOp(member.function).getSymNameAttr()];
      events.roots.assign(member.eventRoots.begin(), member.eventRoots.end());
      events.edges.clear();
      for (int32_t edge : wait.getEdges())
        events.edges.push_back(static_cast<sim::EdgeKind>(edge));
    }
}

void ClockedKernelFusion::collectEdgeBodies() {
  for (auto &[key, members] : groups) {
    sim::EdgeKind edge = groupEdge(key);
    bool directed =
        edge == sim::EdgeKind::Posedge || edge == sim::EdgeKind::Negedge;
    for (Member &member : members) {
      if (directed) {
        EdgeBodies &bodies =
            edgeBodies[{key.first, static_cast<unsigned>(edge)}];
        analysis::ComputeGraphBlockIndex graphBlocks;
        DenseMap<Block *, uint32_t> position;
        for (auto [index, block] :
             llvm::enumerate(graphBlocks.getBlocks(member.function)))
          position[block] = index;
        for (Block *block : member.bodyBlocks) {
          bodies.blocks.insert(block);
          if (auto index = position.find(block); index != position.end())
            bodies.indices.insert(
                {member.function.getSymNameAttr(), index->second});
        }
      }
      SmallVector<uint64_t> &roots = classClockRoots[key.first];
      roots.push_back(member.clock);
      llvm::append_range(roots, member.clockChain);
      for (uint64_t root : member.clockChain)
        if (root != member.origin)
          classNetCopies[key.first].insert(root);
    }
  }
}

void ClockedKernelFusion::reportRejections() {
  if (report)
    for (auto &[reason, total] : rejections)
      llvm::errs() << "talos clocked kernel rejection: " << reason << " = "
                   << total << '\n';
}

void ClockedKernelFusion::reportDiagnostics() {
  reportRejections();
  if (report) {
    // The processes whose observation keeps the most roots on their NBAs.
    DenseMap<int64_t, StringRef> hierarchies;
    for (auto unit : design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
      hierarchies[unit.getId()] = unit.getHierarchicalName();
    SmallVector<std::pair<unsigned, StringAttr>> observers;
    for (auto &[observer, total] : primary->observedRootsBy)
      observers.emplace_back(total, observer);
    llvm::sort(observers, [](const auto &a, const auto &b) {
      return std::make_pair(b.first, a.second.getValue()) <
             std::make_pair(a.first, b.second.getValue());
    });
    for (auto [total, observer] : ArrayRef(observers).take_front(12)) {
      StringRef hierarchy;
      std::string reason;
      if (auto function = observer ? symbols->lookup<sim::SimFuncOp>(observer)
                                   : sim::SimFuncOp{}) {
        if (IntegerAttr unit = function.getCodeUnitIdAttr())
          hierarchy = hierarchies.lookup(unit.getInt());
        CombinationalFusionFailure failure;
        if (!primary->combinational->analyze(function, *provenance,
                                             /*interleaved=*/true, &failure,
                                             /*finalValuesOnly=*/true))
          reason = failure.getMessage();
      }
      llvm::errs() << "talos clocked kernel observed roots: observer="
                   << (observer ? observer.getValue() : "<unknown>")
                   << " hierarchy=\"" << hierarchy << "\" roots=" << total
                   << " reason=" << reason << '\n';
    }
  }
}

void ClockedKernelFusion::run() {
  module = design->getParentOfType<ModuleOp>();
  report = module && native::has<native::DebugTiming>(module);
  graph = schedule::getComputeGraph(design);
  readable = graph && graph.getVpi() == schedule::ComputeVPIMode::Read &&
             module && native::has<native::ReadableEvalState>(module);
  if (!graph ||
      (graph.getVpi() != schedule::ComputeVPIMode::Off && !readable) ||
      graph.getWorkers() != 1) {
    if (report)
      llvm::errs() << "talos clocked kernel: skipped design: graph\n";
    return;
  }
  // Only always and always_ff processes can contribute a member or a
  // shared wait. Avoid building activation and observer models for an
  // entire continuous network when there is nothing to fuse.
  if (llvm::none_of(design.getOps<sim::SimFuncOp>(), [](auto function) {
        auto kind = function.getEntryKind();
        return kind == sim::EntryKind::Always ||
               kind == sim::EntryKind::AlwaysFF;
      })) {
    if (report)
      llvm::errs()
          << "talos clocked kernel: skipped design: no always processes\n";
    return;
  }
  findUnsupportedAccess();
  if (readable &&
      design
          .walk([](Operation *op) {
            return isa<sim::SimProcessControlOp, sim::SimControlDisableOp,
                       sim::SimControlDisableSelectedOp,
                       sim::SimDisableChildrenOp>(op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted())
    return bail("external process control");
  if (unsupportedDesign) {
    bail("override or foreign call");
    if (readable)
      return;
  }

  symbols.emplace(design);
  provenance.emplace(design);
  provenance->prepare(design);
  nodes = graph.getNodes();
  findRootInitializer();
  if (!rootInitializer)
    return bail("no root initializer");
  indexProcesses();
  phases.emplace(design, *provenance);
  if (phases->isValid()) {
    collectWriters();
  } else {
    bail("phase analysis");
    if (readable)
      return;
  }
  storesDirectly = !unsupportedDesign && phases->isValid();
  if (!storesDirectly) {
    collectMembers();
    planSharedWaits();
    recordResetLayout();
    buildKernels();
    if (hasFailed())
      return;
    reportRejections();
    if (builtKernel)
      design.removeComputeGraphAttr();
    return;
  }
  collectFragmentAccesses();
  formClockClasses();
  indexRootTypes();
  collectMembers();
  buildObserverModels();
  // IEEE 1800-2023 20.2 and 9.2.3: `$finish` ends the simulation at once,
  // and final procedures then read the state with no remaining scheduled
  // event executed, including NBAs still pending. Find the activations that
  // may end the simulation and the roots final procedures read.
  endingSolver.load<EndsSimulationAnalysis>(*symbols);
  if (failed(endingSolver.initializeAndRun(design)))
    return bail("end-of-simulation analysis");
  findEndingFragments();
  collectClassMembers();
  collectMemberWaits();
  collectMultiEdgeEvents();
  collectEdgeBodies();
  planKernels();
  planSharedWaits();
  recordResetLayout();
  buildKernels();
  if (hasFailed())
    return;
  reportDiagnostics();
  if (builtKernel)
    design.removeComputeGraphAttr();
}

namespace {

void TalosSimFuseClockedKernelsPass::runOnOperation() {
  ClockedKernelFusion fusion(getOperation(), defer);
  fusion.run();
  if (fusion.hasFailed())
    signalPassFailure();
  kernels += fusion.kernels;
  fusedMembers += fusion.fusedMembers;
  directRoots += fusion.directRoots;
  snapshotRoots += fusion.snapshotRoots;
  delayedRoots += fusion.delayedRoots;
  delayedSites += fusion.delayedSites;
  retainedRoots += fusion.retainedRoots;
  directSites += fusion.directSites;
  gatedRoots += fusion.gatedRoots;
  sharedWaits += fusion.sharedWaits;
}

} // namespace

} // namespace talos
