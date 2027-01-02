//===- SimulationAnalysis.h - Simulation analysis utilities ----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_SIMULATIONANALYSIS_H
#define TALOS_ANALYSIS_SIMULATIONANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationEnums.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/IR/Value.h"
#include "mlir/Pass/AnalysisManager.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"

#include <cstdint>
#include <optional>

namespace talos::sim {
class SimDesignOp;
class SimFuncOp;
} // namespace talos::sim

namespace talos::analysis {

/// Which NBA commit roots may merge several updates between two NBA barriers
/// into one old-to-final transition. IEEE 1800-2023 4.6(b) performs each NBA
/// in execution order and 9.4.2 detects an event on each resulting update, so
/// a merge is sound only for a root whose intermediate values nothing can
/// observe. The design's schedule::metadata::nbaTransientObservable records the
/// observable roots; without it every root is treated as observable.
class NBAMergeSafety {
public:
  explicit NBAMergeSafety(sim::SimDesignOp design);
  bool isInvalidated(const mlir::AnalysisManager::PreservedAnalyses &pa) const {
    return !pa.isPreserved<NBAMergeSafety>();
  }
  /// Nothing observes an intermediate value: any merge, including a
  /// compile-time fold that drops the earlier write, is exact.
  bool storageMayMerge(uint64_t descriptor) const {
    return known && !observable.contains(descriptor) &&
           !changeWatched.contains(descriptor) &&
           !perRootOrdered.contains(descriptor);
  }
  /// Only waits for any change observe the root. A merge is exact when it
  /// records bits rewritten with a different value (the transient mask) and
  /// the commit reports them as changed.
  bool storageNeedsTransients(uint64_t descriptor) const {
    return known && changeWatched.contains(descriptor);
  }
  /// Only change waits observe the root, including a two-state converted view.
  /// Its own updates stay unmerged, but cross-root commit order is unseen.
  bool storagePerRootOrdered(uint64_t descriptor) const {
    return known && perRootOrdered.contains(descriptor);
  }
  bool commitMayMerge(uint32_t commit) const {
    auto storage = commitStorage.find(commit);
    return storage != commitStorage.end() && storageMayMerge(storage->second);
  }
  bool commitNeedsTransients(uint32_t commit) const {
    auto storage = commitStorage.find(commit);
    return storage != commitStorage.end() &&
           storageNeedsTransients(storage->second);
  }
  bool commitPerRootOrdered(uint32_t commit) const {
    auto storage = commitStorage.find(commit);
    return storage != commitStorage.end() &&
           storagePerRootOrdered(storage->second);
  }
  /// Under --debug-check-wakeups: processes wait for this root, and a merge
  /// without the mask loses nothing that they could show.
  bool commitIsMergeExempt(uint32_t commit) const {
    auto storage = commitStorage.find(commit);
    return storage != commitStorage.end() &&
           mergeExempt.contains(storage->second);
  }
  bool commitHasPrivateInfluence(uint32_t commit) const {
    auto storage = commitStorage.find(commit);
    return storage != commitStorage.end() &&
           privateInfluence.contains(storage->second);
  }

private:
  bool known = false;
  llvm::DenseSet<uint64_t> observable;
  llvm::DenseSet<uint64_t> changeWatched;
  llvm::DenseSet<uint64_t> perRootOrdered;
  llvm::DenseSet<uint64_t> privateInfluence;
  llvm::DenseSet<uint64_t> mergeExempt;
  llvm::DenseMap<uint32_t, uint64_t> commitStorage;
};

/// Physical bit width used by the canonical simulation state and process
/// frame representations. This includes fixed unpacked aggregates and the tag
/// carried beside an unpacked tagged-union payload.
using ::talos::sim::getSimulationStorageBitWidth;

/// Whether a type contains four-state logic in canonical simulation storage.
/// Managed handles are opaque two-state words even when their pointee types
/// contain logic.
bool containsFourStateLogic(mlir::Type type);

/// Weighted cost shared by IPO growth accounting and compute-graph lane
/// balancing. Terminators are free, ordinary operations cost one, state access
/// costs three, and a remaining direct call costs five.
uint64_t getSimulationOperationCost(mlir::Operation &operation);

/// Sum weighted operation cost recursively below an operation or region.
uint64_t getSimulationOperationCost(mlir::Operation *operation);
uint64_t getSimulationRegionCost(mlir::Region &region);

/// Whether `design` (or an ancestor module) carries frozen schedule, compute
/// graph, or native frame attributes that source-level rewrites must not
/// invalidate.
bool hasFrozenSchedule(sim::SimDesignOp design);

/// One bit sub-interval of a loaded value consumed by downstream users.
struct ConsumedBitRange {
  uint64_t low;
  uint64_t width;
  bool twoStateOnly;
};

/// Return the bit sub-intervals of `loadedValue` (spanning `[baseLow,
/// baseLow + fullWidth)` in its root storage/net) actually consumed by its
/// users, together with whether each sub-interval is used only after two-state
/// conversion (so X/Z transitions that leave converted bits unchanged cannot
/// alter any consumer).
mlir::SmallVector<ConsumedBitRange>
collectConsumedBitRanges(mlir::Value loadedValue, uint64_t baseLow,
                         uint64_t fullWidth);

/// Strip chained `ViewLikeOpInterface` projections from `value`.
mlir::Value stripReferenceViews(mlir::Value value);

/// Return the defining `simulation.ref.alloc` if `reference` projects directly
/// from it through reference-projection ops (and optionally argument-ref
/// views), or nullptr otherwise.
mlir::Operation *getLocalAllocation(mlir::Value reference,
                                    bool includeArgumentViews = false);

/// Whether `reference` projects directly from a local `simulation.ref.alloc`.
bool isLocalAllocationReference(mlir::Value reference,
                                bool includeArgumentViews = false);

/// Collect all CFG/PHI source values that `value` can originate from, tracing
/// through `BranchOpInterface` block arguments and optionally through
/// reference projections. Returns an empty set if any predecessor edge cannot
/// be resolved.
llvm::SetVector<mlir::Value>
collectReferenceSources(mlir::Value value, bool stripRefProjections = true);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_SIMULATIONANALYSIS_H
