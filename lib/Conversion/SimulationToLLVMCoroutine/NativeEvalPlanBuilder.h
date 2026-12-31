//===- NativeEvalPlanBuilder.h - Native eval plan builder -------*- C++ -*-===//
//
// The state of making one module's native eval plan, and the phases that build
// it, in these files:
// - SimulationAOTMaterialization.cpp: build(), which calls the phases in
//   order, the planning phases, the schedule plan and the member helpers
//   several phases use;
// - SimulationAOTMaterializationEvalBodies.cpp: the generated eval bodies;
// - SimulationAOTMaterializationTables.cpp: the schedule state and tables;
// - SimulationAOTMaterializationTransitions.cpp: clock kernel transitions;
// - SimulationAOTMaterializationRunLoop.cpp: bind, run and dispatch;
// - SimulationAOTMaterializationNBACommit.cpp: the NBA commit.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NATIVEEVALPLANBUILDER_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NATIVEEVALPLANBUILDER_H

#include "SimulationAOTPlanning.h"
#include "SimulationEvalReadySet.h"
#include "SimulationNBALowering.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/IR/DataLayout.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>

namespace talos::detail {

// The NBA dirty-root and dirty-summary words, which the node tables create and
// the runtime commit and the schedule plan read.
static constexpr llvm::StringLiteral nbaDirtyRootsName =
    "__talos_aot_nba_dirty_roots_v1";
static constexpr llvm::StringLiteral nbaDirtySummaryName =
    "__talos_aot_nba_dirty_summary_v1";

// What proveDynamicEvalNBA establishes about one dynamic eval NBA stage.
struct DynamicEvalNBAProof {
  bool eligible = false;
  bool periodicWideLatch = false;
  bool coalescedWholeRoot = false;
  bool orderedWide = false;
  // The queue is an alternative even when a fixed periodic slot was chosen.
  bool canUseOrderedQueue = false;
  uint32_t commitRegion = UINT32_MAX;
  std::optional<unsigned> periodicRecord;
  bool exclusivePeriodicIngress = false;
  unsigned periodicIngressCount = 0;
  unsigned nonPeriodicIngressCount = 0;
  unsigned periodicIngressTransitionConflicts = 0;
  bool uniqueSemanticRootSite = false;
  size_t rootSiteCount = 0;
  size_t semanticRootSiteCount = 0;
  uint64_t firstRootSite = UINT64_MAX;
  uint64_t lastRootSite = UINT64_MAX;
  bool siteExecutesAtMostOnce = false;
};

// The helpers several of the topic files call.

/// The route of a static fanout entry (TALOS_RT_FANOUT_ROUTE_MASK).
inline uint32_t fanoutRoute(const talos_rt_static_fanout_entry &entry) {
  return entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK;
}

// Defined in SimulationAOTMaterializationEvalBodies.cpp.

/// The value of an LLVM or arith integer constant of at most 64 bits,
/// zero-extended; none for any other value.
std::optional<uint64_t> constantU64(mlir::Value value);

/// Whether `function` is a generated eval body: it has raw captures, a path
/// known predicate or a selected two-state body, and does not require the
/// runtime NBA path. With `selectedRawBodies`, it must also be one of them.
bool isGeneratedEvalBody(sim::SimFuncOp function,
                         const llvm::StringSet<> *selectedRawBodies = nullptr);

/// The generated eval bodies (see isGeneratedEvalBody) and the functions they
/// call, transitively.
llvm::SmallVector<sim::SimFuncOp> collectGeneratedEvalCallClosure(
    mlir::ModuleOp module,
    const llvm::StringSet<> *selectedRawBodies = nullptr);

/// The `bits`-bit integer at `address`, a slice of the bytes of a wider value
/// in memory, zero-extended to i64.
mlir::Value loadByteSlice(mlir::OpBuilder &builder, mlir::Location location,
                          mlir::Value address, unsigned bits);

// Defined in SimulationAOTMaterializationTransitions.cpp.

/// The address of the global `<bank>.<field>`: field `field` of the
/// whole-value NBA bank `bank`.
mlir::Value wholeNBAField(mlir::OpBuilder &builder, mlir::Location loc,
                          llvm::StringRef bank, llvm::StringRef field);

/// Makes one module's native eval plan: build() calls the phases in order. The
/// members are makeNativeEvalPlan's parameters and the state the phases
/// share.
class NativeEvalPlanBuilder {
public:
  NativeEvalPlanBuilder(
      mlir::ModuleOp module, const llvm::DataLayout &dataLayout,
      uint32_t actorCount,
      llvm::ArrayRef<talos_rt_native_schedule_node> executableNodes,
      const ResolvedNativeEvalPlan &resolvedPlan,
      const NativeStateLayout &stateLayout,
      const NativeStaticNBAPlan &staticNBAPlan,
      const NativeStaticFanoutPlan &staticFanoutPlan,
      llvm::ArrayRef<talos_rt_static_actor_root> actorRoots,
      llvm::ArrayRef<uint32_t> writableVPIUnscopedActors,
      llvm::ArrayRef<NativeDirectFragment> directFragments,
      schedule::ComputeGraphAttr computeGraph,
      llvm::ArrayRef<NativePeriodicClock> periodicClocks,
      llvm::ArrayRef<NativePeriodicAlias> periodicAliases,
      bool enableDirectState, bool enableStaticNBA, bool enableStaticControl,
      bool enableStaticFanout, bool enableCleanSuperstep, bool fullyStatic,
      bool staticEvalIsland, bool rootSlotZero, bool constantDPIQueryExports,
      const analysis::SimulationVPIAnalysis &vpi)
      : module(module), dataLayout(dataLayout), actorCount(actorCount),
        executableNodes(executableNodes), resolvedPlan(resolvedPlan),
        stateLayout(stateLayout), staticNBAPlan(staticNBAPlan),
        staticFanoutPlan(staticFanoutPlan), actorRoots(actorRoots),
        writableVPIUnscopedActors(writableVPIUnscopedActors),
        directFragments(directFragments), computeGraph(computeGraph),
        periodicClocks(periodicClocks), periodicAliases(periodicAliases),
        enableDirectState(enableDirectState), enableStaticNBA(enableStaticNBA),
        enableStaticControl(enableStaticControl),
        enableStaticFanout(enableStaticFanout),
        enableCleanSuperstep(enableCleanSuperstep), fullyStatic(fullyStatic),
        staticEvalIsland(staticEvalIsland), rootSlotZero(rootSlotZero),
        constantDPIQueryExports(constantDPIQueryExports), vpi(vpi) {}

