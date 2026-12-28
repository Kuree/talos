//===- NativeAOTAnalysis.h - Native scheduler eligibility ------*- C++ -*-===//
//
// Read-only whole-module analysis for native AOT scheduler eligibility.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_NATIVEAOTANALYSIS_H
#define TALOS_ANALYSIS_NATIVEAOTANALYSIS_H

#include "mlir/Support/LLVM.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>
#include <string>

namespace mlir {
class Block;
class ModuleOp;
class Operation;
} // namespace mlir

namespace talos::sim {
class SimDesignOp;
class SimDPICallOp;
class SimFuncOp;
class SimSpawnOp;
class SimSuspendDelayOp;
} // namespace talos::sim

namespace talos::analysis {

/// Certify the compiler-generated one-shot transport commit used by Clause
/// 31.9 delayed timing terminals. The marker is only a provenance gate; the
/// function's complete CFG and effects are checked structurally.
bool isNegativeTimingDelayCommit(sim::SimFuncOp function);

/// Certify the unique source-monitor activation allowed to spawn a Clause
/// 31.9 delayed commit.  Both the complete monitor CFG and the target commit
/// are checked; arbitrary callers cannot inherit the cold-boundary policy.
bool isNegativeTimingDelayMonitorSpawn(sim::SimSpawnOp spawn,
                                       sim::SimFuncOp target);

/// Certify the complete compiler-generated Clause 31.9 delayed-terminal
/// monitor, including its unique transport-commit activation.
bool isNegativeTimingDelayMonitor(sim::SimFuncOp function);

/// Certify a compiler-generated Clause 16.14/31 clock-set coordinator whose
/// occurrence-cohort wait must remain owned by the generic scheduler.
bool isRuntimeClockCoordinator(sim::SimFuncOp function);

/// Certify the compiler-generated covergroup clock-event registration actor.
/// The actor installs one runtime-owned observer during bootstrap and then
/// parks forever, so it is a cold hybrid boundary rather than a schedulable
/// process body.
bool isCovergroupClockingSamplerActor(sim::SimFuncOp function);

/// IEEE 1800-2023 9.2.1: an initial procedure that can finish after its one
/// signal wait, with nothing that keeps a generated eval activation run after
/// it finished inert: no live bit (talos-sim-materialize-clocked-control), no
/// clocked control's retired phase, and not an arming copy, which only sets a
/// bit that nothing clears. No eval body runs such a procedure; it stays a
/// runtime process, which the runtime retires when it finishes.
bool isUnguardedFinishingWaiter(sim::SimFuncOp function);

/// How a wait of an initial procedure belongs to its finite bootstrap prefix
/// (IEEE 1800-2023 9.2.1: an initial procedure executes once).
enum class InitialBootstrap {
  None,
  /// The wait heads a loop carrying repeat state.
  Loop,
  /// No control-flow cycle reaches the wait again.
  Once,
};
InitialBootstrap classifyInitialBootstrapWait(mlir::Operation *wait);

/// IEEE 1800-2023 4.4.2.2, 4.4.2.3: generated evaluation executes an
/// activation in the Active region, or in Inactive for a deferred one. Whether
/// `wait` resumes its process there. A wait that resumes in a later region
/// keeps the generic scheduler, such as a wait on a clocking block event,
/// which resumes in the first Active region after the Observed region (14.10).
bool resumesInEvalRegion(mlir::Operation *wait);

/// Whether the native plan of `module` may become an eval plan: the eval or
/// auto scheduler (which the driver represents as eval with auto_requested
/// until it selects a backend), unless auto declined the eval plan.
bool mayBecomeEvalPlan(mlir::ModuleOp module);

/// Graph cost withheld from native scheduling by one boundary reason.
///
/// A fragment can touch several reasons, so `cost` and `fragments` may overlap
/// between entries and do not sum to the withheld total. The exact partition is
/// `getNativeGraphCost()`, `getExcludedActorCost()` and
/// `getExcludedBlockCost()`.
struct NativeAOTBoundaryCost {
  std::string reason;
  /// Graph cost of fragments this reason contributed to withholding.
  uint64_t cost = 0;
  /// Fragments this reason contributed to withholding.
  uint32_t fragments = 0;
  /// Actors this reason removed from the static inventory outright.
  uint32_t actors = 0;
};

/// Immutable native-scheduler eligibility facts for one module.
///
/// `eligible` means at least one statically bound actor can use native AOT
/// scheduling. `fullyEligible` additionally means the complete design avoids
/// every recorded generic or bytecode boundary.
class NativeAOTAnalysis {
public:
  NativeAOTAnalysis() = default;

  /// Follows the choice that the static superstep records (RuntimeWaiters).
  static NativeAOTAnalysis compute(mlir::ModuleOp module);

  /// Makes that choice: the runtime keeps the always procedures that wait in
  /// more than one place if the rest of the design can then share a generated
  /// plan's calendar with them, and if this is the better plan. Any other
  /// design gets the plan without the split, whole.
  static NativeAOTAnalysis choose(mlir::ModuleOp module);

  /// choose(module).isAOTCostEffective(), without the second plan where the
  /// first one already answers.
  static bool choosesCostEffectivePlan(mlir::ModuleOp module);

  /// Whether the runtime keeps an always procedure only because it waits in
  /// more than one place. Such a plan has to share its calendar (IEEE
  /// 1800-2023 4.5, 9.4.2).
  bool splitsWaiters() const { return !runtimeWaiters.empty(); }

