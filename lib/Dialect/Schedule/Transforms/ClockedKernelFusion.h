//===- ClockedKernelFusion.h - Clocked kernel fusion ------------*- C++ -*-===//
//
// The state of fusing a design's edge-triggered processes into clocked kernels
// (talos-sim-fuse-clocked-kernels), and the phases that do it, in these files:
// - FuseClockedKernels.cpp: the pass, ClockedKernelFusion::run(), which calls
//   the phases in order, the phases that collect the clocked members, their
//   clock classes, groups and observers, the observer models, the diagnostics,
//   and the helpers several files call;
// - FuseClockedKernelsPlan.cpp: each group's kernel plan: the roots it stores
//   directly, immediately or deferred, and its members' order; the reset
//   layout;
// - FuseClockedKernelsBuild.cpp: each planned kernel's function: its late
//   reads, snapshots, delayed updates and direct stores.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_DIALECT_SCHEDULE_TRANSFORMS_CLOCKEDKERNELFUSION_H
#define TALOS_LIB_DIALECT_SCHEDULE_TRANSFORMS_CLOCKEDKERNELFUSION_H

#include "ComputeFusion.h"
#include "talos/Analysis/ActivationPhaseAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFieldEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationEnums.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Block.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Types.h"
#include "mlir/IR/Value.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Support/LLVM.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace talos {

struct Member {
  sim::SimFuncOp function;
  sim::SimSpawnOp spawn;
  mlir::Block *wait = nullptr;
  mlir::Block *body = nullptr;
  llvm::SmallVector<mlir::Block *> bodyBlocks;
  llvm::SmallVector<mlir::Operation *> preamble;
  uint64_t clock = 0;
  sim::EdgeKind edge = sim::EdgeKind::Change;
  /// The root a net clock follows through exact pure copies, whether the
  /// copies complement it, and every root on that copy chain.
  uint64_t origin = 0;
  bool inverted = false;
  llvm::SmallVector<uint64_t, 2> clockChain;
  /// Multi-edge controls (for example clock or asynchronous reset) retain
  /// their complete wait. Their kernels require the deferred window proof.
  mlir::DenseI64ArrayAttr eventSignature;
  llvm::SmallVector<uint64_t, 2> eventRoots;
  uint32_t order = UINT32_MAX;
  llvm::DenseSet<uint64_t> reads, nbaWrites, writes;
  /// An update whose root is unresolved.
  bool unresolvedUpdate = false;
  /// A read whose root is unresolved.
  bool unresolvedRead = false;
  llvm::SmallVector<unsigned> fusedArguments;
  /// Whole-root reads of `clock` in the body, and whether a call or copy may
  /// read it without such an operation.
  llvm::SmallVector<mlir::Operation *> clockReads;
  bool opaqueClockRead = false;
  /// The kernel redirects `clockReads` to the clock's source root.
  bool redirectClockReads = false;
  /// The events of the wait as (root, low bit, width, edge), sorted and without
  /// duplicates, if each is an edge of fixed bits: two waits with the same list
  /// occur together, whatever changes those bits. Null otherwise.
  mlir::DenseI64ArrayAttr waitEvents;
};

/// A one-bit synchronous control in its known binary states. The branch
/// still evaluates its original SystemVerilog predicate for all four states.
struct ClockedControl {
  uint64_t root;
  bool highOnTrue;
};

// Defined in FuseClockedKernels.cpp.

/// Whether `operation` suspends its process.
bool isSuspension(mlir::Operation *operation);

/// The root a descriptor effect accesses; none for another target.
std::optional<uint64_t> effectRoot(schedule::ComputeEffectAttr effect);

/// Whether an effect of `kind` accesses its root: a read, write, drive, NBA or
/// trigger.
bool isAccess(schedule::ComputeEffectKind kind);

/// Whether an effect of `kind` changes its root: a write, drive or NBA.
bool isWrite(schedule::ComputeEffectKind kind);

/// The storage or net root of a whole-object, constant-address handle.
std::optional<uint64_t> wholeRoot(mlir::Value value,
                                  const analysis::HandleFacts &facts);

/// The storage root of a whole-object, constant-address handle; none for a net
/// root.
std::optional<uint64_t> wholeStorageRoot(mlir::Value value,
                                         const analysis::HandleFacts &facts);

/// Whether `type` is a one-bit clock: four-state `logic` or two-state `bit`.
bool isClockBit(mlir::Type type);

/// The one-bit control a branch `condition` tests, if it reads a whole one-bit
/// root, possibly negated or compared by case equality with a known bit.
std::optional<ClockedControl>
getClockedControl(mlir::Value condition, const analysis::HandleFacts &facts);

