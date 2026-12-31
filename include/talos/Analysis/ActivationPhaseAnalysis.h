//===- ActivationPhaseAnalysis.h - Time-slot phases -------------*- C++ -*-===//
#ifndef TALOS_ANALYSIS_ACTIVATIONPHASEANALYSIS_H
#define TALOS_ANALYSIS_ACTIVATIONPHASEANALYSIS_H

#include "mlir/Analysis/DataFlowFramework.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseMap.h"
#include <memory>

namespace talos::analysis {

/// Tracks the Active passes in which blocks execute and roots change (IEEE
/// 1800 4.5). Phase 1 precedes the first NBA barrier; phase p + 1 follows the
/// p-th. Inactive-to-Active promotion stays within the same phase.
///
/// Function bodies are summarized in parallel, then joined across processes:
/// - Root-started processes begin in phase 1; forks and tasks inherit callers.
/// - Positive constant delays resume in phase 1. Unknown delays or unmodeled
///   triggers may resume in any phase.
/// - Signal waits inherit their roots' change phases. Blocking writes use
///   the writer's phase, immediate NBAs the next, and delayed NBAs any phase.
/// - The bit of simulation.time_step.notify changes in phase 1 of each slot
///   after time zero.
/// - Non-suspending tasks preserve caller phases; proven copies preserve
///   source change phases.
///
/// Time zero is tracked separately: a positive delay cannot observe startup
/// publications. Activations can interleave only where their phase sets meet
/// in the same slot category. Synchronous function effects belong to their
/// callers' verified graph summaries. Reference formals resolve through all
/// direct task-call and spawn sites, including forwarded captures.
class ActivationPhaseAnalysis {
public:
  /// Bit i is phase i + 1; bit 31 also stands for every later phase, so NBA
  /// feedback widens upward and keeps its minimum.
  using PhaseSet = uint32_t;
  static constexpr PhaseSet firstPhase = 1;
  static constexpr PhaseSet anyPhase = ~PhaseSet{0};
  /// The phases after one more NBA region.
  static PhaseSet afterNBA(PhaseSet phases) {
    if (phases == anyPhase)
      return anyPhase;
    return (phases << 1) | ((phases >> 30) ? PhaseSet{1} << 31 : 0);
  }
  /// Phases in the time-zero slot and in every later slot.
  struct Phases {
    PhaseSet zero = 0, later = 0;
    static Phases any() { return {anyPhase, anyPhase}; }
    bool empty() const { return !zero && !later; }
    bool meets(Phases other) const {
      return (zero & other.zero) || (later & other.later);
    }
    Phases operator|(Phases other) const {
      return {zero | other.zero, later | other.later};
    }
    bool operator==(Phases other) const {
      return zero == other.zero && later == other.later;
    }
    bool operator!=(Phases other) const { return !(*this == other); }
  };
  static Phases afterNBA(Phases phases) {
    return {afterNBA(phases.zero), afterNBA(phases.later)};
  }

  /// A root-started continuous process `loop: %v = load src; store %v to
  /// dst; wait change src` that is the only writer of `dst`, where neither
  /// root is statically initialized. Both start at X, so `dst` has the value
  /// sequence of `src` (23.3.3, 4.9.1): it changes exactly when `src` does,
  /// and the copy's time-zero evaluation is no update event.
  struct Copy {
    uint64_t source;
    mlir::StringAttr process;
  };
  using Copies = llvm::DenseMap<uint64_t, Copy>;

  /// A whole-root copy with one writer and no other effects. An initialized
  /// source can give the copy an extra startup transition, so this relation
  /// does not certify identical value sequences or replacing its event wait.
  /// Clock cadence proofs can follow the source while retaining the wait.
  struct ClockCopy {
    uint64_t source;
    mlir::StringAttr process;
  };
  using ClockCopies = llvm::DenseMap<uint64_t, ClockCopy>;

  /// What one block contributes to the solve, from its own function and the
  /// compute graph. A block's phases are constant: they change only across
  /// suspensions, so solves over activations are over blocks.
  struct BlockInfo {
    /// How the terminator carries the block's activation to its successors.
    enum class Transfer : uint8_t {
      /// No suspension: the successor continues the same activation.
      Plain,
      /// A task call: the same activation unless the callee suspends.
      TaskCall,
      /// A positive constant delay, a zero (or negative) constant delay, or a
      /// variable delay.
      Positive,
      Zero,
      Variable,
      /// Never resumes.
      Forever,
      /// Resumes when one of `watched` changes.
      Watch,
      /// Resumes when the event `watched` holds is triggered.
      Event,
      /// Any other suspension, or a wait on an unresolved handle.
      Unknown,
    };
    /// How a write updates its root relative to the writer's phases.
    enum class Update : uint8_t { Same, AfterNBA, Any };