  // Members view other members (fanoutEntries, selectedRawBodies): a copy
  // would point into the original.
  NativeEvalPlanBuilder(const NativeEvalPlanBuilder &) = delete;
  NativeEvalPlanBuilder &operator=(const NativeEvalPlanBuilder &) = delete;

  /// True once the plan is made, false when the LLVM-level eligibility proof
  /// declines generated eval, failure() on an error.
  mlir::FailureOr<bool> build();

  /// The first reason of a proof that declined.
  std::optional<NativeEvalDecline> decline;

private:
  // The phases of build(), in the order it calls them.

  /// Fails without executable actor nodes. Sets the common LLVM types and
  /// the resolved plan, closes the set of generated eval bodies (the direct
  /// fragments, their call closure and path-probe routes) and materializes
  /// the checkpoint handoff globals.
  mlir::LogicalResult selectGeneratedEvalBodies();
  /// Snapshots the executor symbols. With clock kernels: normalizes wide
  /// transitions, collects the generated transition ranges, and proves each
  /// dynamic eval NBA eligible, choosing its slot strategy. Marks the module
  /// eval-generated. False when generated eval is rejected (an unowned
  /// active-self transition, or a dynamic NBA that needs the runtime
  /// fallback): build() then returns false. failure() on an error.
  mlir::FailureOr<bool> normalizeClockKernelEvalBodies();
  /// Takes the NBA roots and sites and the resolved plan's fanout, clock
  /// kernel, merged fragment, owner mask and NBA taint tables; indexes the
  /// fanout by state; reads the assertion plan flags and the priority signal
  /// handoff; and keeps a root's dynamic NBA captures whole only if no site
  /// of the root is captured separately.
  void adoptResolvedPlan();
  /// Decides which NBA roots keep the ordered queue, creates their change-bank
  /// globals, collects the FIFO, wide-site and startup roots, creates the
  /// queue and FIFO pending globals with their runtime entries, and marks
  /// the tier-2 convergence and handoff-owner wrappers.
  void planOrderedNBARootsAndBanks();
  /// Fails when lowering staged an update of an ordered root outside the
  /// ordered queue, which would lose its place in the execution order.
  mlir::LogicalResult verifyOrderedNBAStages();
  /// Decides the static control, fanout, guarded fanout, guarded
  /// specialization and clean superstep modes; without a clean superstep,
  /// drops the clock kernels, merged fragments and their fanout links.
  /// Reads the graph layout checksum; fails on a truncated bytecode image.
  mlir::LogicalResult decideScheduleModes();
  /// Sizes the owners and the ready set; emits the schedule state, periodic
  /// termination, termination context, step evidence, fast NBA roots and
  /// promotion globals; records the kernel proof dependencies.
  void emitScheduleStateGlobals();
  /// Materializes kernel promotion readiness and emits the promotion ready,
  /// invalidate and query functions (the invalidate body is built later).
  mlir::LogicalResult emitPromotionReadinessFunctions();
  /// Emits the node table, the NBA dirty-word and summary globals, the NBA site
  /// and fanout tables, and the model and kernel ingress globals.
  mlir::LogicalResult emitNodeTablesAndIngressGlobals();
  /// --debug-check-wakeups: each generated body reports where it leaves which
  /// source processes asleep.
  void emitSleepNotes();
  /// --debug-check-wakeups: the code that is being emitted changes `state`
  /// without a report to the runtime (TALOS_RT_UNREPORTED_*). It says so where
  /// it leaves the report out, whatever the plan's watched ranges say.
  void noteUnreportedWrite(uint32_t state, uint32_t path);
  /// Emits the table of these notes, and of the merged nonblocking updates.
  void emitUnreportedWrites();
  /// With clock kernels: rewrites the private eval bodies' runtime transition
  /// calls into direct ingress publications and their NBA staging into ordered
  /// records, whole-root banks and dynamic slots.
  mlir::LogicalResult rewriteClockKernelTransitions();
  /// With ordered NBA roots and the runtime calendar, queues a record entry
  /// for each chunk of a site on an ordered root; with the runtime calendar,
  /// emits each root's slot table (its fixed slots, or its whole-value bank).
  mlir::LogicalResult emitRootSlotTables();
  /// Emits the NBA root, clock kernel, merged fragment, actor root and periodic
  /// alias tables.
  void emitStaticScheduleTables();
  /// Emits the bind function, materializes clocked kernel readiness, and emits
  /// the run function (failing without a generated eval plan): the clockless
  /// run loop, or the periodic-clock loop that collects edges, publishes
  /// clocks and dispatches owners directly.
  mlir::LogicalResult emitBindAndRunFunctions();
  /// Decides whether the NBA commit has fixed dynamic slots, records the
  /// transaction roots, plans the eval coordinator and its ranked groups, and
  /// emits the promotion invalidate body, the eval dispatch, the four-state
  /// NBA handoff and the snapshot function.
  mlir::LogicalResult planCoordinatorAndEmitDispatch();
  /// Creates the NBA commit function, decides scalar and grouped commits,
  /// creates the activation words, and opens the ordered queue drain.
  void beginNBACommitFunction();
  /// Emits the barrier's call of the ordered queue drain, continues the barrier
  /// at the publication entry, and opens the drain's function. The variants of
  /// the barrier share that function; the fast one has a copy of its own.
  void beginOrderedNBAQueueDrain();
  void simplifyOrderedNBAQueueDrain();
  /// Emits the ordered queue drain: each record, in staging order, branches to
  /// its site's commit case.
  void emitOrderedNBAQueueDrain();
  /// Whether nonblocking assignments can wait in storage that only generated
  /// code reads. With the shared calendar, the runtime reaches it through the
  /// tables of the plan.
  bool needsNBAHandOver() const;
  /// The function that gives those assignments to the runtime.
  void emitNBAHandOver();
  /// Branches the ordered queue record of `site` to the block of its site in
  /// `cases`, or to `invalid` when no case names it.
  void emitOrderedNBADispatch(
      mlir::Value site,
      llvm::ArrayRef<std::pair<uint64_t, mlir::Block *>> cases,
      mlir::Block *invalid);
  /// Emits the commit of each dynamic eval NBA (a fixed slot, or a queued
  /// record's commit case) and clears the dynamic NBA pending word.
  mlir::LogicalResult emitDynamicNBASlotCommits();
  /// Counts the scalar roots, records the blocks before the scalar commit,
  /// creates the block of each dirty word and branches to the first.
  void prepareScalarNBACommit();
  /// Emits the scalar root commits of each dirty word: compare, store, fanout
  /// activation and accumulator clears.
  void emitScalarNBACommitWords();
  /// Records the scalar commit's blocks, then emits the generic commit: waiter
  /// wakes routed to the runtime and the direct activation words.
  void emitGenericNBAEpilogue();
  /// Materializes the static publication plan, links the ordered commits, and
  /// turns the scalar commit into a table loop where that costs less.
  void emitStaticPublicationAndScalarLoop();
  /// Emits the runtime NBA commit function: the ordered commit and the private
  /// and barrier root batches.
  void emitRuntimeNBACommit();
  /// Emits the NBA known probe, declares the promotion range functions and
  /// creates the runtime NBA bridge global.
  void emitNBAKnownProbe();
  /// Emits the runtime coordinator entry and the schedule plan global, declares
  /// the native runtime entries and exports the NBA metadata.
  mlir::LogicalResult emitSchedulePlan();

