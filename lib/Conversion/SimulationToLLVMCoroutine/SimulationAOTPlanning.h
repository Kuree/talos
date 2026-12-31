//===- SimulationAOTPlanning.h - Native AOT plan support -------*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_AOT_PLANNING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_AOT_PLANNING_H

#include "SimulationNBALowering.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"

#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <memory>
#include <optional>
#include <string>
#include <tuple>

namespace talos::detail {
struct NativeRankTrial;
}
namespace talos::analysis {
struct NativeEvalLayout;
}

namespace mlir {
class AnalysisManager;
class Pass;
class SymbolTable;
} // namespace mlir

namespace mlir::LLVM {
class LLVMFuncOp;
}

namespace llvm {
class DataLayout;
}

namespace talos::detail {

struct NativeStateLayout;
struct NativeRankedEvalNode;

/// The plan's watched_ranges.
inline constexpr llvm::StringLiteral watchedRangesName =
    "__talos_aot_watched_ranges_v1";

/// The plan's unreported_writes.
inline constexpr llvm::StringLiteral unreportedWritesName =
    "__talos_aot_unreported_writes_v1";

struct NativeStaticFanoutPlan {
  llvm::SmallVector<talos_rt_static_fanout_entry> entries;
  llvm::DenseMap<std::pair<uint32_t, uint32_t>, llvm::SmallVector<uint32_t>>
      fragments;
  llvm::DenseSet<uint32_t> runtimeTransitionStates;
  // Publication needs the whole root. Calendar selection also needs the
  // state-local ranges of subscriptions with no static fanout row.
  struct Watch {
    uint64_t low, width;
    // The event for which a process waits. None (TALOS_RT_WAIT_EDGE_NONE) if
    // the runtime only reads the range when another event happens.
    uint32_t event;
    bool isEdge() const {
      return !talos_rt_is_change_wait(event) &&
             event != TALOS_RT_WAIT_EDGE_NONE;
    }
  };
  llvm::DenseMap<uint32_t, llvm::SmallVector<Watch, 1>> runtimeWatches;
  // A computed delay on a runtime frame can put deadlines between edges
  // or resume in Inactive (IEEE 1800-2023 4.4.2.3, 9.4.1).
  bool computedFrameDelay = false;
  // The clock loop is exclusive, but the runtime has to run whole edges again
  // and again: a process that follows a clock needs it, a deadline recurs and
  // can fall on an edge, or a process follows the triggered state of an event.
  bool runtimeAtEdges = false;
  // Members of runtimeTransitionStates whose only runtime observers are
  // static fanout entries left without a generated owner.
  llvm::DenseSet<uint32_t> runtimeRoutedTransitionStates;
  // Members of runtimeTransitionStates that are the clock of a clocking event
  // which the runtime tracks, each with the place of one such event.
  llvm::MapVector<uint32_t, mlir::Location> clockingEventStates;
  // The bit that changes as each time step begins (time_step.notify).
  std::optional<uint32_t> timeStepState;
  // The table of the same name in the installed plan.
  llvm::SmallVector<talos_rt_watched_range> watchedRanges;
  bool exact = false;
};

struct NativePromotionRange {
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
};
struct NativeRoutePromotion {
  llvm::SmallVector<NativePromotionRange> ranges;
  std::string selector;
};
/// Compact equivalent of the route proof scanner. Pending bits are consumed
/// once per word; only exact masked unknown-plane ranges certify a selector.
/// Each pending route is checked by the masked-word scanner the kernel and
/// group proofs use, starting at the route's negative hint.
mlir::LogicalResult materializeNativeRoutePromotionScan(
    mlir::ModuleOp module, mlir::LLVM::LLVMFuncOp scanner, uint64_t stateBits,
    mlir::ArrayRef<NativeRoutePromotion> routes, llvm::StringRef dirtyName);

inline constexpr llvm::StringLiteral kernelPromotionReadyName =
    "__talos_eval_kernel_promotion_ready_v1";
inline constexpr llvm::StringLiteral clockedKernelReadyName =
    "__talos_eval_clocked_kernel_ready_v1";
inline constexpr llvm::StringLiteral groupPromotionReadyName =
    "__talos_eval_group_promotion_ready_v1";
inline constexpr llvm::StringLiteral groupPromotionLatchName =
    "__talos_eval_group_promotion_latched_v1";

/// The one model-wide eval ready set. Every clock kernel publishes its owners
/// into this bitset, so a fragment reached through several kernels still
/// occupies a single ready bit and executes once per step.
inline constexpr llvm::StringLiteral evalModelIngressName =
    "__talos_aot_model_ingress_v1";

mlir::LogicalResult materializeNativeKernelPromotionReadiness(
    mlir::ModuleOp module, uint64_t stateBits,
    mlir::ArrayRef<llvm::SmallVector<NativePromotionRange>> ranges,
    mlir::ArrayRef<std::string> twoStateExecutors,
    mlir::ArrayRef<talos_rt_native_merged_fragment> fragments,
    mlir::ArrayRef<NativeRankedEvalNode> nodes);

std::string conditionalKernelReadyName(uint64_t owner);

/// Consume the typed group-domain inventory on its private latch array. The
/// same materializer runs at the ranked-plan boundary and as a standalone
/// lowering phase. It creates no scheduler owners or pending bits.
mlir::LogicalResult
materializeNativeGroupPromotionReadiness(mlir::ModuleOp module);
mlir::LogicalResult verifyNativeGroupProofDomains(mlir::ModuleOp module);

/// A private AOT-only implementation of one stable actor continuation.  The
/// wrapper executes the activation body without resuming the coroutine; the
/// original actor and continuation remain the fallback identity.
struct NativeDirectFragment {
  uint32_t actorSlot;
  uint32_t continuation;
  std::string body;
  std::string wrapper;
  std::string twoStateWrapper;
  std::string twoStateBody;
  /// Stable physical source continuations merged into this executor. These
  /// typed identities are resolved to current-graph fragment IDs before
  /// ownership planning; the raw source graph ordinals are never retained.
  llvm::SmallVector<std::pair<uint32_t, uint32_t>, 0> sourceOwners;
  /// Stable source code-unit identities retained when body fusion erased the
  /// original coroutine actor. These connect an outlined module executor to
  /// the current fused actor without relying on continuation or graph IDs.
  llvm::SmallVector<uint64_t, 0> sourceCodeUnits;
  /// Complete physical compute-graph coverage represented by this body.  The
  /// IDs all come from the current graph generation; pre-fusion ordinals must
  /// never be mixed into this set.
  llvm::SmallVector<uint32_t, 0> fragmentIDs;
  llvm::SmallVector<NativePromotionRange, 0> promotionRanges;
  uint32_t fusionGroup = UINT32_MAX;
  bool instanceCoordinator = false;
  bool initialActivation = false;
  bool tier2Convergence = false;
  bool runtimeCheckpoint = false;
  /// The coordinator runs this body after ordinary Active work. A clocked
  /// kernel still belongs to Active and precedes #0 (IEEE 1800-2023 4.5).
  bool deferred = false;
  bool clockedKernel = false;
  // Exact source clock kernel consisting only of reads and NBA captures.
  bool readClockCaptureOnly = false;
  /// A body of an actor with Active handoffs (schedule EvalHandoffBodies):
  /// its activation suspends inside the body, so it is no closed activation.
  bool handoffActor = false;
  /// A handoff continuation of that actor: its owner has no fanout entry and
  /// becomes ready only when the actor's earlier body hands off to it.
  bool handoffContinuation = false;
  /// The actor slots of the handoffs' peers (ActivePreemptionAfter/Runs).
  llvm::SmallVector<uint32_t, 0> handoffPeerSlots;
};

enum class NativeEvalFanoutOwnerKind : uint8_t {
  Runtime,
  Direct,
  PeriodicAlias,
};

/// Exact ownership of each entry in a NativeStaticFanoutPlan.  This is built
/// once while the source compute graph and fusion certificates are still
/// available.  LLVM materialization must consume this mapping rather than
/// attempting to recover owner identity from transformed continuation IDs.
struct NativeEvalFanoutOwner {
  NativeEvalFanoutOwnerKind kind = NativeEvalFanoutOwnerKind::Runtime;
  uint32_t directFragment = UINT32_MAX;
};

struct NativeEvalOwnershipPlan {
  /// Owner used by ordinary state transitions and external disturbance.
  llvm::SmallVector<NativeEvalFanoutOwner> fanoutOwners;
  /// Owner used only when a periodic clock/alias directly activates the
  /// corresponding fanout entry.  This remains separate because the static
  /// fanout table does not encode the origin of a state transition.
  llvm::SmallVector<NativeEvalFanoutOwner> periodicFanoutOwners;
};

struct NativeEvalClockKernel {
  uint32_t staticState = 0;
  uint32_t edge = 0;
  uint64_t lowBit = 0;
  uint64_t bitWidth = 0;
  std::string activeName{};

