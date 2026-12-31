#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOSCHEDULE_NATIVEPIPELINE_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOSCHEDULE_NATIVEPIPELINE_H
#include "../SimulationToLLVMCoroutine/SimulationAOTPlanning.h"
#include "../SimulationToLLVMCoroutine/SimulationProcessActivationLowering.h"
#include "../SimulationToLLVMCoroutine/SimulationProcessWrapperLowering.h"
#include "../SimulationToLLVMCoroutine/SimulationTableProcess.h"
#include "../SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/SimulationCopyProcessAnalysis.h"
#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/IR/DataLayout.h"
#include <chrono>

namespace talos::detail {
struct NativeFunctionFrameResult {
  bool published = false;
  std::unique_ptr<SimulationProcessFrameAnalysis> frame;
  std::optional<NativeTableProcess> table;
};
/// Compute fragment IDs by function name and continuation ID.
using ContinuationFragments =
    llvm::DenseMap<std::pair<mlir::StringAttr, uint32_t>,
                   llvm::SmallVector<uint32_t>>;
/// Target frame facts are captured before specialization and intentionally
/// survive the certified rewrites in this pipeline. Recomputing them from a
/// specialized body would change the native/bytecode fallback ABI. Each pass
/// explicitly preserves this module analysis; unrelated mutations invalidate
/// it, and dependent passes diagnose a missing prerequisite instead of using
/// stale operation pointers. The unspecialized Frames boundary can be replayed
/// from verified immutable frame certificates; later boundaries still require
/// this preserved analysis. No state is shared between modules or pass copies.
struct NativePipelineAnalysis {
  explicit NativePipelineAnalysis(mlir::Operation *operation)
      : module(mlir::cast<mlir::ModuleOp>(operation)),
        context(operation->getContext()), dataLayout("") {}
  enum class Stage {
    Empty,
    Inputs,
    State,
    FrameInputs,
    Frames,
    Actors,
    Captures,
    Schedule,
    Roots,
    CleanNBA,
    EvalVariants,
    Fragments,
    Ownership,
    ExecutableNodes,
    Resolved,
    Materialized
  };
  Stage stage = Stage::Empty;
  mlir::ModuleOp module;
  mlir::MLIRContext *context;
  llvm::DataLayout dataLayout;
  bool detailedTiming = false;
  std::chrono::steady_clock::time_point lastTiming;
  void markTiming(llvm::StringRef name);
  mlir::LogicalResult initialize();
  mlir::LogicalResult planState();
  mlir::LogicalResult prepareFrameInputs();
  mlir::LogicalResult collectFrames();
  mlir::LogicalResult restoreFrames();
  mlir::LogicalResult planActors();
  mlir::LogicalResult specializeCaptures();
  mlir::LogicalResult planSchedule();
  mlir::LogicalResult
  prepareRoots(llvm::function_ref<mlir::LogicalResult()> instrumentFunctions);
  mlir::LogicalResult markCleanNBA();
  mlir::LogicalResult specializeEval();
  mlir::LogicalResult
  prepareFragments(llvm::function_ref<mlir::LogicalResult()> threadStatuses);
  mlir::LogicalResult planOwnership();
  mlir::LogicalResult planExecutableNodes();
  mlir::LogicalResult resolveEval(NativeRankTrial *trial);
  /// Marks eval owners the runtime creates already waiting at their single
  /// continuation (NativeStartAdmission.cpp).
  mlir::LogicalResult admitStartedOwners();
  mlir::LogicalResult materialize();
  std::optional<uint32_t> aotActorSlotFor(sim::SimFuncOp actor) const;
  uint32_t fusionGroupFor(uint32_t slot, uint32_t continuation) const;