  mlir::ModuleOp module;
  const llvm::DataLayout &dataLayout;
  uint32_t actorCount;
  llvm::ArrayRef<talos_rt_native_schedule_node> executableNodes;
  const ResolvedNativeEvalPlan &resolvedPlan;
  const NativeStateLayout &stateLayout;
  const NativeStaticNBAPlan &staticNBAPlan;
  const NativeStaticFanoutPlan &staticFanoutPlan;
  llvm::MapVector<uint32_t, uint32_t> unreportedWrites;
  llvm::ArrayRef<talos_rt_static_actor_root> actorRoots;
  llvm::ArrayRef<uint32_t> writableVPIUnscopedActors;
  llvm::ArrayRef<NativeDirectFragment> directFragments;
  schedule::ComputeGraphAttr computeGraph;
  llvm::ArrayRef<NativePeriodicClock> periodicClocks;
  llvm::ArrayRef<NativePeriodicAlias> periodicAliases;
  bool enableDirectState;
  bool enableStaticNBA;
  bool enableStaticControl;
  bool enableStaticFanout;
  bool enableCleanSuperstep;
  bool fullyStatic;
  bool staticEvalIsland;
  bool rootSlotZero;
  bool constantDPIQueryExports;
  const analysis::SimulationVPIAnalysis &vpi;