    Transfer transfer = Transfer::Plain;
    mlir::Operation *terminator = nullptr;
    llvm::SmallVector<uint64_t, 1> watched;
    /// Neighbors over executable CFG edges: a branch on constant operands
    /// takes only the selected edge.
    llvm::SmallVector<mlir::Block *, 2> predecessors, successors;
    /// Functions the block's spawns and task calls start, and the task-call
    /// terminator's callee.
    llvm::SmallVector<mlir::StringAttr, 1> spawnNames, taskCallNames;
    llvm::SmallVector<mlir::Operation *, 1> spawns, taskCalls;
    mlir::StringAttr calleeName;
    mlir::Operation *callee = nullptr;
    bool calleeSuspends = false;
    /// The terminator returns; `returns` also needs a task some modeled call
    /// enters.
    bool isReturn = false, returns = false;
    /// Reachable from the function entry over executable edges.
    bool reachable = false;
    /// The block has a compute-graph fragment, whose effects follow.
    bool hasEffects = false;
    /// Roots changed by blocking writes, drives and NBAs, with how each
    /// update relates to the writer's phases; `anyRoot` when unresolved.
    llvm::SmallVector<std::pair<uint64_t, Update>, 2> writes;
    /// Roots changed by blocking writes and drives or triggered, which wake
    /// waiters in the writer's phase; `anyRoot` when unresolved.
    llvm::SmallVector<uint64_t, 2> wakes;
    /// The same for what the conditions of the block's waits change, which
    /// happens at the events of the waits and not when the block runs.
    llvm::SmallVector<uint64_t, 2> eventWakes;
    /// (destination, source) of the function's proven copies.
    llvm::SmallVector<std::pair<uint64_t, uint64_t>, 1> copies;
  };
  /// Root key standing for every root an unresolved write may update.
  static constexpr uint64_t anyRoot = ~uint64_t{0};

  /// `design` must carry its verified compute graph.
  ActivationPhaseAnalysis(sim::SimDesignOp design,
                          const HandleDataflowAnalysis &handles);
  ~ActivationPhaseAnalysis();
  ActivationPhaseAnalysis(ActivationPhaseAnalysis &&);

  bool isValid() const { return valid; }
  /// Phases in which `block` may execute; empty if it never runs in a slot.
  Phases getPhases(mlir::Block *block) const;
  Phases getPhases(mlir::StringAttr function, uint32_t blockIndex) const;
  /// Phases in which a root (ActivationMemoryAnalysis root encoding) may
  /// change, including writes whose target is unresolved.
  Phases getChangePhases(uint64_t root) const;
  /// Every root an effect of `function`'s graph fragments may denote. Reference
  /// formals resolve through every task-call/spawn site; nullopt when
  /// unresolved.
  std::optional<llvm::SmallVector<uint64_t>>
  getEffectRoots(mlir::StringAttr function,
                 schedule::ComputeEffectAttr effect) const;
  /// Proven copies, keyed by destination root.
  const Copies &getCopies() const;
  const ClockCopies &getClockCopies() const;
  /// The root a handle in `function` denotes, if it is known.
  std::optional<uint64_t> getRoot(sim::SimFuncOp function,
                                  mlir::Value handle) const;
  /// Whether every start of `function` is a spawn or task call this analysis
  /// models; other entries may occur in any phase.
  bool isModeledStart(mlir::StringAttr function) const;
  /// Whether a task may suspend before it returns.
  bool taskSuspends(mlir::StringAttr task) const;
  /// The compute-graph effects of one block, or null without a fragment.
  mlir::ArrayAttr getFragmentEffects(mlir::Block *block) const;
  /// The summary of a block of a defined function, or null.
  const BlockInfo *getBlockInfo(mlir::Block *block) const;
  /// Every summarized block.
  const llvm::DenseMap<mlir::Block *, BlockInfo> &getBlockInfos() const;

  struct Shared;

private:
  static void findCopies(Shared &facts);
  bool valid = false;
  std::unique_ptr<Shared> shared;
  std::unique_ptr<mlir::DataFlowSolver> solver;
};

} // namespace talos::analysis

#endif
