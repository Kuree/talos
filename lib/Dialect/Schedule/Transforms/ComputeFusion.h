//===- ComputeFusion.h - Static process-body fusion helpers -----*- C++ -*-===//

#ifndef TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_COMPUTEFUSION_H
#define TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_COMPUTEFUSION_H

#include "mlir/IR/SymbolTable.h"
#include "talos/Analysis/ActivationRegionAnalysis.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include <memory>
#include <utility>

namespace talos {

class CombinationalFusionAnalysis;

/// Frozen complete activation graph, including ineligible executors. Records
/// accepted contractions by symbol identity, never by an erased operation.
/// Adding a later contraction must also be convex through earlier ones.
class ConvexActivationGraph {
public:
  ConvexActivationGraph(sim::SimDesignOp design,
                        schedule::ComputeGraphAttr graph,
                        const CombinationalFusionAnalysis *analysis = nullptr);
  bool isConvex(llvm::ArrayRef<mlir::StringAttr> members,
                llvm::SmallVectorImpl<mlir::StringAttr> *path = nullptr) const;
  void contract(llvm::ArrayRef<mlir::StringAttr> members);
  llvm::SmallVector<llvm::SmallVector<mlir::StringAttr>>
  getSections(llvm::ArrayRef<mlir::StringAttr> members,
              llvm::ArrayRef<unsigned> activityDomains = {}) const;

private:
  llvm::DenseMap<mlir::StringAttr, unsigned> indices;
  llvm::SmallVector<llvm::SmallVector<unsigned>> successors;
  llvm::SmallVector<unsigned> parents;
  llvm::SmallVector<mlir::StringAttr> ownerNames;
  unsigned leader(unsigned node) const;
};

/// A finite combinational activation with complete, exclusive outputs. Live-in
/// reads are watched; structured activations may also read their own definite
/// assignments. The explicit reordering/observer contracts additionally permit
/// path-proven idempotent state. Repeated publications need the separate
/// observer certificate.
/// This is deliberately not an always_latch or arbitrary always certificate.
struct CombinationalFusionBody {
  mlir::Block *activation;
  mlir::Operation *suspend;
  mlir::SmallVector<mlir::Block *> blocks;
  mlir::SmallVector<mlir::Value> outputs;
  const analysis::ActivationRegionAnalysis *structured = nullptr;
};

struct CombinationalFusionFailure {
  enum class Reason {
    None,
    UnsupportedOwner,
    Activation,
    IncompleteWrites,
    SensitivityRegion,
    ImpreciseSensitivity,
    UnwatchedLiveIn,
    IncomingOutputState,
    MissingWriterInventory,
    NonExclusiveWriter,
    ActivationEntry,
    UnsupportedObservations,
    MissingActivationProof,
    ToggleCoverage,
    UnknownWatchedResource,
    UnresolvedWatchedStorage,
    OutsideWatch,
    ObservableState,
    OutsideObserver,
  };
  Reason reason = Reason::None;
  analysis::ActivationRegionAnalysis::FailureReason activation =
      analysis::ActivationRegionAnalysis::FailureReason::None;
  uint64_t storage = 0;
  mlir::StringAttr owner{};
  /// The operation an activation proof could not summarize, if known.
  std::optional<mlir::OperationName> unsupported{};
  /// Format only when emitting a diagnostic; decisions use the enum above.
  std::string getMessage() const;
};

/// Design-wide facts canInterleave needs: toggle- and VPI-observable roots,
/// watch resolvability and the change watchers per root. Built once; the
/// planner asks per owner for thousands of growth candidates. Declared outside
/// the analysis so its default member initializers are complete where the
/// analysis's std::optional member checks default constructibility (MSVC STL).
struct CombinationalFusionInterleaveIndex {
  llvm::DenseSet<uint64_t> toggleRoots;
  /// Roots a VPI application may name and watch (declared observability other
  /// than Invisible) when the graph admits VPI reads.
  llvm::DenseSet<uint64_t> observableRoots;
  bool unknownWatch = false;
  bool unresolvedWatch = false;
  llvm::DenseMap<
      uint64_t,
      llvm::SmallVector<std::pair<mlir::StringAttr,
                                  analysis::ActivationMemoryAnalysis::Range>>>
      watchers;
};

/// Immutable, revision-local writer inventory for local ranked kernels.
class CombinationalFusionAnalysis {
public:
  /// Retained-state observers need source-event convexity and whole-activation
  /// ordering. An unchanged-input proof alone cannot move their inputs across
  /// an NBA or Inactive boundary (IEEE 1800-2023 4.4, 10.4.2).
  enum class ObservationContext { RegionBoundary, ConvexActivation };
  /// With `assumeArmed`, the analysis describes the design once every armed
  /// `always @(list)` block has seen its first event (ArmEventCombinational):
  /// each armed block runs its body on every activation, and each arming copy
  /// has ended, so it observes nothing (IEEE 1800-2023 9.4.2).
  /// `symbols`, if given, indexes the design's symbols, and the client keeps
  /// it in step with the design while this analysis is used: it only spares
  /// the scans of the design that callee lookups otherwise take.
  CombinationalFusionAnalysis(
      sim::SimDesignOp design,
      const analysis::HandleDataflowAnalysis &provenance,
      const mlir::SymbolTable *symbols,
      analysis::ActivationMemoryAnalysis::DependencyMode mode =
          analysis::ActivationMemoryAnalysis::DependencyMode::Accesses,
      ObservationContext observations = ObservationContext::RegionBoundary,
      bool schedulingReadOnlyActivations = false, bool assumeArmed = false);
  std::optional<CombinationalFusionBody>
  analyze(sim::SimFuncOp function,
          const analysis::HandleDataflowAnalysis &provenance,
          bool interleaved = false,
          CombinationalFusionFailure *failureReason = nullptr,
          bool finalValuesOnly = false) const;
  /// Admit overwritten incoming state or a path-proven idempotent transition,
  /// including implicit packed-cell holds, only with the full 4.3 observer
  /// proof. Retained state additionally requires ConvexActivation: source
  /// event convexity, an indivisible source activation in publication slicing,
  /// and the always_comb startup phase with its original conditional stores.
  std::optional<CombinationalFusionBody> analyzeForReordering(
      sim::SimFuncOp function,
      const analysis::HandleDataflowAnalysis &provenance,
      CombinationalFusionFailure *failureReason = nullptr) const;
  /// Internal transitions can be hidden from the union wait only after all
  /// external watches and toggle observers of repeated writes are excluded.
  bool canInterleave(llvm::ArrayRef<sim::SimFuncOp> functions,
                     CombinationalFusionFailure *failureReason = nullptr) const;
  /// IEEE 1800-2023 4.3: executing the activations once in data-dependence
  /// order, without each process's statement order, has the user-visible
  /// effect of a reference execution when nothing outside the cohort can
  /// observe any of their writes in transition. Requires VPI off, invisible
  /// storage/nets without toggle coverage, and a closed transitive cone of
  /// transparent combinational observers for every written range.
  bool canReorder(llvm::ArrayRef<sim::SimFuncOp> functions,
                  CombinationalFusionFailure *failureReason = nullptr) const;
  /// Storage roots whose intermediate values no user-visible observer can
  /// see: invisible state whose every waiting process is a side-effect-free
  /// combinational activation writing only such roots. RegionBoundary requires
  /// complete writes and final-output independence. ConvexActivation can use
  /// path-proven idempotent retained state under the source-event and ordering
  /// obligations above; this is not a cross-region certificate. Greatest
  /// fixpoint, computed on first use for this context. Net roots carry the
  /// activation-memory net tag.
  const llvm::DenseSet<uint64_t> &getGlitchInsensitiveStorage() const;
  /// The same greatest fixpoint, also crossing held-state observers
  /// (isHeldStateObserver). A root in this set but not in
  /// getGlitchInsensitiveStorage() is observed in transition only by such
  /// observers; a client must prove for each of them that nothing it can see
  /// distinguishes the transition from a legal schedule.
  const llvm::DenseSet<uint64_t> &getHeldStateInsensitiveStorage() const;
  /// Whether `function` passes analyze()'s final-value observer checks once
  /// state it holds between activations is allowed: an incomplete update,
  /// which leaves a variable's value (6.5), as a `case` with no matching item
  /// does (12.5), or a read of its own output. It is still a change-triggered
  /// Active activation of an interleavable kind (always_comb, a continuous or
  /// port copy, or an armed `always @(list)`; not yet always_latch, 9.2.2.3)
  /// with precise watches, exclusive writes and no other effect, but may read
  /// inputs it does not watch; clients must treat every read as an input.
  /// Every transparent observer passes too.
  bool isHeldStateObserver(sim::SimFuncOp function) const;
  /// Builds the activation of every process analyze() can interleave, one
  /// worker per process, so that a serial visit afterwards finds each built.
  /// A no-op off the main thread.
  void prepareActivations() const;
  analysis::ActivationPreparationOptions preparation() const {
    analysis::ActivationPreparationOptions options;
    options.assumeArmed = assumeArmed;
    return options;
  }
  const analysis::ActivationMemoryAnalysis *
  getCompleteFootprint(sim::SimFuncOp function) const;
  using RepeatableInputs =
      llvm::DenseMap<mlir::StringAttr,
                     analysis::ActivationMemoryAnalysis::Ranges>;
  /// Strict source-activation certificates, including unique initialization,
  /// complete exclusive writes and absence of intermediate publications.
  const RepeatableInputs &
  getRepeatableInputs(bool explainRejections = false) const;
  /// Effective change-event lanes for a certified repeatable activation.
  /// Nullopt preserves an unresolved source watch; an empty set is dead.
  std::optional<analysis::Ranges>
  getSchedulingWatchRanges(mlir::StringAttr owner,
                           schedule::ComputeEffectAttr watch) const;
  /// A sensitivity edge carries the whole watch, so test its producer's
  /// actual writes too. Unknown provenance always retains the source edge.
  bool isLiveSensitivityEdge(schedule::ComputeEdgeAttr edge) const;
  /// Whether `owner` is the only writer of every bit of `range`: no other
  /// function writes, schedules an NBA to or drives an overlapping bit, and
  /// no write to its root has an unresolved range.
  bool isExclusiveWriter(
      mlir::StringAttr owner,
      const analysis::ActivationMemoryAnalysis::Range &range) const;
  /// The opaque observer that keeps `root` out of the glitch-insensitive
  /// storage, when one was recorded; diagnostics only.
  mlir::StringAttr getGlitchObserver(uint64_t root) const {
    return glitchObservers.lookup(root);
  }

private:
  std::optional<CombinationalFusionBody>
  analyzeImpl(sim::SimFuncOp function,
              const analysis::HandleDataflowAnalysis &provenance,
              bool interleaved, CombinationalFusionFailure *failureReason,
              bool finalValuesOnly, bool retainedState) const;
  bool computeLiveSensitivityEdge(schedule::ComputeGraphAttr graph,
                                  schedule::ComputeEdgeAttr edge) const;
  llvm::DenseSet<uint64_t> computeGlitchInsensitiveStorage(
      bool admitHeldState,
      llvm::DenseMap<uint64_t, mlir::StringAttr> *observers) const;
  bool unsupported = false;
  ObservationContext observationContext;
  sim::SimDesignOp design;
  const analysis::HandleDataflowAnalysis *provenance = nullptr;
  const mlir::SymbolTable *symbols = nullptr;
  mutable std::optional<llvm::DenseSet<uint64_t>> glitchInsensitive;
  mutable std::optional<llvm::DenseSet<uint64_t>> heldStateInsensitive;
  using InterleaveIndex = CombinationalFusionInterleaveIndex;
  mutable std::optional<InterleaveIndex> interleaveIndex;
  mutable std::optional<RepeatableInputs> repeatableInputs;
  /// isLiveSensitivityEdge verdicts by (graph, edge). A verdict reads only
  /// that graph, the edge and the repeatable inputs, which are derived from
  /// the IR once, on first use, and never recomputed.
  mutable llvm::DenseMap<std::pair<mlir::Attribute, mlir::Attribute>, bool>
      liveSensitivityEdges;
  const InterleaveIndex &getInterleaveIndex() const;
  /// For a sensitive root: the observer outside the closure that exposes it.
  mutable llvm::DenseMap<uint64_t, mlir::StringAttr> glitchObservers;
  analysis::ActivationMemoryAnalysis::DependencyMode dependencyMode;
  bool assumeArmed = false;
  mutable llvm::DenseMap<mlir::Operation *,
                         std::unique_ptr<analysis::ActivationRegionAnalysis>>
      activations;
  using Writer = std::pair<mlir::StringAttr, schedule::ComputeEffectAttr>;
  llvm::DenseMap<uint64_t, mlir::SmallVector<Writer>> storageWriters;
  llvm::DenseSet<mlir::StringAttr> nonNativeOwners;
};

/// Return true when a process body can be merged without combining
/// actor-local state or admitting behavior outside the static digital subset.
/// `symbols`, if given, indexes the symbols of the function's design and is
/// in step with it; callees not in it are looked up in the design.
bool isComputeBodyFusionEligible(
    sim::SimFuncOp function,
    const analysis::HandleDataflowAnalysis &provenance,
    bool bindsSourceRandom = false, const mlir::SymbolTable *symbols = nullptr);

/// Operations whose effect depends on the currently bound process RNG.
bool usesSourceRandom(mlir::Operation *op);

/// Primitive-only union kernels additionally admit the UDP driver-state read
/// and inertial publication operations that their materializer preserves.
/// General and eval body fusion deliberately retain the narrower contract.
bool isPrimitiveComputeBodyFusionEligible(
    sim::SimFuncOp function,
    const analysis::HandleDataflowAnalysis &provenance,
    const mlir::SymbolTable *symbols = nullptr);

/// Return true when a stateless two-block continuous process can be re-run
/// inside a union-wait kernel on an unrelated wake without changing its
/// published value or producing repeatable side effects (IEEE 1800-2023 4.3,
/// 4.9.1, 10.3.2): no clock/time/output/assertion/coverage/call effects and
/// every state read is covered by the process's own change waits (with a
/// ChangeToBits watch only covering reads used exclusively after two-state
/// conversion).
bool isRepeatableStraightLineContinuous(
    sim::SimFuncOp function, const analysis::HandleDataflowAnalysis &provenance,
    bool primitiveDriverOps = false);

/// Storage descriptors classified by who can observe their intermediate
/// nonblocking updates in one NBA region. IEEE 1800-2023 4.6(b) requires NBAs
/// to be performed in execution order, and 9.4.2 detects an event on each
/// update. Talos performs every scheduled NBA of a region before the
/// evaluations they trigger, an order 4.5 permits (the Active region is
/// processed in any order) and 10.4.2 requires for the blocking assignments
/// they create. Under that order a root may merge freely when its only
/// watchers are processes whose extra activation is unobservable: woken with
/// unchanged inputs, each assigns only values it already holds (no update
/// event, 4.3), or assigns some bits twice where every process sensitive to
/// those bits is such a process in turn.
struct NBATransientObservers {
  /// Seen by an edge, level or expression wait, VPI or toggle coverage.
  llvm::DenseSet<uint64_t> observable;
  /// Seen only by waits for any change of whole references. A merged commit
  /// is exact for these when it also reports rewritten bits.
  llvm::DenseSet<uint64_t> changeWatched;
  /// Seen only by change waits, including a two-state converted view. Their own
  /// updates stay unmerged, but cross-root commit order is unobservable.
  llvm::DenseSet<uint64_t> perRootOrdered;
  /// Watched, but only by processes whose extra activation is unobservable, or
  /// for a change of a root that gets at most one update in a time slot.
  llvm::DenseSet<uint64_t> mergeExempt;
  /// Net value-sequence observers seed the influence cone through drives and
  /// aliases. Plain change consumers are covered by exact pending activations.
  llvm::DenseSet<uint64_t> netObservable;
  /// Immediate source-process writers, excluding declaration initialization.
  /// Absence is incomplete, rather than an empty writer set.
  std::optional<llvm::DenseSet<uint64_t>> immediateWriters;
  analysis::Ranges holdRanges;
};

void recordNBAWriterFacts(sim::SimDesignOp design,
                          const NBATransientObservers &facts);

/// Freeze source writers for equal-value NBA suppression in read-only VPI.
void recordReadOnlyNBAWriters(sim::SimDesignOp design);

/// Classify the design's storage, or std::nullopt when its observers cannot
/// be inventoried.
std::optional<NBATransientObservers>
computeNBATransientObservers(sim::SimDesignOp design, bool guardedVPI = false);

/// Return continuation targets that can coexist in the Active ready set when
/// the given sensitivity awakens. A constant-delay continuation is excluded
/// only when graph activation edges prove it is the unique producer currently
/// publishing the sensitivity; independent deadlines remain barriers.
mlir::SmallVector<uint32_t>
getComputeFusionReadyTargets(schedule::ComputeGraphAttr graph,
                             schedule::ComputeEffectAttr sensitivity);

} // namespace talos

#endif // TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_COMPUTEFUSION_H