/// Whether `value` is a known constant, as a reset arm writes: a two-state
/// integer constant, or a four-state one without X or Z bits (possibly
/// unflattened).
bool isResetLiteral(mlir::Value value);

/// Whether `value` reads a signal through pure operations: a register's data
/// path. A constant (even an X literal) or an opaque call is not.
bool readsRegisterData(mlir::Value value);

/// Estimate reset polarity from the sequential circuit before fusion obscures
/// its individual register updates. A reset arm writes known constants and
/// rearms the process. The other arm can write data to the same register.
struct ResetLayout {
  using Roots = llvm::SmallDenseSet<uint64_t, 4>;
  struct Evidence {
    Roots registers;
    Roots otherEdges;
  };
  llvm::DenseMap<uint64_t, Evidence> levels[2];
  llvm::DenseSet<uint64_t> clocks;

  void observe(const Member &member, const analysis::HandleFacts &facts) {
    if (!member.eventSignature) {
      clocks.insert(member.clock);
      clocks.insert(member.origin);
      clocks.insert(member.clockChain.begin(), member.clockChain.end());
    }
    auto branch =
        mlir::dyn_cast<mlir::cf::CondBranchOp>(member.body->getTerminator());
    if (!branch)
      return;
    auto control = getClockedControl(branch.getCondition(), facts);
    if (!control)
      return;
    for (unsigned arm = 0; arm != 2; ++arm) {
      mlir::Block *block = branch->getSuccessor(arm);
      auto rearm = mlir::dyn_cast<mlir::cf::BranchOp>(block->getTerminator());
      if (!rearm || rearm.getDest() != member.wait ||
          block->getSinglePredecessor() != member.body)
        continue;
      Roots cleared;
      for (mlir::Operation &op : block->without_terminator()) {
        if (mlir::isMemoryEffectFree(&op) && !op.getNumRegions())
          continue;
        auto update = mlir::dyn_cast<sim::SimNBAEnqueueOp>(op);
        auto root = update ? wholeStorageRoot(update.getDestination(), facts)
                           : std::nullopt;
        if (!root || update.getDelay() || !isResetLiteral(update.getValue())) {
          cleared.clear();
          break;
        }
        cleared.insert(*root);
      }
      if (cleared.empty())
        continue;
      bool asserted = control->highOnTrue != (arm != 0);
      Roots data;
      llvm::SmallVector<mlir::Block *> work{branch->getSuccessor(1 - arm)};
      llvm::DenseSet<mlir::Block *> seen{member.wait, member.body, block};
      while (!work.empty()) {
        mlir::Block *other = work.pop_back_val();
        if (!seen.insert(other).second)
          continue;
        for (auto update : other->getOps<sim::SimNBAEnqueueOp>()) {
          auto root = wholeStorageRoot(update.getDestination(), facts);
          if (root && cleared.contains(*root) && !update.getDelay() &&
              readsRegisterData(update.getValue()))
            data.insert(*root);
        }
        llvm::append_range(work, other->getSuccessors());
      }
      if (data.empty())
        continue;
      auto &evidence = levels[asserted][control->root];
      evidence.registers.insert(data.begin(), data.end());
      auto wait =
          mlir::dyn_cast<sim::SimSuspendAnyOp>(member.wait->getTerminator());
      if (!wait)
        continue;
      auto assertedEdge =
          asserted ? sim::EdgeKind::Posedge : sim::EdgeKind::Negedge;
      for (auto [watched, edge] :
           llvm::zip_equal(wait.getWatched(), wait.getEdges()))
        if (wholeRoot(watched, facts) == control->root &&
            static_cast<sim::EdgeKind>(edge) == assertedEdge)
          for (uint64_t peer : member.eventRoots)
            if (peer != control->root)
              evidence.otherEdges.insert(peer);
    }
  }