  auto key() const { return std::tuple{staticState, lowBit, bitWidth, edge}; }
};

/// An eval owner and its possible immediate dependencies. Groupable owners
/// have pure, zero-time bodies; boundaries retain their original executors.
/// Selector-dependent edges remain present. Backward publications survive a
/// ranked sweep and request another group activation; a potential SCC does
/// not by itself downgrade all of its computations.
struct NativeRankedEvalNode {
  uint32_t owner = 0;
  std::string body;
  std::string twoStateBody;
  // This is a computation-order graph, not a replacement sensitivity list.
  // IEEE 1800-2023 9.2.2.2.1 still requires static-prefix sensitivities even
  // when a configuration proof later cuts an inactive value dependency.
  llvm::SmallVector<uint32_t> successors;
  uint32_t island = 0;
  uint32_t component = 0;
  uint32_t activityDomain = 0;
  llvm::SmallVector<uint32_t, 0> successorComponents;
  llvm::SmallVector<uint32_t, 0> feedbackSuccessors;
  bool cyclic = false;
  // A certified edge-triggered activation. Its ready bit remains
  // authoritative; it must never become a speculative dataflow body.
  bool clocked = false;
  // The body is code of a fused clocked kernel (schedule.eval.role).
  bool clockedKernel = false;
  // Non-groupable owners still constrain the whole-program order. Emission
  // ends a segment here and leaves execution to the original dispatcher.
  bool boundary = false;
  /// A source proof permits redundant evaluation after initialization when
  /// no watched input changed. Only the closed two-state dataflow consumes it.
  bool repeatable = false;
  // Between convergence iterations this owner can wake only later generated
  // owners. Every feedback edge retains its endpoints and their polling.
  bool forwardPublications = false;
  // Revision-verified, activation-local proof for this exact body. These
  // records do not describe persistent knownness of any owner/group.
  mlir::FlatSymbolRefAttr conditionalPromotionProbe;
  mlir::DenseI64ArrayAttr conditionalPromotionRanges;
  mlir::DenseI64ArrayAttr conditionalPromotionCoverage;
};

/// The owners among `nodes` that are fused clocked kernels.
llvm::DenseSet<uint32_t>
collectClockedKernelOwners(llvm::ArrayRef<NativeRankedEvalNode> nodes);
/// Defines the retry state of each fused clocked kernel among `nodes` and the
/// query they share. Runs once, before any owner selects its value domain.
void materializeClockedKernelReadiness(
    mlir::ModuleOp module, llvm::ArrayRef<NativeRankedEvalNode> nodes);
/// Whether an owner's two-state body may run. Every entry path of an owner
/// selects its body through this query.
mlir::Value emitOwnerKernelReady(mlir::OpBuilder &builder, mlir::Location loc,
                                 uint64_t owner, bool clockedKernel,
                                 const mlir::SymbolTable &symbols);

/// Immutable code-size chunks, computed after native body rewriting using the
/// existing ranked cost/order policy. A proof domain belongs to this exact
/// chunk, independently of both owner numbering and later dataflow acceptance.
struct NativeRankedGroupChunk {
  llvm::SmallVector<NativeRankedEvalNode> members;
  schedule::GroupProofDependencyAttr proof;
  bool endsSegment = false;
  // The last child of an original rank group records how many children share
  // that group's dispatch entry. Each child has its own value-domain proof.
  unsigned proofRegionCount = 0;
};
struct NativeRankedGroupPlan {
  llvm::BitVector speculativeOwners;
  llvm::SmallVector<NativeRankedGroupChunk> chunks;
  llvm::SmallVector<schedule::GroupProofDependencyAttr> domains;
};

/// Activation-boundary inputs proved on the source revision before native
/// lowering. The preserved pipeline analysis owns this immutable snapshot;
/// graph identity ties it to the same actor/effect inventory at resolution.
struct NativeActivationInputs {
  schedule::ComputeGraphAttr sourceGraph;
  llvm::DenseSet<mlir::StringAttr> repeatable;
  /// These owners have an ordering footprint while their original executor
  /// still owns every activation, side effect and source sensitivity.
  llvm::DenseSet<mlir::StringAttr> orderingOnly;
  llvm::DenseMap<mlir::StringAttr, analysis::ActivationMemoryAnalysis::Ranges>
      liveIns;
  llvm::DenseMap<mlir::StringAttr, analysis::ActivationMemoryAnalysis::Ranges>
      mayWrites;
  /// All instantiated NBA writers, captured before packing. Unknown effects
  /// invalidate the inventory; an empty map alone is never a certificate.
  bool completeNBAWriters = false;
  llvm::DenseMap<uint64_t, llvm::SmallVector<uint32_t>> nbaWriters;
};
NativeActivationInputs collectNativeActivationInputs(sim::SimDesignOp design,
                                                     bool explain);

/// Source-certified local pending state for a common-loop eval transaction.
/// Current state remains independently materialized at runtime cuts. These
/// roots have no observable value sequence and every NBA writer enters the
/// generated continuation. This is stronger than private commit batching.
struct NativeEvalTransactionRoot {
  uint64_t descriptor = 0;
  uint32_t root = 0;
  uint32_t staticState = 0;
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
  uint64_t writeMask = 0;
  uint32_t region = UINT32_MAX;
  bool trackTransients = false;
  llvm::SmallVector<uint32_t> writerFragments;
  llvm::SmallVector<uint32_t> owners;
  llvm::SmallVector<uint64_t> sites;
  /// Every site is in a clocked kernel's cold body, which runs only before
  /// the startup guard opens (schedule.pre_arming_nba).
  bool preArming = false;
};
struct NativeEvalTransactionPlan {
  schedule::ComputeGraphAttr sourceGraph;
  llvm::SmallVector<NativeEvalTransactionRoot> roots;
  // The same source ownership proof also covers wide roots. Their actual
  // fixed-slot protocol is certified separately during capture lowering.
  llvm::SmallVector<uint32_t> publicationRoots;
};

// Tables the runtime reads from a native AOT schedule, which the native
// write-footprint check (NativeWriteFootprints.cpp) reads too.
inline constexpr llvm::StringLiteral aotSchedulePlanName =
    "__talos_aot_schedule_plan_v1";
inline constexpr llvm::StringLiteral aotNBARootsName =
    "__talos_aot_nba_roots_v1";
inline constexpr llvm::StringLiteral aotStaticActorRootsName =
    "__talos_aot_static_actor_roots_v1";
// The static-root registration table of designs registered in a loop.
inline constexpr llvm::StringLiteral staticStateBoundsName =
    "__talos_static_state_bounds_v1";

/// Fails when a generated owner with a complete footprint in the static
/// actor-root table stores state-plane bytes of a root it does not declare
/// written (NativeWriteFootprints.cpp). Runs while plane accesses are typed.
/// For an image with store marks, checks every writer and optionally emits
/// its marks at that same access, immediately before lowering to LLVM.
mlir::LogicalResult verifyNativeWriteFootprints(mlir::ModuleOp module,
                                                bool emitMarks = false);

// The NBA barriers and their two-state variants. A caller names the variant
// it needs; the variants are declared at their first call and defined from
// their four-state source once every access of the source exists. Canonical
// two-state variants zero the staged unknown data; fast ones also drop
// canonical unknown-plane traffic outside per-site latch destinations and
// run only in the NBA region.
inline constexpr llvm::StringLiteral staticNBACommitName =
    "__talos_aot_static_nba_commit_v1";
inline constexpr llvm::StringLiteral staticNBACommitTwoStateName =
    "__talos_aot_static_nba_commit_two_state_v1";
inline constexpr llvm::StringLiteral staticNBACommitFastName =
    "__talos_aot_static_nba_commit_two_state_fast_v1";
// The four-state barrier with a VPI value-change capture between ordered
// assignments, including those spanning several chunks. The coordinator
// selects it on TALOS_RT_RUNTIME_WORK_PUBLISH at the NBA cut. It sets a flag
// that the four-state barrier and the queue drain test at each boundary.
inline constexpr llvm::StringLiteral staticNBACommitPublishingName =
    "__talos_aot_static_nba_commit_publishing_v1";
// The drain of the ordered queue, which the barrier shares with its canonical
// two-state variant.
inline constexpr llvm::StringLiteral orderedNBADrainName =
    "__talos_aot_ordered_nba_drain_v1";
inline constexpr llvm::StringLiteral staticNBAPublicationName =
    "__talos_eval_static_nba_publication_v1";
inline constexpr llvm::StringLiteral staticNBAPublicationTwoStateName =
    "__talos_eval_static_nba_publication_two_state_v1";
inline constexpr llvm::StringLiteral staticNBAPublicationFastName =
    "__talos_eval_static_nba_publication_two_state_fast_v1";
inline constexpr llvm::StringLiteral staticNBAPublicationGuardName =
    "__talos_eval_static_nba_publication_guard_v1";

// A branch and its no-update successor, recorded while emitting a typed
// capture consumer. Never recover publication actions from LLVM store shapes.
struct NativeNBAPublicationAction {
  uint32_t root;
  mlir::Operation *branch;
  mlir::Block *next;
  bool scalar;
};
struct NativeNBAStaticPublicationPlan {
  llvm::SmallVector<uint64_t> scalarRoots;
  llvm::DenseSet<uint32_t> slotRoots;
  llvm::SmallVector<std::string> rejectedSlots;
  bool hasOrdered = false;
};

// Materialize a fixed action list and its read-only eligibility query before
// compacting the ordinary commit. The caller must pass the query before
// invoking a publication body; a rejected attempt preserves every capture.
void materializeNativeNBAStaticPublication(
    mlir::ModuleOp module, mlir::LLVM::LLVMFuncOp source,
    mlir::Block *publicationEntry,
    mlir::ArrayRef<NativeNBAPublicationAction> actions,
    const NativeNBAStaticPublicationPlan &plan);
mlir::LogicalResult
materializeNativeNBAStaticPublicationCalls(mlir::ModuleOp module);

/// Immutable result of eval scheduling analysis.  All identities are resolved
/// before LLVM CFG construction starts; emission must not infer ownership from
/// transformed symbols or recompute graph closure.
struct ResolvedNativeEvalPlan {
  NativeRankTrial *rankTrial = nullptr;
  /// The graph whose continuation IDs identify the exchange participants,
  /// also when no three-tier plan was requested.
  schedule::ComputeGraphAttr exchangeGraph;
  NativeEvalTransactionPlan transaction;
  llvm::SmallVector<talos_rt_static_fanout_entry> fanoutEntries;
  llvm::SmallVector<NativeEvalClockKernel> clockKernels;
  llvm::SmallVector<talos_rt_native_merged_fragment> mergedFragments;
  llvm::SmallVector<std::string> mergedExecutors;
  llvm::SmallVector<std::string> mergedTwoStateExecutors;
  llvm::SmallVector<llvm::SmallVector<NativePromotionRange>>
      mergedPromotionRanges;
  /// Periodic-only owner bit for each fanout entry, or UINT32_MAX when the
  /// generic owner is also the periodic owner.
  llvm::SmallVector<uint32_t> periodicOwnerBits;
  /// For each merged owner, exact Tier-2 owner bits consumed by execution of
  /// that complete Tier-1 coordinator.
  llvm::SmallVector<llvm::APInt> ownerSubsumptionMasks;
  llvm::SmallVector<NativeRankedEvalNode> rankedNodes;
  llvm::SmallVector<unsigned> periodicClosureRecords;
  llvm::SmallVector<unsigned> periodicEntryRecords;
  uint32_t nbaTaintWordCount = 0;
  llvm::SmallVector<llvm::SmallVector<uint64_t>> recordNBATaintMasks;
  llvm::BitVector nbaTaintedRecords;
  /// Deferred owners hold the highest ready bits, with clocked kernels
  /// below Inactive resumptions (IEEE 1800-2023 4.4.2.3).
  llvm::SmallVector<bool> deferredOwners;
  /// For each merged owner of an Active handoff's ranked selection, the
  /// lower-ranked owners of that selection; it waits while one is pending.
  /// Empty when no actor hands off.
  llvm::SmallVector<llvm::APInt> handoffPredecessorMasks;
};

/// Owners that can keep waking each other, with one or more among them whose
/// process has an exchange filter (schedule Field::ExchangeState).
struct NativeExchangeCycle {
  struct Range {
    uint64_t bitOffset = 0;
    uint64_t bitWidth = 0;
    bool fourState = false;
  };
  struct Filter {
    unsigned owner = 0;
    /// The state that the process waits for.
    llvm::SmallVector<Range> ranges;
  };
  llvm::SmallVector<unsigned> owners;
  llvm::SmallVector<Filter, 1> filters;
};

/// Immutable inputs shared by the generated coordinator variants.  Keeping
/// this separate from LLVM emission prevents each variant from rediscovering
/// ownership, promotion, or NBA-taint facts from symbol names.
struct NativeEvalCoordinatorPlan {
  mlir::ArrayRef<NativeEvalClockKernel> clockKernels;
  mlir::ArrayRef<talos_rt_native_merged_fragment> fragments;
  mlir::ArrayRef<std::string> fourStateExecutors;
  mlir::ArrayRef<std::string> twoStateExecutors;
  /// Owners whose two-state executor needs no known bit: it can always run, so
  /// no code selects the four-state executor. A body that reads and writes
  /// only two-state variables is one (IEEE 1800-2023 6.3.1, 6.11.2).
  const llvm::BitVector &alwaysKnownOwners;
  mlir::ArrayRef<llvm::APInt> ownerSubsumptionMasks;
  mlir::ArrayRef<NativeRankedEvalNode> rankedNodes;
  mlir::ArrayRef<llvm::SmallVector<uint64_t>> nbaTaintMasks;
  const llvm::BitVector &nbaTaintedOwners;
  uint32_t nbaTaintWordCount = 0;
  bool prioritySignalHandoff = false;
  /// Dynamic slots are staged independently of the fixed-root dirty bitmap;
  /// evalDynamicNBAPendingName summarizes their valid words.
  bool hasDynamicNBASlots = false;
  bool hasOrderedNBA = false;
  /// Shared bounded ranked sweeps, indexed by the original owner identity.
  mlir::ArrayRef<std::string> rankedGroupExecutors{};
  // Writable VPI alone needs scheduling/override guards. Knownness remains
  // independent. These exact source actor dependencies and clock ingress bits
  // retain the original fine activations when a whole owner is fractured.
  bool writableVPI = false;
  /// A VPI value-change watch (--vpi=read or full) or a wait of the runtime
  /// can begin mid-slot: the NBA cut can select the publishing barrier
  /// (staticNBACommitPublishingName).
  bool publishingNBACommit = false;
  /// That barrier also captures for VPI value-change watches.
  bool publishesToVPI = false;
  bool guardSubscriberActors = false;
  bool cacheReadOwnerGuard = false;
  mlir::ArrayRef<llvm::SmallVector<uint32_t>> ownerGuardInputs{};
  mlir::ArrayRef<llvm::APInt> ownerFineIngress{};
  /// Write-capable plans: the owner/root membership rows the runtime binds
  /// (talos_rt_native_owner_root, sorted by owner and root), and the target
  /// size of talos_rt_native_owner_revocation.
  mlir::ArrayRef<talos_rt_native_owner_root> ownerRoots{};
  uint32_t ownerRevocationSize = 0;
  /// Owners at or above this bit wait for ordinary Active work to drain.
  uint32_t firstDeferredBit = UINT32_MAX;
  /// See ResolvedNativeEvalPlan::handoffPredecessorMasks.
  mlir::ArrayRef<llvm::APInt> handoffPredecessorMasks{};
  mlir::ArrayRef<NativeExchangeCycle> exchangeCycles{};
};

struct NativeThreeTierKernelPlan {
  uint32_t id = 0;
  uint32_t owner = 0;
  uint32_t readyBit = 0;
  schedule::SchedulerTierKind tier = schedule::SchedulerTierKind::Tier3;
  schedule::ComputeScheduleKind schedule =
      schedule::ComputeScheduleKind::Acyclic;
  bool loweringReady = false;
  uint32_t memberCount = 0;
  llvm::SmallVector<uint32_t> memberIDs;
  bool twoStateEligible = false;
  llvm::SmallVector<NativePromotionRange> promotionRanges;
};

struct NativeThreeTierIngressPlan {
  uint32_t fragment = 0;
  uint32_t owner = 0;
  uint32_t readyBit = 0;
};

struct NativeThreeTierPlan {
  uint32_t ownerCount = 0;
  schedule::ComputeGraphAttr sourceGraph;
  llvm::SmallVector<NativeThreeTierKernelPlan> kernels;
  llvm::SmallVector<NativeThreeTierIngressPlan> ingress;
};

/// A structurally proven free-running clock.  The plan records physical state
/// identity rather than a source-level name, so aliases are detected and
/// multiple clocks can be ordered by their calendar deadlines.
using NativePeriodicClock = schedule::PeriodicClockAttr;

/// A proven one-bit, single-writer copy in a tree rooted in a periodic source.
/// The generated loop updates its target and seeds fanout directly, avoiding
/// a forwarding actor per edge. Driver planes are restored at runtime handoffs.
using NativePeriodicAlias = schedule::PeriodicAliasAttr;

analysis::ClockInferenceResult buildNativeClockInferencePlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const mlir::DenseMap<mlir::Operation *, uint32_t> &actorSlots,
    llvm::ArrayRef<NativePeriodicClock> clocks);