  // The module's context, the builder, location and common types, the selected
  // eval bodies and the resolved plan.
  mlir::MLIRContext *context = module.getContext();
  mlir::OpBuilder builder{context};
  mlir::Location location = module.getLoc();
  mlir::Type pointer;
  mlir::Type i32;
  mlir::Type i64;
  llvm::StringSet<> selectedEvalBodies;
  const llvm::StringSet<> *selectedRawBodies;
  const ResolvedNativeEvalPlan *resolved;

  // The executors' symbol table, and the dynamic NBA proofs and whole
  // publications of the eval bodies.
  std::optional<mlir::SymbolTable> executorSymbols;
  llvm::DenseMap<mlir::Operation *, DynamicEvalNBAProof> dynamicNBAProofs;
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> wholePublications;

  // The static NBA roots and sites, the fanout index, the clock kernels and
  // merged fragments, the owner masks, the NBA taint records, the priority
  // signal handoff and assertion plan flags, and the dynamic eval NBAs.
  llvm::ArrayRef<talos_rt_static_nba_root> nbaRoots;
  llvm::ArrayRef<talos_rt_static_nba_site> nbaSites;
  llvm::SmallVector<talos_rt_static_fanout_entry> indexedFanoutEntries;
  llvm::ArrayRef<talos_rt_static_fanout_entry> fanoutEntries;
  llvm::DenseMap<uint32_t, llvm::SmallVector<uint32_t, 2>> fanoutIndicesByState;
  llvm::SmallVector<NativeEvalClockKernel> clockKernels;
  llvm::SmallVector<talos_rt_native_merged_fragment> mergedFragments;
  llvm::SmallVector<std::string> mergedExecutors;
  llvm::SmallVector<std::string> mergedTwoStateExecutors;
  llvm::SmallVector<llvm::SmallVector<NativePromotionRange>>
      mergedPromotionRanges;
  llvm::SmallVector<uint32_t> periodicOwnerBits;
  llvm::SmallVector<llvm::APInt> ownerSubsumptionMasks;
  llvm::SmallVector<llvm::APInt> handoffPredecessorMasks;
  uint32_t firstDeferredBit;
  uint32_t nbaTaintWordCount;
  llvm::SmallVector<llvm::SmallVector<uint64_t>> recordNBATaintMasks;
  llvm::BitVector nbaTaintedRecords;
  bool prioritySignalHandoff = false;
  // No code outside of the generated schedule sets ready bits.
  bool privateReadyStores = false;
  uint32_t assertionPlanFlags = 0;
  struct DynamicEvalNBA {
    uint32_t rootIndex;
    uint64_t site;
    uint64_t width;
    std::string offsetName{};
    std::string valueName{};
    std::string unknownName{};
    std::string validName{};
    bool queued = false;
    std::optional<uint64_t> constantOffset{};
    // Multiword assignments with publication-time observers are replayed as
    // one update. Their FIFO records remain consecutive source-order chunks.
    uint64_t atomicWidth = 0;
  };
  llvm::SmallVector<DynamicEvalNBA> dynamicEvalNBAs;
  llvm::DenseMap<uint64_t, size_t> dynamicNBAIndices;

