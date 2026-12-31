//===- SimulationNBALowering.h - Native NBA lowering support ----*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NBA_LOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NBA_LOWERING_H

#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/PatternMatch.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <string>

namespace mlir {
class TypeConverter;
}

namespace talos::detail {

struct NativeStateLayout;

/// The plan's nba_queued_roots: the variables of which an assignment waits in
/// the queue of the runtime. Present if generated code leaves any out.
inline constexpr llvm::StringLiteral nbaQueuedRootsName =
    "__talos_nba_queued_roots_v1";

/// Whether an assignment to `root` waits in that queue, or'ed into `pending`,
/// the root's bit of the captures. Generated code that leaves an assignment of
/// an equal value out asks for both (IEEE 1800-2023 4.6(b), 10.4.2).
mlir::Value addQueuedRoot(mlir::OpBuilder &builder, mlir::Location location,
                          uint32_t root, mlir::Value pending);

struct NativeStaticNBAPlan {
  void recordSourceRegions(sim::SimDesignOp design);
  /// UINT32_MAX when staging must consult the executing thread.
  uint32_t getStaticNBACommitRegion(sim::SimFuncOp function) const;
  // Eval bodies carry the IDs of the source activations they implement.
  llvm::DenseMap<uint64_t, uint32_t> sourceCommitRegions;
  llvm::SmallVector<talos_rt_static_nba_root> roots;
  llvm::SmallVector<uint64_t> rootDescriptors;
  bool completeSourceWriters = false;
  llvm::SmallVector<talos_rt_static_nba_site> sites;
  llvm::DenseMap<uint64_t, uint32_t> siteRoots;
  // Graph rebuilding gives generated eval clones fresh site IDs. Preserve the
  // source semantic site so mutually exclusive compiler clones do not look
  // like independently ordered NBA statements.
  llvm::DenseMap<uint64_t, uint64_t> siteSemanticOrigins;
  llvm::DenseMap<uint64_t, uint64_t> siteWidths;
  // Sites only a clocked kernel's cold body stages, which runs only before
  // the startup guard opens (schedule.pre_arming_nba).
  llvm::DenseSet<uint64_t> preArmingSites;
  // Semantic origins whose every NBA is reached by an initial procedure's
  // first activation before any suspension. They execute before the eval
  // coordinator first runs and commit before its stagings, so outside the
  // shared runtime calendar they do not open their root's generated queue.
  llvm::DenseSet<uint64_t> startupOrigins;
  // Constant in-range targets certified by handle dataflow at every copy of
  // the site. A missing entry retains the captured dynamic destination.
  llvm::DenseMap<uint64_t, uint64_t> siteFixedOffsets;
  // Roots whose every payload fits the generated ordered queue, which under
  // the shared runtime calendar also takes the updates of runtime actors.
  llvm::SmallVector<uint8_t> runtimeQueueRoots;
  // True when an update of this root may wait in that queue, so every body
  // must stage the root there and none in its accumulator. A narrower
  // merge-safe root has only its accumulator.
  bool sharesOrderedQueue(uint32_t root) const {
    return root < runtimeQueueRoots.size() && runtimeQueueRoots[root] &&
           (roots[root].bit_width > 64 || !mergeSafeRoots[root]);
  }
  // Wide roots that a generated body assigns: its captures can wait in the
  // generated ordered queue. The source process of a body runs between two
  // generated activations when one leaves its rare path to it, so a capture of
  // a runtime actor that went straight to the accumulator would lose its place
  // among them (IEEE 1800-2023 4.6(b), 10.4.2). The runtime keeps the order.
  llvm::SmallVector<bool> generatedWideRoots;
  bool hasGeneratedWideCaptures(uint32_t root) const {
    return root < generatedWideRoots.size() && generatedWideRoots[root];
  }
  // Distinct semantic sites select disjoint fixed root slices / array lanes,
  // or lie on mutually exclusive paths of the same outlined activation.
  // Independent indices cannot alias disjoint lanes. Each site still needs its
  // own once-per-periodic-activation proof and its own generated latch.
  llvm::SmallVector<bool> independentSiteWrites;
  // A root accumulator publishes a single old-to-final transition at the
  // barrier. A second NBA update to the same root can create an intermediate
  // event, even if its bit mask is disjoint from the first update's mask:
  // an event expression spanning both slices can see that value (9.4.2).
  // Event and #0 suspensions can also reenter a single source site before
  // the NBA barrier. Merge only when the plan proves one update per root.
  // IEEE 1800-2017 4.6 requires every NBA to be performed in execution order
  // and 10.4.2 makes each one its own update event, so a root that fails this
  // proof must keep the ordered runtime path.
  llvm::SmallVector<bool> mergeSafeRoots;
  // Source storage lies outside the pre-fusion sparse observer influence cone.
  // Missing proof means false, independently of the once-per-window proof.
  llvm::SmallVector<bool> privateInfluenceRoots;
  /// The bodies that only the coordinator runs can run while the queue of the
  /// runtime has the order of all assignments (nba_queued_roots).
  bool generatedBesideOrderedQueue = false;
  /// The condition of a wait can see the order of two assignments
  /// (analysis::NBAConditionAnalysis). It stays unset where no update is
  /// generated (`roots` is empty, as with --nba-queue=generic): the runtime
  /// then performs all of them, in the order of the assignments.
  bool orderSeenByConditions = false;
  /// The design calls a context import, which can use VPI (1800-2023 35.5.3).
  bool contextImports = false;
  // Immediate source observers either cannot see intermediate writes or are
  // plain change waits reproduced by the accumulator's transient mask.
  llvm::SmallVector<bool> barrierChangeRoots;
  // Conditional source-only proof. Full VPI checks visibility independently
  // of value-domain specialization; fine/cold staging keeps its guarded ABI.
  llvm::SmallVector<bool> guardedMergeRoots;
  // No read/watch anywhere in the design, including future activations, and
  // no external observation. Immediate plain NBA enqueues can be erased;
  // evaluation of their SSA operands and delayed events remains separate.
  llvm::SmallVector<bool> unreadRoots;
  // Closed private roots written only by immediate NBAs in one event region
  // after declaration initialization. With no pending NBA, assigning their
  // current four-state value cannot change state before or at the barrier.
  llvm::SmallVector<bool> unchangedSafeRoots;
  // The same source writer proof for an exclusive read-only FIFO. Its ordered
  // staging path checks both the root's private pending bit and the runtime
  // queues, as an unchanged-safe ordered root's does without the shared
  // calendar.
  llvm::SmallBitVector readOrderedHoldRoots;
  // For a fixed site on a mixed-writer root, the extent starting at its
  // captured offset that is disjoint from every immediate write.
  llvm::DenseMap<uint64_t, uint64_t> unchangedSiteWidths;
  bool canDiscardUnchanged(uint32_t root, uint64_t site, uint64_t offset,
                           uint64_t width) const {
    if (root < unchangedSafeRoots.size() && unchangedSafeRoots[root])
      return true;
    auto range = unchangedSiteWidths.find(site);
    return range != unchangedSiteWidths.end() && width <= range->second &&
           siteRoots.at(site) == root && siteFixedOffsets.at(site) == offset;
  }
  // Merge-safe roots whose watchers wait for any change. Each merge into
  // their accumulator ORs bits rewritten with a different value into its
  // transient mask; each commit reports those bits as changed.
  llvm::SmallVector<bool> trackTransients;
  // Roots whose watchers all wait for any change, at any width. A latch that
  // provably stages one update per barrier per bit is exact for them: with no
  // bit written twice there is no intermediate value to lose.
  llvm::SmallVector<bool> changeWatchedRoots;
  // Roots watched only by change waits including a two-state converted view:
  // their own updates stay ordered per root, without requiring global
  // cross-root ordering with unrelated roots (IEEE 1800-2023 6.11.2, 7.3.1).
  llvm::SmallVector<bool> perRootOrderedRoots;
  // Under --debug-check-wakeups, the roots that merge without a mask although
  // processes wait for them, as nothing is lost.
  llvm::SmallVector<bool> mergeExemptRoots;
  llvm::SmallVector<bool> wholeChangeBanks;
  llvm::SmallVector<std::string> generatedAccumulators;
  // Canonical state-plane bit offset for each root. This is revision-coupled
  // lowering metadata, not a second state allocation.
  llvm::SmallVector<uint64_t> generatedOffsets;
  // Fixed NBA event region for roots whose every reachable site is a direct
  // scalar stage in the same region. UINT32_MAX denotes a mixed or unsupported
  // root. Region and full-root coverage are separate proofs: fixed partial
  // writes still require a write mask but not valid/region bookkeeping.
  llvm::SmallVector<uint32_t> generatedCommitRegions;
  // Every writer uses a clean generated scalar capture. Only these roots may
  // derive validity from the dirty index inside eval; runtime handoff exports
  // canonical fields. Region/geometry facts alone do not prove this protocol.
  llvm::SmallVector<bool> generatedCompactStages;
  llvm::SmallVector<bool> generatedFullRootStages;
  // Nonzero when every reachable direct scalar enqueue writes the same fixed
  // root mask. The accumulator value can then be overwritten instead of
  // read-modify-written; repeated activations retain normal last-write wins.
  llvm::SmallVector<uint64_t> generatedFixedWriteMasks;
};

/// Compare a captured chunk with both canonical planes, excluding adjacent
/// packed bits. The caller must prove the captured target is fixed/in-range.
mlir::Value buildNativeNBAChange(mlir::OpBuilder &builder,
                                 mlir::Location location, uint64_t bitOffset,
                                 unsigned width, mlir::Value value,
                                 mlir::Value unknown,
                                 bool preserveCurrentUnknown = false);

/// Branch from the builder's block to `continuation`, recording a four-state
/// NBA handoff when the captured, destination-masked unknown bits are nonzero.
/// The caller splits the block with its own rewriter; return at the start of
/// the continuation so subsequent staging uses the same captured operands.
void emitGeneratedNBAUnknownHandoff(mlir::OpBuilder &builder,
                                    mlir::Location location, uint32_t root,
                                    mlir::Value unknown,
                                    mlir::Block *continuation);

/// Before an NBA write merges into a generated accumulator word, record the
/// staged bits it overwrites with a different value: OR
/// `write_mask & mask & ((value ^ newValue) | (unknown ^ newUnknown))` into
/// `transient`. `newValue` and `newUnknown` are already positioned and masked.
/// Two consecutive writes to a bit differ exactly when some update changed it
/// even though the barrier's final value may equal the old one.
/// `staged`, when given, replaces `write_mask & mask` as the set of bits this
/// barrier already staged; compact stages derive it from the root's dirty bit.
void emitGeneratedNBATransient(mlir::OpBuilder &builder,
                               mlir::Location location, mlir::Value accumulator,
                               uint64_t word, mlir::Value mask,
                               mlir::Value newValue, mlir::Value newUnknown,
                               mlir::Value staged = {});

using NativeNBAHoldConditions =
    llvm::DenseMap<mlir::Operation *, std::pair<mlir::Value, bool>>;
NativeNBAHoldConditions collectNativeNBAHoldConditions(mlir::ModuleOp module);
void populateNBAToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    uint64_t stateBitCount, const NativeStaticNBAPlan *staticPlan,
    const NativeStateLayout *stateLayout, bool staticSitesEnabled,
    bool guardedClaims, bool evalCeiling,
    const llvm::DenseSet<mlir::Operation *> &completePackedSliceNBAs,
    const NativeNBAHoldConditions &holdConditions,
    bool directStateEnabled = true);
mlir::FailureOr<NativeStaticNBAPlan> buildNativeStaticNBAPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    mlir::ArrayRef<schedule::ComputeNBACommitAttr> orderedCommits,
    bool enabled);
mlir::LogicalResult
materializeGeneratedNBAAccumulators(mlir::ModuleOp module,
                                    const NativeStaticNBAPlan &plan);
mlir::LogicalResult markCleanStaticNBAsInGuardedBodies(
    mlir::ModuleOp module, bool enabled,
    const llvm::DenseMap<uint64_t, uint32_t> &staticNBASiteRoots,
    mlir::ArrayRef<talos_rt_static_nba_root> staticNBARoots,
    const NativeStateLayout &stateLayout);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NBA_LOWERING_H