mlir::LogicalResult
specializeNativeAOTCaptures(mlir::ModuleOp module,
                            const analysis::NativeAOTAnalysis &eligibility);
/// Whether `effect` may change a storage or net root. An effect with no
/// descriptor target may change any of them.
bool writesNativeRoot(schedule::ComputeEffectAttr effect);
/// Whether one of `effects` may change a root that it does not name.
bool writesUnknownNativeRoot(mlir::ArrayAttr effects);
/// A WRITE row for the bits of root `state` that `effect` may change: the
/// whole root if their selection is not known. A null effect stands for a
/// write without a known range.
talos_rt_static_actor_root
makeActorWriteRow(uint32_t actorSlot, uint32_t state, uint32_t flags,
                  const NativeStateLayout &layout,
                  schedule::ComputeEffectAttr effect = {});
/// Sort `rows` as the runtime expects them, and join rows of one actor, root
/// and flags whose ranges overlap or touch.
void joinActorRootRows(llvm::SmallVectorImpl<talos_rt_static_actor_root> &rows);
mlir::FailureOr<llvm::SmallVector<talos_rt_static_actor_root>>
buildNativeStaticActorRootPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const llvm::DenseMap<mlir::Operation *, uint32_t> &actorSlots,
    const llvm::DenseSet<uint64_t> &checkpointOnlyActors,
    const analysis::SimulationVPIAnalysis &vpi,
    llvm::SmallVectorImpl<uint32_t> &unscopedActors);