  // The fanout entries of a static state, and the width an ordered root replays
  // as one update.
  llvm::ArrayRef<uint32_t> fanoutIndicesOf(uint64_t state);
  uint64_t atomicOrderedWidth(uint32_t root, uint64_t width);

  // Whether an observer of the runtime can begin to watch an NBA root in the
  // middle of a slot, after the coordinator's owners staged updates of it: a
  // VPI value-change watch, or, where the coordinator commits its staging
  // itself, a wait that the runtime owns. The coordinator then also has the
  // publishing barrier (staticNBACommitPublishingName).
  bool needsPublishingNBACommit();

  // The ordered NBA roots with their change banks and FIFO words, and the
  // startup roots.
  llvm::SmallDenseSet<uint32_t, 8> orderedNBARoots;
  llvm::SmallVector<std::string> changeBanks;
  bool twoStateBanks;
  bool hasOrderedNBA;
  // A bit per ordered root that has a generated record in the queue during
  // this NBA window. With the shared calendar a queued record marks its root
  // dirty instead. Without it, an exclusive read-only FIFO root keeps its own
  // bit, and so does an ordered root whose wide captures may be dropped when
  // unchanged or recorded only in their changed lanes: such a capture then
  // tests its own root's earlier records rather than whether the queue holds
  // any record (IEEE 1800-2023 4.6(b), 10.4.2).
  static constexpr llvm::StringLiteral fifoPendingName =
      "__talos_eval_fifo_pending_roots_v1";
  bool sharedCalendar;
  llvm::DenseSet<uint32_t> wideSiteRoots;
  bool trackFIFO;
  llvm::DenseSet<uint32_t> startupRoots;
  size_t fifoWords;