  void record(sim::SimDesignOp design,
              llvm::function_ref<bool(uint64_t)> timedClock,
              bool report) const {
    llvm::SmallVector<std::tuple<uint64_t, bool, unsigned>> resets;
    for (unsigned level = 0; level != 2; ++level)
      for (const auto &[root, evidence] : levels[level]) {
        if (clocks.contains(root) || timedClock(root) ||
            levels[!level].contains(root))
          continue;
        bool asynchronous =
            llvm::any_of(evidence.otherEdges, [&](uint64_t peer) {
              return clocks.contains(peer) || timedClock(peer);
            });
        // A synchronous shared clear can be a normal operating mode. Its
        // fanout supplies weaker evidence than a separately clocked async pin.
        if (!asynchronous && evidence.registers.size() < 2)
          continue;
        unsigned weight = asynchronous ? 1024
                                       : llvm::PowerOf2Ceil(std::min<size_t>(
                                             1024, evidence.registers.size()));
        resets.emplace_back(root, !level, weight);
      }
    if (resets.empty())
      return;
    llvm::sort(resets);
    llvm::SmallVector<int64_t> records;
    for (auto [root, released, weight] : resets) {
      records.append({static_cast<int64_t>(root), released, weight});
      if (report)
        llvm::errs() << "talos clocked NBA control: root=" << root
                     << " deasserted=" << released << " registers="
                     << levels[!released].find(root)->second.registers.size()
                     << '\n';
    }
    schedule::set<schedule::Field::EvalNBAResetRoots>(
        design, mlir::DenseI64ArrayAttr::get(design.getContext(), records));
  }
};

/// Whether a root is in a combinational cone.
class ConeState final : public mlir::AnalysisState {
public:
  using mlir::AnalysisState::AnalysisState;
  mlir::ChangeResult reach() {
    if (reached)
      return mlir::ChangeResult::NoChange;
    reached = true;
    return mlir::ChangeResult::Change;
  }
  void print(mlir::raw_ostream &os) const override { os << reached; }
  bool reached = false;
};

class ConeRoot final : public mlir::GenericLatticeAnchorBase<
                           ConeRoot, std::pair<uint64_t, mlir::Operation *>> {
public:
  using Base::Base;
  mlir::Location getLoc() const override { return getValue().second->getLoc(); }
  void print(mlir::raw_ostream &os) const override {
    os << "cone of root " << getValue().first;
  }
};

/// Value influence through side-effect-free combinational processes. Toward
/// sources, an exposed output reaches the inputs of every publication to it;
/// toward readers, a reached input reaches the outputs it can influence.
/// Without a value proof, use the conservative watch/write cross-product.
/// This is not general activation reachability: an unrelated watched input
/// can wake the process without influencing a particular output's value.
class ConeAnalysis final : public mlir::DataFlowAnalysis {
public:
  struct Process {
    sim::SimFuncOp function;
    llvm::SmallVector<uint64_t> watched, written;
    /// Input/output root pairs, including publication control and target
    /// dependencies. An unavailable value proof retains the watch
    /// cross-product.
    llvm::SmallVector<std::pair<uint64_t, uint64_t>> dependencies{};
    bool precise = false;
  };
  enum class Direction { Sources, Readers };
  ConeAnalysis(mlir::DataFlowSolver &solver, mlir::Operation *design,
               llvm::ArrayRef<Process> processes,
               llvm::ArrayRef<uint64_t> seeds, Direction direction)
      : mlir::DataFlowAnalysis(solver), design(design), processes(processes),
        seeds(seeds), direction(direction) {
    registerAnchorKind<ConeRoot>();
  }
  mlir::LogicalResult initialize(mlir::Operation *) override {
    for (uint64_t root : seeds)
      propagateIfChanged(state(root), state(root)->reach());
    for (const Process &process : processes)
      if (mlir::failed(visit(pointOf(process))))
        return mlir::failure();
    return mlir::success();
  }
  mlir::LogicalResult visit(mlir::ProgramPoint *point) override {
    auto found = byPoint.find(point);
    if (found == byPoint.end())
      return mlir::success();
    const Process &process = *found->second;
    bool toSources = direction == Direction::Sources;
    if (process.precise) {
      for (auto [input, output] : process.dependencies) {
        uint64_t from = toSources ? output : input;
        uint64_t to = toSources ? input : output;
        if (getOrCreateFor<ConeState>(point, anchor(from))->reached)
          propagateIfChanged(state(to), state(to)->reach());
      }
      return mlir::success();
    }
    llvm::ArrayRef<uint64_t> from =
        toSources ? process.written : process.watched;
    llvm::ArrayRef<uint64_t> to = toSources ? process.watched : process.written;
    if (llvm::none_of(from, [&](uint64_t root) {
          return getOrCreateFor<ConeState>(point, anchor(root))->reached;
        }))
      return mlir::success();
    for (uint64_t root : to)
      propagateIfChanged(state(root), state(root)->reach());
    return mlir::success();
  }
  /// Whether a solved cone contains a root.
  static bool contains(mlir::DataFlowSolver &solver, mlir::Operation *design,
                       uint64_t root) {
    const auto *state = solver.lookupState<ConeState>(
        solver.getLatticeAnchor<ConeRoot>(std::make_pair(root, design)));
    return state && state->reached;
  }

private:
  ConeRoot *anchor(uint64_t root) {
    return getLatticeAnchor<ConeRoot>(std::make_pair(root, design));
  }
  ConeState *state(uint64_t root) {
    return getOrCreate<ConeState>(anchor(root));
  }
  mlir::ProgramPoint *pointOf(const Process &process) {
    sim::SimFuncOp function = process.function;
    mlir::ProgramPoint *point =
        getProgramPointBefore(&function.getBody().front());
    byPoint[point] = &process;
    return point;
  }
  mlir::Operation *design;
  llvm::ArrayRef<Process> processes;
  llvm::ArrayRef<uint64_t> seeds;
  Direction direction;
  llvm::DenseMap<mlir::ProgramPoint *, const Process *> byPoint;
};