mlir::FailureOr<NativeStaticFanoutPlan> buildNativeStaticFanoutPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const llvm::DenseMap<mlir::Operation *, uint32_t> &actorSlots,
    const llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Block *>>
        &bytecodeFragments,
    const llvm::DenseSet<mlir::Operation *> &runtimeOwnedFanoutActors,
    const llvm::DenseSet<mlir::Operation *> &runtimeCheckpointActors,
    const llvm::DenseSet<mlir::Operation *> &rankedActiveActors, bool enabled,
    bool certifiedStaticIsland, const NativeActivationInputs &activationInputs);
mlir::FailureOr<NativeThreeTierPlan>
buildNativeThreeTierPlan(mlir::ModuleOp module,
                         const NativeStateLayout &stateLayout);
/// True when the periodic clock plan forwards `entry` itself, so the generated
/// eval coordinator needs no executor for it.
bool isNativePeriodicAliasEntry(
    mlir::ArrayRef<NativePeriodicAlias> periodicAliases,
    const talos_rt_static_fanout_entry &entry);
mlir::FailureOr<NativeEvalOwnershipPlan> buildNativeEvalOwnershipPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const NativeStaticFanoutPlan &fanoutPlan,
    mlir::ArrayRef<NativeDirectFragment> directFragments,
    mlir::ArrayRef<NativePeriodicAlias> periodicAliases);