  bool isEligible() const { return eligible; }
  bool isFullyEligible() const { return fullyEligible; }
  /// True when every non-AOT boundary is compiler-generated cold concurrent
  /// assertion work: detached report callbacks or asynchronous disable
  /// observers. Explicit AOT may use the hybrid coordinator for these actors
  /// while retaining the statically bound monitor actors.
  bool isForcedHybridEligible() const { return forcedHybridEligible; }
  /// Whether Auto has enough native work for a closed schedule, or for a
  /// partial periodic island. Lowering still verifies exact fanout and direct
  /// eval ownership.
  bool isAOTCostEffective() const { return aotCostEffective; }
  bool hasPeriodicClockCandidate() const { return periodicClockCandidate; }
  uint64_t getTotalGraphCost() const { return totalGraphCost; }
  uint64_t getNativeGraphCost() const { return nativeGraphCost; }
  /// Graph cost in actors removed from the static inventory outright.
  uint64_t getExcludedActorCost() const { return excludedActorCost; }
  /// Graph cost in admitted actors' individual bytecode blocks.
  uint64_t getExcludedBlockCost() const { return excludedBlockCost; }
  mlir::ArrayRef<std::string> getReasons() const { return reasons; }
  /// Per-reason attribution of the withheld graph cost, most expensive first.
  mlir::ArrayRef<NativeAOTBoundaryCost> getBoundaryCosts() const {
    return boundaryCosts;
  }

  /// One finding that alone keeps the whole design off a generated plan.
  struct DesignBlocker {
    std::string reason;
    /// Where the finding comes from: a process or one of its operations.
    mlir::Operation *operation = nullptr;
  };
  mlir::ArrayRef<DesignBlocker> getDesignBlockers() const {
    return designBlockers;
  }

  const llvm::DenseMap<mlir::Operation *, uint32_t> &getActorSlots() const {
    return actorSlots;
  }
  const llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Block *>> &
  getBytecodeFragments() const {
    return bytecodeFragments;
  }
  /// Actors that keep a static slot but hand every activation to the generic
  /// scheduler at an exact checkpoint: writers of runtime-observed sources,
  /// and actors with a bytecode fragment the generated plan cannot reach.
  const llvm::DenseSet<mlir::Operation *> &getRuntimeCheckpointActors() const {
    return runtimeCheckpointActors;
  }
  /// Why a runtime checkpoint actor is one, for fallback reports.
  struct CheckpointCause {
    std::string reason;
    /// The operation that required the checkpoint, when one did.
    mlir::Operation *blocker = nullptr;
  };
  const llvm::DenseMap<mlir::Operation *, CheckpointCause> &
  getRuntimeCheckpointCauses() const {
    return runtimeCheckpointCauses;
  }
  const llvm::DenseSet<mlir::Operation *> &getRuntimeOwnedFanoutActors() const {
    return runtimeOwnedFanoutActors;
  }
  /// Initial procedures whose end status() or await() can observe (IEEE
  /// 1800-2023 9.7). The activation that ends one must run in the runtime.
  const llvm::DenseSet<mlir::Operation *> &getObservedEndActors() const {
    return observedEndActors;
  }
  const llvm::DenseSet<mlir::Operation *> &
  getNegativeTimingFanoutActors() const {
    return negativeTimingFanoutActors;
  }

private:
  static NativeAOTAnalysis compute(mlir::ModuleOp module, bool splitWaiters);
  /// A split plan when the shared calendar pays for the waiting processes.
  static std::optional<NativeAOTAnalysis>
  chooseSplit(mlir::ModuleOp module);
  bool hasLightWaiters(sim::SimDesignOp design) const;

  /// The processes of splitsWaiters().
  llvm::DenseSet<mlir::Operation *> runtimeWaiters;
  bool eligible = false;
  bool fullyEligible = false;
  bool forcedHybridEligible = false;
  bool aotCostEffective = false;
  bool periodicClockCandidate = false;
  uint64_t totalGraphCost = 0;
  uint64_t nativeGraphCost = 0;
  uint64_t excludedActorCost = 0;
  uint64_t excludedBlockCost = 0;
  mlir::SmallVector<std::string> reasons;
  mlir::SmallVector<NativeAOTBoundaryCost> boundaryCosts;
  mlir::SmallVector<DesignBlocker> designBlockers;
  llvm::DenseMap<mlir::Operation *, uint32_t> actorSlots;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Block *>>
      bytecodeFragments;
  llvm::DenseSet<mlir::Operation *> runtimeCheckpointActors;
  llvm::DenseMap<mlir::Operation *, CheckpointCause> runtimeCheckpointCauses;
  llvm::DenseSet<mlir::Operation *> runtimeOwnedFanoutActors;
  llvm::DenseSet<mlir::Operation *> negativeTimingFanoutActors;
  llvm::DenseSet<mlir::Operation *> observedEndActors;
};

/// How a zero or computed delay fits a clock loop. All fields are false for a
/// constant positive delay, which is an ordinary deadline.
struct DelayRole {
  bool mayBeZero = false;
  bool constant = false;
  /// A zero delay by which the compiler ranks processes in Active.
  bool activeHandoff = false;
  /// The only wait of an initial procedure, which startup reaches.
  bool startup = false;
  /// The process waits in its runtime frame.
  bool runtimeFrame = false;
  /// The process may enter Inactive in a slot of generated code, so the clock
  /// loop cannot share its calendar with the runtime (IEEE 1800-2023 4.4-4.5).
  bool unshared = false;
};
DelayRole classifyDelay(sim::SimSuspendDelayOp delay,
                        const NativeAOTAnalysis &plan);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_NATIVEAOTANALYSIS_H