  mlir::FailureOr<NativeStateLayout> stateLayout = mlir::failure();
  schedule::StaticSpecializationAttr staticSpecialization;
  schedule::StaticSuperstepAttr staticSuperstep;
  llvm::SmallVector<schedule::ComputeNBACommitAttr> staticNBACommits;
  sim::SimDesignOp metadataDesign;
  SampledManagedRootDemand sampledManagedDemand;
  bool bytecodeOnly = false;
  analysis::SimulationVPIAnalysis vpi;
  bool hasLanguageObserver = false;
  bool hasLanguageOverride = false;
  bool hasDynamicLanguageOverride = false;
  /// Static handles of whole string variables that generated code may address
  /// in place (planState); a generated eval access certifies one as direct.
  llvm::DenseSet<uint32_t> directStringRoots;
  /// The design contains tasks that act in the Postponed region of a time
  /// slot: value change dump tasks (IEEE 1800-2023 21.7) or $monitor (21.2.3).
  bool hasPostponedObservers = false;
  schedule::NativeSchedulerMode nativeScheduler =
      schedule::NativeSchedulerMode::Auto;
  analysis::NativeAOTAnalysis aotEligibility;
  bool useAOT = false, evalScheduler = false;
  /// Some root has a transition observer (toggle coverage, SAIF).
  bool transitionObservers = false;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<uint32_t>>
      aotBytecodeContinuations;
  llvm::DenseSet<std::pair<uint64_t, uint32_t>> runtimeCheckpointContinuations;
  llvm::DenseSet<uint64_t> checkpointOnlyActors;
  /// The first process that needs a runtime checkpoint and why, for the error
  /// of an eval scheduler that was asked for by name.
  struct FirstCheckpoint {
    mlir::Location process, cause;
    std::string reason;
  };
  std::optional<FirstCheckpoint> firstCheckpoint;
  // Readable actors with a direct evaluator and a bytecode implementation
  // for their ordinary time-zero activation and any observation handoff.
  llvm::DenseSet<mlir::Operation *> bytecodeFallbackOwners;
  // These frames resume at the compiler-selected Active handoff ranks.
  llvm::DenseSet<mlir::Operation *> rankedActiveActors;
  llvm::MapVector<mlir::Operation *,
                  std::unique_ptr<SimulationProcessFrameAnalysis>>
      analyses;
  // Allocated serially in source order. A function worker owns its result
  // object; the immutable map is shared only for lookup during this phase.
  llvm::MapVector<mlir::Operation *, std::unique_ptr<NativeFunctionFrameResult>>
      frameResults;
  // Source-shape certificates captured before state threading/packed lowering.
  // Actor identity and the canonical frame remain owned by analyses above.
  llvm::DenseMap<mlir::Operation *, analysis::CaptureCopyProcess>
      copyActivations;
  llvm::DenseMap<mlir::Operation *, NativeTableProcess> tableProcesses;
  // Canonical ABI snapshots for the explicit Schedule transfer kernels. They
  // are implementations, not actors: no spawn, owner or descriptor is created.
  llvm::MapVector<mlir::Operation *,
                  std::unique_ptr<SimulationProcessFrameAnalysis>>
      transferKernelFrames;
  llvm::DenseMap<uint64_t, uint32_t> aotActorSlotsByCodeUnit;
  bool cleanSuperstep = false, staticEvalIsland = false,
       closedStaticIsland = false;
  bool staticControl = false, staticFanout = false,
       staticFanoutMetadata = false;
  bool directStaticState = false, staticNBA = false;
  bool materializeNBAAccumulators = false;
  NativeStaticNBAPlan staticNBAPlan;
  NativeStaticFanoutPlan staticFanoutPlan;
  llvm::SmallVector<NativePeriodicClock> periodicClocks;
  llvm::SmallVector<NativePeriodicAlias> periodicAliases;
  llvm::StringSet<> explainedRuntimeBodyPlaces;
  llvm::DenseSet<mlir::Location> explainedRuntimeBodyLocs;
  bool recordExplainedRuntimeBodyPlace(mlir::Location place) {
    if (std::string key = native::formatFileLocation(place); !key.empty())
      return explainedRuntimeBodyPlaces.insert(key).second;
    return explainedRuntimeBodyLocs.insert(place).second;
  }
  // A read watch may take a clock back before its first edge. Ordinary
  // execution and NBA proofs must still include all original copy actors.
  llvm::ArrayRef<NativePeriodicAlias> sourceCalendarAliases() const {
    return vpi.requiresPublicationGuards() && !vpi.allowsWrite()
               ? llvm::ArrayRef<NativePeriodicAlias>{}
               : llvm::ArrayRef<NativePeriodicAlias>(periodicAliases);
  }
  NativeThreeTierPlan threeTierPlan;
  llvm::SmallVector<talos_rt_static_actor_root> staticActorRoots;
  llvm::SmallVector<uint32_t> writableVPIUnscopedActors;
  mlir::FailureOr<analysis::SimulationScheduleAnalysis> scheduleRanks =
      mlir::failure();
  /// The compute fragments that a process may run from the wait (function,
  /// continuation ID) until it suspends again, with the one of the wait itself.
  /// Taken before packed lowering splits the blocks that fragments name.
  ContinuationFragments continuationFragments;
  bool guardedAOTSpecialization = false, cleanWritableEval = false;
  /// Captured before export/frame lowering. The body computes constants only;
  /// this does not relax context-import or live VPI guards.
  bool constantDPIQueryExports = false;
  /// Why a design that cannot share its calendar with the runtime has no use
  /// for an eval plan: a process whose generated body stops at an Active
  /// handoff, or a clocking event on a variable that an NBA writes.
  std::optional<native::FallbackRecord> unsharedEval;
  llvm::DenseMap<std::pair<uint32_t, uint32_t>, uint32_t> preLowerFusionOwners;
  llvm::DenseMap<uint64_t, uint32_t> preLowerFusionSourceCodeUnits;
  llvm::DenseSet<uint64_t> preLowerGeneratedRegionCodeUnits;
  mlir::FailureOr<llvm::SmallVector<NativeDirectFragment>> directFragments =
      mlir::failure();
  llvm::SmallVector<DeferredDirectFragmentWrapper> deferredDirectWrappers;
  llvm::DenseMap<std::pair<uint32_t, uint32_t>, uint32_t> aotFusionGroups;
  NativeEvalOwnershipPlan evalOwnership;
  // Direct owner index and its first source-process settling SCC. Local
  // procedural feedback is classified independently and never enters here.
  llvm::MapVector<unsigned, unsigned> sourceConvergenceGroups;
  // Candidate self-edges for the fallback report, retained until the exact
  // physical fanout has determined the final executor tier.
  llvm::MapVector<unsigned, schedule::ComputeEdgeAttr> localFeedbackEdges;
  NativeActivationInputs activationInputs;
  llvm::SmallVector<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>>
      rankedAOTNodes;
  llvm::SmallVector<talos_rt_native_schedule_node> executableNodes;
  llvm::MapVector<mlir::Operation *, NativeSchedulePlan> processSchedules;
  bool rootSlotZero = false;
  mlir::FailureOr<ResolvedNativeEvalPlan> resolvedEval = mlir::failure();
};
} // namespace talos::detail
#endif