mlir::FailureOr<ResolvedNativeEvalPlan> resolveNativeEvalPlan(
    mlir::ModuleOp module,
    mlir::ArrayRef<talos_rt_native_schedule_node> executableNodes,
    const NativeStateLayout &stateLayout,
    const NativeStaticNBAPlan &staticNBAPlan,
    const NativeStaticFanoutPlan &staticFanoutPlan,
    mlir::SmallVectorImpl<talos_rt_static_actor_root> &actorRoots,
    mlir::ArrayRef<NativeDirectFragment> directFragments,
    const NativeEvalOwnershipPlan &evalOwnership,
    schedule::ComputeGraphAttr computeGraph,
    const NativeActivationInputs &activationInputs,
    mlir::ArrayRef<NativePeriodicClock> periodicClocks,
    mlir::ArrayRef<NativePeriodicAlias> periodicAliases,
    bool hasLanguageOverride, NativeRankTrial *trial);
struct NativeGroupPromotionReport {
  llvm::SmallVector<std::string> diagnostics;
  uint64_t elidedUnconditionalPublications = 0;
};
mlir::FailureOr<std::shared_ptr<NativeGroupPromotionReport>>
materializeNativeEvalGroupBodies(mlir::ModuleOp module,
                                 mlir::AnalysisManager manager);