/// Union-find over storage roots connected by clock copies.
struct ClockClasses {
  llvm::DenseMap<uint64_t, uint64_t> parent;
  uint64_t find(uint64_t root) {
    auto found = parent.find(root);
    if (found == parent.end() || found->second == root)
      return root;
    uint64_t top = find(found->second);
    parent[root] = top;
    return top;
  }
  void join(uint64_t source, uint64_t destination) {
    parent.try_emplace(source, source);
    parent[find(destination)] = find(source);
  }
};

/// Counts of the kernels a fusion forms and of how they store their NBA roots.
/// The pass adds them to its statistics.
struct FusionCounts {
  /// Clocked kernels formed.
  uint64_t kernels = 0;
  /// Edge-triggered processes fused into kernels.
  uint64_t fusedMembers = 0;
  /// NBA roots stored at their statements.
  uint64_t directRoots = 0;
  /// Direct NBA roots read through a snapshot.
  uint64_t snapshotRoots = 0;
  /// Direct NBA roots updated at the end of the kernel.
  uint64_t delayedRoots = 0;
  /// NBA statements delayed to the end of the kernel.
  uint64_t delayedSites = 0;
  /// Kernel NBA roots kept on the NBA region.
  uint64_t retainedRoots = 0;
  /// NBA statements replaced by direct stores.
  uint64_t directSites = 0;
  /// NBA roots stored directly only in one arming state.
  uint64_t gatedRoots = 0;
  /// Kernels of processes with one common wait that keep every NBA.
  uint64_t sharedWaits = 0;
};

/// The work of talos-sim-fuse-clocked-kernels on one design: fuses the
/// edge-triggered processes of each clock class and edge into clocked kernels
/// with direct NBA stores, and the remaining ones that wait for the same events
/// and only capture NBAs into kernels that keep them. The pass builds one, runs
/// it and reports its counts.
class ClockedKernelFusion : public FusionCounts {
public:
  ClockedKernelFusion(sim::SimDesignOp design, bool defer)
      : design(design), defer(defer) {}
  // Not copyable or movable: primary and the observer models' callbacks point
  // into the object.
  ClockedKernelFusion(const ClockedKernelFusion &) = delete;
  ClockedKernelFusion &operator=(const ClockedKernelFusion &) = delete;

  void run();

  /// Whether run() reported an error.
  bool hasFailed() const { return passFailed; }

private:
  /// Records that the pass fails. The pass reports it after run() returns.
  void signalPassFailure() { passFailed = true; }

  // The phases of run(), in the order it calls them.

  /// Records in unsupportedDesign whether an override or foreign code may
  /// access the design.
  void findUnsupportedAccess();

  /// Finds the design's root initializer.
  void findRootInitializer();

  /// Indexes the spawns of each function, the symbol uses that keep functions
  /// alive, the graph fragments by function, and the schedule order of the
  /// Active fragments.
  void indexProcesses();

  /// Collects each root's writers and watchers, the roots read, and the
  /// accesses of unresolved targets, from the graph's fragments; an ordinary
  /// callee's effects count through its callers' fragments only.
  void collectWriters();
  void collectFragmentAccesses();

  /// Joins the roots that proven copies connect into clock alias classes.
  void formClockClasses();

  /// Indexes the declared type of each storage and net root.
  void indexRootTypes();

  /// Collects the clocked members, the root-spawned edge-triggered processes a
  /// kernel can run, grouped by clock class, edge and time-zero behavior;
  /// counts the others as rejected by reason.
  void collectMembers();

  /// The events of a member's wait (Member::waitEvents), or null.
  mlir::DenseI64ArrayAttr getWaitEvents(mlir::Operation *wait,
                                        const analysis::HandleFacts &facts);