  // Whether an ordered root holds its records in the FIFO or tracks them
  // pending, its FIFO word, and NBA taint by owner record.
  bool holdsInFIFO(uint32_t root);
  bool tracksPending(uint32_t root);
  mlir::Value fifoWord(mlir::OpBuilder &b, mlir::Location loc, uint32_t root);
  bool ownerMayTaintNBA(unsigned recordIndex);
  void markOwnerNBATaint(unsigned recordIndex);

  // The schedule modes and the graph layout checksum.
  bool closedEvalSchedule;
  bool staticControlEnabled;
  bool staticFanoutEnabled;
  bool guardedFanoutEnabled;
  bool guardedSpecializationEnabled;
  bool cleanSuperstepEnabled;
  uint64_t graphLayoutChecksum = 0;

  // The names of the plan's globals and functions, the owners and ready-set
  // layout, and the promotion globals.
  static constexpr llvm::StringLiteral stateName =
      "__talos_aot_schedule_state_v1";
  static constexpr llvm::StringLiteral nodesName =
      "__talos_aot_schedule_nodes_v1";
  static constexpr llvm::StringLiteral nbaRootsName = aotNBARootsName;
  static constexpr llvm::StringLiteral nbaSitesName =
      "__talos_aot_nba_sites_v1";
  static constexpr llvm::StringLiteral fanoutName =
      "__talos_aot_static_fanout_v1";
  static constexpr llvm::StringLiteral actorRootsName = aotStaticActorRootsName;
  static constexpr llvm::StringLiteral clockKernelsName =
      "__talos_aot_clock_kernels_v1";
  static constexpr llvm::StringLiteral mergedFragmentsName =
      "__talos_aot_merged_fragments_v1";
  static constexpr llvm::StringLiteral bindName =
      "__talos_aot_schedule_bind_v1";
  static constexpr llvm::StringLiteral runName = "__talos_aot_schedule_run_v1";
  static constexpr llvm::StringLiteral nbaHandOverName =
      "__talos_eval_nba_hand_over_v1";
  static constexpr llvm::StringLiteral snapshotName =
      "__talos_aot_schedule_snapshot_v1";
  static constexpr llvm::StringLiteral nbaCommitName = staticNBACommitName;
  static constexpr llvm::StringLiteral runtimeNBACommitName =
      "__talos_aot_runtime_nba_commit_v1";
  static constexpr llvm::StringLiteral nbaKnownName =
      "__talos_eval_nba_known_v1";
  llvm::StringRef evalFastNBARootsName;
  static constexpr llvm::StringLiteral periodicTerminationName =
      "__talos_periodic_termination_v1";
  // The context whose termination word periodicTerminationName holds; the
  // eval coordinator publishes the word itself for another context.
  static constexpr llvm::StringLiteral terminationContextName =
      "__talos_eval_termination_context_v1";
  static constexpr llvm::StringLiteral promotionReadyName =
      "__talos_eval_promotion_ready_v1";
  static constexpr llvm::StringLiteral promotionInvalidateName =
      "__talos_eval_promotion_invalidate_v1";
  static constexpr llvm::StringLiteral promotionQueryName =
      "__talos_eval_promotion_query_v1";
  static constexpr llvm::StringLiteral planName = aotSchedulePlanName;
  unsigned ownerCount;
  llvm::APInt allOwners;
  EvalReadySetLayout readyLayout;
  llvm::APInt pathGuardedOwnerMask;
  mlir::LLVM::GlobalOp promotionLatched;
  mlir::LLVM::GlobalOp promotionKernelLatched;
  llvm::APInt initialPromotionPendingMask;
  // See NativeEvalCoordinatorPlan::alwaysKnownOwners.
  llvm::BitVector alwaysKnownOwners;

  // The promotion invalidation function.
  mlir::LLVM::LLVMFuncOp promotionInvalidate;

  // The promotion invalidation body.
  void emitPromotionReset(uint64_t groupCount);

  // The NBA dirty-word counts.
  uint32_t nbaDirtyWordCount;
  uint32_t nbaDirtySummaryWordCount;

  // The ingress words of a clock kernel.
  uint32_t ingressWordCount(const NativeEvalClockKernel &kernel);

  // The shared calendar's roots with a capture in generated code.
  llvm::SmallVector<uint64_t> generatedNBARoots;