mlir::LogicalResult materializeNativeEvalTransactions(mlir::ModuleOp module);
void elideQuietOwnerPolls(mlir::ModuleOp module);
void lowerNativePrioritySignalPolls(mlir::ModuleOp module);
void reuseQuietNBACuts(mlir::ModuleOp module);
std::unique_ptr<mlir::Pass> createPromoteNativeGroupFunctionPass();

mlir::FailureOr<llvm::SmallVector<std::string>> materializeNativeRankedGroups(
    mlir::ModuleOp module, const NativeEvalCoordinatorPlan &plan,
    const NativeRankedGroupPlan &groups, analysis::NativeEvalLayout *layout);
mlir::FailureOr<NativeRankedGroupPlan> planNativeRankedGroups(
    mlir::ModuleOp module, const NativeEvalCoordinatorPlan &plan,
    mlir::ArrayRef<llvm::SmallVector<NativePromotionRange>> ranges,
    uint64_t stateBits);
/// Removes pending-set publications of a dataflow candidate whose every
/// destination is one of its own unconditional (repeatable) members: those
/// members execute whenever the group executes, after their producers. Returns
/// the number of removed publications. Call after member bodies are inlined and
/// before readiness actions are lowered.
unsigned elideUnconditionalMemberPublications(mlir::LLVM::LLVMFuncOp function);