  /// Whether an activation of a member only reads the design and captures NBAs.
  static bool onlyCapturesNBAs(const Member &member);

  /// Builds the observer model of the design as it is and, for a design with an
  /// arming counter, of the state once every armed block is armed; the latter
  /// is then the primary model.
  void buildObserverModels();

  /// Finds the fragments that may end the simulation and the roots final
  /// procedures read.
  void findEndingFragments();

  /// Collects every root of each clock alias class.
  void collectClassMembers();

  /// Collects every member's edge wait.
  void collectMemberWaits();

  /// Records the events of each multi-edge member.
  void collectMultiEdgeEvents();

  /// Collects the body blocks of the members on each edge of each clock class,
  /// each class's clock roots, and the roots its net copy chains update.
  void collectEdgeBodies();

  /// Plans a kernel for each group that qualifies: its members' order, the
  /// roots it stores directly in each arming state, whether it resumes in the
  /// Inactive region, and its function's operands; counts the other groups as
  /// rejected by reason.
  void planKernels();

  /// Plans one kernel for the processes in waitCandidates, except the members
  /// of planned kernels, that wait for the same events. It keeps every NBA.
  void planSharedWaits();

  /// Records the reset polarities the members' reset arms suggest (ResetLayout)
  /// when kernels are planned and the design has no VPI read access; a root a
  /// timed always process writes counts as a clock.
  void recordResetLayout();

  /// Builds each planned kernel: a function that runs its members in order in
  /// one activation, storing its eligible roots at their NBA statements,
  /// through snapshots, or delayed to its end; counts what it forms. Fails if a
  /// member has no context.
  void buildKernels();

  /// Reports the rejections by reason and the observers that keep the most
  /// roots on their NBAs, if the pass reports its decisions.
  void reportDiagnostics();
  /// Reports the rejections by reason, if the pass reports its decisions.
  void reportRejections();

  sim::SimDesignOp design;
  /// Whether a kernel may resume in the Inactive region (the pass's option).
  bool defer;
  bool passFailed = false;

  // The design's module and compute graph, whether the pass reports its
  // decisions (DebugTiming), and whether the design has VPI read access, for
  // which kernels keep their source NBA events.
  mlir::ModuleOp module;
  bool report = false;
  schedule::ComputeGraphAttr graph;
  bool readable = false;

  // Rejected kernel candidates by reason, and whether an override or foreign
  // code may access the design.
  llvm::StringMap<uint64_t> rejections;
  bool unsupportedDesign = false;
  /// Whether kernels may store NBAs directly. Where the design has such access
  /// or no valid phase analysis, processes can only share their waits.
  bool storesDirectly = true;
  /// Counts a rejected kernel candidate by reason.
  void reject(llvm::StringRef reason);
  /// Reports why the design is skipped, if the pass reports its decisions.
  void bail(llvm::StringRef reason);

  // The design's symbols and handle provenance, the nodes of its compute graph,
  // and its root initializer.
  std::optional<mlir::SymbolTable> symbols;
  std::optional<analysis::HandleDataflowAnalysis> provenance;
  mlir::ArrayAttr nodes;
  sim::SimFuncOp rootInitializer;

  // The spawns of each function by callee.
  llvm::DenseMap<mlir::StringAttr, llvm::SmallVector<sim::SimSpawnOp>> spawns;
  // Every symbol reference other than the root spawn keeps a function alive.
  llvm::DenseMap<mlir::StringAttr, unsigned> symbolUseCounts;
  // Fragment inventory by function and block.
  llvm::DenseMap<mlir::StringAttr,
                 llvm::SmallVector<schedule::ComputeFragmentAttr>>
      fragments;
  // Schedule order of Active fragments, used to keep the existing relative
  // order of cohort members wherever no dependence decides it.
  llvm::DenseMap<uint32_t, uint32_t> scheduleOrder;
  // Time-slot phases of every activation and root change (4.5).
  std::optional<analysis::ActivationPhaseAnalysis> phases;
  /// A function's only spawn, if it is in the root initializer's entry block
  /// and its handle is unused; null otherwise.
  sim::SimSpawnOp rootSpawn(sim::SimFuncOp function);
  /// A function's block by index, or null.
  static mlir::Block *blockAt(sim::SimFuncOp function, uint32_t index);