  // The ordered record slots of each NBA root.
  llvm::SmallVector<llvm::SmallVector<const DynamicEvalNBA *>> rootSlots;
  llvm::SmallVector<std::string> rootSlotNames;

  // The periodic alias plan's name.
  static constexpr llvm::StringLiteral periodicAliasesName =
      "__talos_periodic_alias_plan_v1";

  // The run function, whether the eval plan is generated, and whether periodic
  // clocks share the runtime calendar.
  mlir::LLVM::LLVMFuncOp run;
  bool generatedEvalPlan;
  mlir::Block *directOwnerHandoffBlock = nullptr;
  bool sharedPeriodic;

  // Whether the NBA commit has fixed dynamic slots.
  bool hasDynamicNBASlots;

  // The NBA commit function: its blocks, activation words, state planes,
  // publication actions and the ordered queue's commit cases.
  mlir::LLVM::LLVMFuncOp nbaCommit;
  mlir::Block *nbaCommitEntry;
  mlir::Block *genericNBACommit;
  bool generateScalarCommits;
  llvm::SmallVector<llvm::SmallVector<uint32_t>> scalarRootsByWord;
  uint32_t activationWordCount;
  uint32_t directActivationWordCount;
  mlir::Value activatedNodes;
  mlir::Value activatedDirect;
  static constexpr auto stateValue = schedule::StatePlane::Value;
  static constexpr auto stateUnknown = schedule::StatePlane::Unknown;
  // Build the source barrier with the complete four-state semantics.  The
  // canonical and value-only two-state variants are derived from this body
  // later, after every dynamic and fixed-root unknown-plane access exists.
  // Dropping dynamic unknown stores here leaves the canonical handover unable
  // to clear a register element that became known during promoted execution.
  static constexpr bool forcedTwoStateEval = false;
  llvm::SmallVector<NativeNBAPublicationAction> publicationActions;
  mlir::Block *publicationEntry;
  // The ordered queue's drain (runtime, activated nodes, activated fragments)
  // -> status, null without ordered records.
  mlir::LLVM::LLVMFuncOp orderedDrain;
  mlir::Block *queueAdvance = nullptr;
  mlir::Value queueOffset, queueValue, queueUnknown;
  mlir::Value orderedDirectGuard;
  llvm::DenseMap<uint64_t, mlir::Block *> queueCases;
  // Keyed by root, captured width and certified fixed offset (or
  // `dynamicQueueOffset` when a site has none).
  llvm::DenseMap<std::tuple<uint32_t, uint64_t, uint64_t>, mlir::Block *>
      commitCases;
  static constexpr uint64_t dynamicQueueOffset = UINT64_MAX;
  llvm::DenseMap<mlir::Block *, std::optional<uint64_t>> fixedQueueOffsets;

  // The scalar commit's count, entry and word blocks.
  size_t scalarCount = 0;
  mlir::Block *scalarEntry;
  llvm::SmallPtrSet<mlir::Block *, 32> beforeScalar;
  llvm::SmallVector<mlir::Block *> wordBlocks;

  // The scalar commit's next word, value masks, and root loads and stores.
  mlir::Block *nextWordAfter(uint32_t current);
  static uint64_t scalarMask(uint64_t width);
  mlir::Value loadRoot(schedule::StatePlane plane, uint64_t offset,
                       uint64_t width);
  void storeRoot(schedule::StatePlane plane, uint64_t offset, uint64_t width,
                 mlir::Value value);

  // The scalar commit blocks.
  llvm::SmallVector<mlir::Block *> scalarBlocks;

  // The ordered commit function's name.
  static constexpr llvm::StringLiteral orderedCommitName =
      "__talos_eval_ordered_nba_commit_v1";

  // The names of the promotion range functions.
  static constexpr llvm::StringLiteral invalidateRangeName =
      "__talos_eval_promotion_invalidate_range_v1";
  static constexpr llvm::StringLiteral recheckRangeName =
      "__talos_eval_promotion_recheck_range_v1";
};

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_NATIVEEVALPLANBUILDER_H