mlir::LogicalResult
materializeNativeEvalDispatch(mlir::ModuleOp module,
                              const NativeEvalCoordinatorPlan &plan);
mlir::FailureOr<llvm::SmallVector<NativePeriodicClock>>
buildNativePeriodicClockPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const llvm::DenseMap<mlir::Operation *, uint32_t> &actorSlots);
mlir::FailureOr<llvm::SmallVector<NativePeriodicAlias>>
buildNativePeriodicAliasPlan(
    mlir::ModuleOp module, const NativeStateLayout &stateLayout,
    const llvm::DenseMap<mlir::Operation *, uint32_t> &actorSlots,
    mlir::ArrayRef<NativePeriodicClock> periodicClocks);
mlir::LogicalResult materializeNativePeriodicClockPlan(
    mlir::ModuleOp module, mlir::ArrayRef<NativePeriodicClock> periodicClocks);
bool needsNativeNBAMetadataExport(
    mlir::ModuleOp module, const NativeStaticNBAPlan &plan,
    mlir::ArrayRef<llvm::SmallVector<uint32_t>> rootsByWord);
void materializeNativeNBAMetadataExport(
    mlir::ModuleOp module, const NativeStaticNBAPlan &plan,
    llvm::ArrayRef<llvm::SmallVector<uint32_t>> rootsByWord,
    mlir::Block *directOwnerHandoffBlock = nullptr);