  // The phase analysis's phase sets.
  using Phases = analysis::ActivationPhaseAnalysis::Phases;
  using PhaseSet = analysis::ActivationPhaseAnalysis::PhaseSet;
  // Writers and watchers of each root from the verified graph.
  struct Writer {
    mlir::StringAttr function;
    uint32_t block;
    schedule::ComputeEffectKind kind;
    /// The write lands at another time than its block runs, in any slot and
    /// phase: a delayed one, or one that a wait's condition makes at its event.
    bool deferred = false;
  };
  llvm::DenseMap<uint64_t, llvm::SmallVector<Writer>> writers;
  llvm::DenseMap<uint64_t, llvm::SmallVector<mlir::StringAttr>> watchers;
  llvm::DenseSet<uint64_t> readRoots;
  bool unknownRead = false;
  // Writes of an unresolved target may update any root.
  llvm::SmallVector<Writer> unknownWriters;
  /// What each fragment accesses, except those of the root initializer and of
  /// final procedures: every kernel's plan asks for it.
  struct FragmentAccesses {
    mlir::StringAttr function;
    uint32_t block;
    /// The roots its waits watch, those accessed at their events and those
    /// accessed at all; a flag stands for a target that is not resolved.
    llvm::SmallVector<uint64_t, 1> watched, atEvent, accessed;
    bool unknownWatch = false, unknownAtEvent = false, unknown = false;
  };
  llvm::SmallVector<FragmentAccesses, 0> fragmentAccesses;
  /// The roots an effect of a function's fragment accesses, if they are known.
  std::optional<llvm::SmallVector<uint64_t>>
  effectRoots(mlir::StringAttr function, schedule::ComputeEffectAttr effect);

  // The clock alias classes.
  ClockClasses classes;
  // A clock usually reaches a module as a one-bit net: an input port
  // connection or a net declaration assignment such as `wire c = ~clk;`.
  // Each is a continuous assignment (IEEE 1800-2023 10.3.1, 23.3.3) that
  // updates its net only when the value changes (10.3.2). The clock analysis
  // follows exact, exclusive pure copies of this kind back to the variable
  // they all copy, recording whether an odd number of them complement it.
  std::unique_ptr<analysis::NativeStateLayoutAnalysis> clockLayout;
  std::unique_ptr<analysis::ClockInferenceAnalysis> clockCopies;
  llvm::DenseMap<uint64_t, uint64_t> clockRootAt;
  bool clockCopiesComputed = false;
  /// Computes the clock copies between one-bit roots, on the first net clock
  /// resolveNetClock() follows.
  void computeClockCopies();
  /// Follows a whole one-bit net clock to its origin root.
  bool resolveNetClock(mlir::Value watched, const analysis::HandleFacts &facts,
                       Member &member);

  // The level a clock root holds before its first update: x for 4-state
  // variables, 0 for 2-state variables (Table 6-7), and z for nets (6.6).
  // A declaration initializer gives an initial value only that root has.
  enum InitialLevel : unsigned { Low, High, Unknown, Initialized };

  // The type of each storage and net root, by declaration id.
  llvm::DenseMap<uint64_t, mlir::Type> storageTypes;
  llvm::DenseMap<uint64_t, mlir::Type> netTypes;
  /// The declared type of a storage or net root.
  mlir::Type rootType(uint64_t root);
  /// The InitialLevel of a root.
  unsigned initialLevel(uint64_t root);

  // (class root, edge relative to the class | time-zero variant << 8).
  using GroupKey = std::pair<uint64_t, unsigned>;

  // The clocked members by group, the reset layout the kernels record, and the
  // random sources the root initializer reserves.
  llvm::MapVector<GroupKey, std::vector<Member>> groups;
  // The processes that can share a wait whatever else the design does, and the
  // groups of those that no other kernel runs, by their events.
  std::vector<Member> waitCandidates;
  llvm::MapVector<mlir::Attribute, std::vector<Member>> waitGroups;
  ResetLayout resetLayout;
  llvm::DenseSet<uint64_t> randomSources;
  /// A group's edge relative to its clock class.
  static sim::EdgeKind groupEdge(const GroupKey &key);

  // Transparent combinational processes: the roots each one waits on and
  // the roots it writes. Held-state observers: change-triggered combinational
  // activations that keep some output between activations (see below).
  //
  // Both describe the observers a kernel's direct stores must stay invisible
  // to, in one model of the design. In the design as it is, an armed
  // `always @(list)` block and its arming copy are opaque observers of the
  // list until the block's first event. Once every armed block has seen it
  // (ArmEventCombinational), each runs as an always_comb with that list would
  // and every arming copy has ended (IEEE 1800-2023 9.4.2). A design with
  // armed blocks gets a second model of that state, which a kernel relies on
  // only while the design's arming counter equals its number of armed blocks.
  struct HeldCone {
    llvm::SmallVector<uint64_t> roots;
    /// Held-state observers writing a root of the cone, itself included.
    llvm::SmallVector<mlir::StringAttr> observers;
  };
  struct ObserverModel {
    std::unique_ptr<CombinationalFusionAnalysis> combinational;
    const llvm::DenseSet<uint64_t> *glitchInsensitive = nullptr;
    const llvm::DenseSet<uint64_t> *heldInsensitive = nullptr;
    llvm::DenseMap<mlir::StringAttr, bool> transparentCache;
    std::function<bool(mlir::StringAttr)> isTransparent;
    /// Whether a process has ended in this model: an arming copy, once its
    /// block is armed.
    std::function<bool(mlir::StringAttr)> hasEnded;
    std::vector<ConeAnalysis::Process> combinationalProcesses;
    std::vector<ConeAnalysis::Process> exposureProcesses;
    llvm::DenseMap<mlir::StringAttr, HeldCone> heldCones;
    llvm::DenseMap<uint64_t, llvm::SmallVector<mlir::StringAttr>>
        heldObserversOf;
    llvm::DenseMap<mlir::StringAttr, llvm::SmallVector<uint32_t>> heldBlocks;
    llvm::DenseMap<mlir::StringAttr,
                   llvm::SmallVector<schedule::ComputeFragmentAttr>>
        fragmentsOf;
    // Diagnostics: roots refused as observed, by the observer that exposes
    // them.
    llvm::DenseMap<mlir::StringAttr, unsigned> observedRootsBy;
  };
  // Across kernels and models, for held-state observers (planRoots): the
  // functions a kernel stores a root of some held cone for, and the writers a
  // kernel's proof relied on to execute after its members, keeping their
  // NBAs. One function in both would apply some NBA early that a proof assumed
  // late. Kernels in different arming states can run in one phase, so the two
  // models share them.
  llvm::DenseSet<mlir::StringAttr> heldStorers, trailingWriters;

  // The observer model of the design as it is, and of the state once every
  // armed block is armed, for a design with an arming counter.
  ObserverModel real;
  std::unique_ptr<ObserverModel> armed;
  mlir::DenseI64ArrayAttr armingCounter;

  // The model that decides a kernel's shape: the armed one if there is one.
  ObserverModel *primary = nullptr;
  /// Builds an observer model of the design as it is or, with assumeArmed, of
  /// the state once every armed block is armed.
  void buildModel(ObserverModel &model, bool assumeArmed);

  // The end-of-simulation analysis.
  mlir::DataFlowSolver endingSolver;

  // The fragments that may end the simulation, the roots final procedures read,
  // and whether a final procedure reads an unresolved target.
  llvm::DenseSet<std::pair<mlir::StringAttr, uint32_t>> endingFragments;
  llvm::SmallVector<uint64_t> finalReads;
  bool unknownFinalRead = false;
  /// The condition or the event expression of some wait may end the simulation.
  bool conditionEnds = false;

  // Every root of each clock alias class.
  llvm::DenseMap<uint64_t, llvm::SmallVector<uint64_t>> classMembers;
  /// A process that suspends only on positive constant delays runs at most
  /// once per time slot (9.4.1): a delay always resumes in a later slot.
  // A bound on activations per slot. Even a process that never waits
  // can qualify, independently of periodic clock recognition.
  bool hasOnlyPositiveDelays(mlir::StringAttr name);
  /// A root-spawned initial procedure whose return ends its only execution.
  bool isStartupReader(mlir::StringAttr name);
  /// The internal count of the readers that returned, shared by the kernels
  /// that wait for the same ones.
  mlir::IntegerAttr
  completionCounter(llvm::ArrayRef<sim::SimFuncOp> readers);
  llvm::DenseMap<mlir::ArrayAttr, mlir::IntegerAttr> completionCounters;
  llvm::DenseMap<uint64_t, uint64_t> codeUnitScopes;
  uint64_t nextStorage = 0;

  // Waits of every planned member, which a deferred kernel resumes after.
  llvm::DenseSet<mlir::Operation *> memberWaits;