void emitScalarNBACommitLoop(
    mlir::OpBuilder &builder, mlir::ModuleOp module,
    mlir::LLVM::LLVMFuncOp function, mlir::Block *exit, mlir::Value region,
    const NativeStaticNBAPlan &plan,
    mlir::ArrayRef<llvm::SmallVector<uint32_t>> rootsByWord,
    mlir::ArrayRef<talos_rt_static_fanout_entry> fanout,
    mlir::Value activatedNodes, mlir::Value activatedDirect,
    unsigned directWords);

mlir::LogicalResult makeNativeAOTPlanLegacy(
    mlir::ModuleOp module, const llvm::DataLayout &dataLayout,
    uint32_t actorCount,
    mlir::ArrayRef<talos_rt_native_schedule_node> executableNodes,
    const NativeStateLayout &stateLayout,
    const NativeStaticNBAPlan &staticNBAPlan,
    const NativeStaticFanoutPlan &staticFanoutPlan,
    mlir::ArrayRef<talos_rt_static_actor_root> actorRoots,
    bool enableDirectState, bool enableStaticNBA, bool enableStaticControl,
    bool enableStaticFanout, bool enableCleanSuperstep, bool fullyStatic,
    bool rootSlotZero, const analysis::SimulationVPIAnalysis &vpi);
/// Why the LLVM-level proof declines generated eval, in the user's words.
struct NativeEvalDecline {
  mlir::Location location;
  std::string reason;
};
/// Sets `decline` when it returns false.
mlir::FailureOr<bool> makeNativeEvalPlan(
    mlir::ModuleOp module, const llvm::DataLayout &dataLayout,
    uint32_t actorCount,
    mlir::ArrayRef<talos_rt_native_schedule_node> executableNodes,
    const ResolvedNativeEvalPlan &resolvedPlan,
    const NativeStateLayout &stateLayout,
    const NativeStaticNBAPlan &staticNBAPlan,
    const NativeStaticFanoutPlan &staticFanoutPlan,
    mlir::ArrayRef<talos_rt_static_actor_root> actorRoots,
    mlir::ArrayRef<uint32_t> writableVPIUnscopedActors,
    mlir::ArrayRef<NativeDirectFragment> directFragments,
    schedule::ComputeGraphAttr computeGraph,
    mlir::ArrayRef<NativePeriodicClock> periodicClocks,
    mlir::ArrayRef<NativePeriodicAlias> periodicAliases, bool enableDirectState,
    bool enableStaticNBA, bool enableStaticControl, bool enableStaticFanout,
    bool enableCleanSuperstep, bool fullyStatic, bool staticEvalIsland,
    bool rootSlotZero, bool constantDPIQueryExports,
    const analysis::SimulationVPIAnalysis &vpi,
    std::optional<NativeEvalDecline> &decline);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_AOT_PLANNING_H