  // The body blocks of the members on each edge of each clock class, with the
  // edge relative to the class (a complemented chain swaps posedge and
  // negedge). A member suspends only at its edge wait, so its body runs only
  // in time slots in which its clock has that edge (9.4.2). Also every clock
  // root of each class, and the roots its net copy chains update. Both are
  // collected before planning drops members that access their clock: such a
  // process still runs only on its edge.
  struct EdgeBodies {
    llvm::DenseSet<mlir::Block *> blocks;
    llvm::DenseSet<std::pair<mlir::StringAttr, uint32_t>> indices;
  };
  llvm::DenseMap<std::pair<uint64_t, unsigned>, EdgeBodies> edgeBodies;
  llvm::DenseMap<uint64_t, llvm::SmallVector<uint64_t>> classClockRoots;
  llvm::DenseMap<uint64_t, llvm::DenseSet<uint64_t>> classNetCopies;
  // The events of each multi-edge member, for the held-state proof's NBA
  // order. Copied, since planning later removes members from their groups.
  struct MultiEdgeEvents {
    llvm::SmallVector<uint64_t, 2> roots;
    llvm::SmallVector<sim::EdgeKind, 2> edges;
  };
  llvm::DenseMap<mlir::StringAttr, MultiEdgeEvents> multiEdgeMembers;

  // Whether every root of a clock class changes at most once in each time
  // slot after time zero. Copies change exactly when their source does
  // (10.3.2, 23.3.3), so it suffices that the class sources have one writer in
  // later slots, a periodic process, which resumes only from positive delays
  // and so runs at most once per slot (4.4.2.3, 4.5), and that no activation
  // of it stores a source twice. A single change is a posedge, a negedge or
  // neither, never both (9.4.2, Table 9-2), so no later slot then has both
  // edges of the class.
  //
  // At time zero, when nothing but static initialization (which precedes
  // every process, 6.8) writes a class source, the sources and their variable
  // copies keep their values. A copy chain root (a net, or a variable a
  // continuous assignment drives) that starts at x or z, a 4-state net or an
  // uninitialized 4-state variable (6.6, 6.8, Table 6-7), then only moves
  // through x to its source's value or that value's complement (4.9.1,
  // 10.3.2; the complement of x or z is x, 11.4.8). Every edge of that slot
  // then has the direction of the source's value relative to the class, so
  // the time-zero slot also never has both edges. A root that starts at a
  // known value, such as a 2-state variable at 0, passes that stale value on:
  // a net it drives may move from z to it and then on to the final value.
  enum class SlotChanges { Any, OnceLater, Once };
  llvm::DenseMap<uint64_t, SlotChanges> slotChanges;
  unsigned slotProofDepth = 0;
  /// How often the roots of a clock class change in a time slot (the proof
  /// above), memoized in slotChanges.
  SlotChanges classSlotChanges(uint64_t classRoot);

  // A kernel to build, planned on the unmodified design.
  struct Plan {
    GroupKey key;
    std::vector<Member> *members;
    /// The roots the kernel stores directly in some state of the design,
    /// those it stores after the guard opens (all blocks armed or all
    /// readers below returned), and those before.
    llvm::DenseSet<uint64_t> eligibleRoots, openRoots, closedRoots;
    llvm::SmallVector<sim::SimFuncOp> readers;
    bool deferred = false;
    llvm::SmallVector<unsigned> sequence;
    unsigned waitMember = 0;
    llvm::SmallVector<mlir::Value> operands;
    llvm::SmallVector<mlir::Type> inputTypes;
    llvm::SmallVector<mlir::DictionaryAttr> argumentAttrs;
    sim::SimSpawnOp insertionSpawn;
    /// The members share a wait and keep every NBA (planSharedWaits).
    bool sharedWait = false;
    bool afterTimeZero = false;
  };
  std::vector<Plan> plans;
  /// Sets a plan's captures, the union of its members' spawn operands, and the
  /// spawn it replaces. Fails if two members capture a value differently.
  mlir::LogicalResult planCaptures(Plan &plan);
  /// Plans the kernel of one group and appends it to plans, unless the group
  /// stays unfused (for most reasons counted as a rejection); deferrable holds
  /// the groups large enough to try deferral.
  void
  planKernel(const GroupKey &key, std::vector<Member> &members,
             const llvm::DenseSet<const std::vector<Member> *> &deferrable);
  /// Builds one planned kernel. Fails if a member has no context.
  void buildKernel(Plan &plan);

  /// Whether `call` may reach an operation that reads or mutates the calling
  /// process's random stream (IEEE 1800-2023 18.14.1).
  bool calleeUsesSourceRandom(sim::SimCallOp call);
  llvm::DenseMap<mlir::Operation *, bool> sourceRandomCallees;

  // Whether a kernel was built: the compute graph is then stale.
  bool builtKernel = false;
};

} // namespace talos

#endif // TALOS_LIB_DIALECT_SCHEDULE_TRANSFORMS_CLOCKEDKERNELFUSION_H
