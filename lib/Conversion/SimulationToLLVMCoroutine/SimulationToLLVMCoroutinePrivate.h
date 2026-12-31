//===- SimulationToLLVMCoroutinePrivate.h - Shared lowering support ------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_PRIVATE_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_PRIVATE_H

#include "PackedStorageLayout.h"
#include "SimulationProcessRuntimeABI.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFieldEnums.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Analysis/NativeStateLayoutAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace llvm {
class DataLayout;
}

namespace mlir {
class AnalysisManager;
class Pass;
class ConversionPatternRewriter;
class RewritePatternSet;
class TypeConverter;
namespace cf {
class CondBranchOp;
}
} // namespace mlir

namespace talos {
class SimulationProcessFrameAnalysis;
}

namespace talos::analysis {
class ClassDispatchAnalysis;
}

namespace talos::sim {
class SimClassDeclOp;
class AssocArrayType;
class SimFuncOp;
} // namespace talos::sim

namespace talos::detail {

/// Function declarations never contain other native function declarations,
/// and they are children of symbol tables (modules, designs). Inventory them
/// in walk order without walking function bodies or other regions, such as
/// global initializers.
template <typename FunctionOp, typename Callback>
mlir::WalkResult walkNativeFunctions(mlir::Operation *root,
                                     Callback &&callback) {
  auto visit = [&](FunctionOp function) {
    if constexpr (std::is_same_v<std::invoke_result_t<Callback, FunctionOp>,
                                 mlir::WalkResult>)
      return callback(function);
    callback(function);
    return mlir::WalkResult::advance();
  };
  if (auto function = mlir::dyn_cast<FunctionOp>(root))
    return visit(function);
  for (mlir::Region &region : root->getRegions())
    for (mlir::Block &block : region)
      for (mlir::Operation &child : llvm::make_early_inc_range(block)) {
        mlir::WalkResult result = mlir::WalkResult::advance();
        if (auto function = mlir::dyn_cast<FunctionOp>(child))
          result = visit(function);
        else if (child.hasTrait<mlir::OpTrait::SymbolTable>())
          result = walkNativeFunctions<FunctionOp>(&child, callback);
        if (result.wasInterrupted())
          return result;
      }
  return mlir::WalkResult::advance();
}

inline constexpr auto assumeCleanSpecializationAttr =
    ::talos::schedule::Field::NativeAssumeCleanSpecialization;
inline constexpr auto cleanEvalBodyAttr =
    ::talos::schedule::Field::NativeCleanEvalBody;

struct NativeStateLayout;
NativeStateLayout makeCleanEvalStateLayout(const NativeStateLayout &layout);
inline constexpr llvm::StringLiteral evalCheckpointActorName =
    "__talos_eval_checkpoint_actor_v1";
inline constexpr llvm::StringLiteral evalCheckpointContinuationName =
    "__talos_eval_checkpoint_continuation_v1";
inline constexpr llvm::StringLiteral evalCheckpointCallbackName =
    "__talos_eval_checkpoint_callback_v1";
inline constexpr llvm::StringLiteral evalCheckpointMutableStateName =
    "__talos_eval_checkpoint_mutable_state_v1";
inline constexpr llvm::StringLiteral periodicQuietName =
    "__talos_periodic_quiet_v1";
inline constexpr llvm::StringLiteral evalDispatchName =
    "__talos_eval_dispatch_v1";
/// One bit per owner whose clean body must not run
/// (talos_rt_native_owner_revocation.revoked), in a write-capable VPI plan.
inline constexpr llvm::StringLiteral evalRevokedOwnersName =
    "__talos_eval_revoked_owners_v1";
/// The coordinator's yield word (talos_rt_native_schedule_plan.runtime_yield).
inline constexpr llvm::StringLiteral evalRuntimeYieldName =
    "__talos_eval_runtime_yield_v1";
// Per-step evidence that an activation staged four-state NBA data: the byte
// selects the four-state commit, and the mask
// schedule::EvalMask::StepFourStateNBARoots names the staged roots.
inline constexpr llvm::StringLiteral evalStepFourStateFallbackName =
    "__talos_eval_step_four_state_fallback_v1";
/// Nonzero whenever a fixed dynamic NBA slot (`__talos_eval_nba_valid_<site>`)
/// may hold a staged update: each staging site ORs its valid bit into this
/// word, and the generated NBA commit clears it after consuming every slot.
/// It exists only outside EvalRuntimeCalendar mode, where the coordinator,
/// not the runtime, decides whether an NBA barrier is pending.
inline constexpr llvm::StringLiteral evalDynamicNBAPendingName =
    "__talos_eval_nba_dynamic_pending_v1";
inline constexpr llvm::StringLiteral stateMarksName = "__talos_state_marks";
/// One bit per guarded static root, set while the per-root addressing guard
/// may deny it (talos_rt_v1_native_state_bind_slow_roots). A guarded access
/// calls the guard only when its root's bit is set.
inline constexpr llvm::StringLiteral stateSlowRootsName =
    "__talos_state_slow_roots_v1";
/// The owner revocation table of a write-capable eval plan
/// (talos_rt_native_owner_revocation). The generated main binds it after
/// installing the plan.
inline constexpr llvm::StringLiteral evalOwnerRevocationName =
    "__talos_eval_owner_revocation_v1";
/// Owner bits woken by NBA-equivalent stores (a clocked kernel's direct
/// stores, which perform an NBA update early): a second ready set with the
/// ingress layout. Generated fanout publishes these wakes here instead of into
/// the ingress set; the coordinator merges them when the updates of the NBA
/// region are complete: after the commit, or at quiescence when nothing was
/// staged (IEEE 1800-2023 4.4.2.4, 4.5, 4.6(b), 4.7). Every other coordinator
/// exit merges them into the ingress set first. The global's EvalNbaHeldWords
/// field lists the leaf words a publication can reach.
inline constexpr llvm::StringLiteral evalNBAHeldWakesName =
    "__talos_eval_nba_held_wakes_v1";
/// The generated function that merges evalNBAHeldWakesName into the ingress
/// set and empties it (see emitNBAHeldWakeMerge).
inline constexpr llvm::StringLiteral evalNBAHeldMergeName =
    "__talos_eval_nba_held_merge_v1";
/// At `builder`'s insertion point, which this terminates: merge the held
/// wakes into the ingress set and continue at `merged` when anything is held,
/// otherwise continue at `none`. Without held publications in `module` this
/// is a plain branch to `none`.
void emitNBAHeldWakeMerge(mlir::OpBuilder &builder, mlir::Location loc,
                          mlir::ModuleOp module, mlir::Block *merged,
                          mlir::ValueRange mergedOperands, mlir::Block *none,
                          mlir::ValueRange noneOperands);
/// Calls the runtime for the observers that a publishing NBA barrier serves:
/// after an ordered record, or, with `last`, after the whole barrier. Returns
/// the status. Only a design with `toVPI` links the VPI capture. `next` is the
/// index of the queue record that commits next, null where none does.
mlir::Value emitNBACommitCapture(mlir::OpBuilder &builder, mlir::Location loc,
                                 mlir::ModuleOp module,
                                 mlir::Value runtimeContext, bool toVPI,
                                 bool last, mlir::Value next = {});
/// Merge held wakes before every return of `function`, a generated entry the
/// runtime calls. The held set is then empty whenever the runtime runs, so its
/// own NBA regions and region checks see every wake.
void releaseNBAHeldWakesBeforeReturns(mlir::LLVM::LLVMFuncOp function);
/// Create the step evidence globals unless they exist: a zero byte and, for a
/// nonzero `taintWords`, a zeroed array of that many root-bit words.
void materializeEvalStepFourStateGlobals(mlir::ModuleOp module,
                                         uint64_t taintWords);
inline constexpr auto evalRuntimeNBARequiredAttr =
    ::talos::schedule::Field::EvalRuntimeNbaRequired;
inline constexpr auto evalRuntimeNBAFallbackAttr =
    ::talos::schedule::Field::EvalRuntimeNbaFallback;

enum class NativeReturnLowering {
  None,
  Preserve,
  SuccessStatus,
};

enum class NativeCallResultLowering {
  Preserve,
  ConvertProcessTypes,
};

struct SignedI64Index {
  mlir::Value value;
  mlir::Value representable;
};

// Generated activations and their cold copies have no executing process.
// A cold declaration by itself says nothing about this permission.
inline bool isEvalInline(NativeRuntimeEntry entry) {
  auto effects = getNativeRuntimeEffects(entry);
  return (effects &
          (native_runtime::EvalInline | native_runtime::ObservesThread)) ==
         native_runtime::EvalInline;
}

struct NativeStateLayout : analysis::NativeStateLayoutAnalysis {
  std::shared_ptr<const PackedStorageLayout> packedStorage;
  llvm::DenseSet<uint32_t> directHandles;
  llvm::DenseSet<uint32_t> guardedHandles;

  /// The same root permission for planning and for both fixed and
  /// variable selections in the state-plane lowering (10.6.2, 11.5.1).
  bool canAddress(uint32_t id, bool allowGuarded) const {
    return directHandles.contains(id) ||
           (allowGuarded && guardedHandles.contains(id));
  }

  llvm::DenseSet<uint32_t> nbaHandles;
  llvm::DenseSet<uint32_t> genericNBAHoldRoots;
  struct NBAHoldTarget {
    uint64_t handle, width;
  };
  llvm::DenseMap<uint64_t, NBAHoldTarget> genericNBAHoldTargets;
  llvm::DenseSet<uint32_t> transitionHandles;
  // Inferred waveform, source domain, and update cadence, independent of
  // calendar ownership. Tick-driven signals need not have periodic waveforms.
  analysis::ClockInferenceResult clockFacts;
  bool hasClockTickBound(uint32_t state, uint64_t bit) const {
    return clockFacts.waveforms.lookup({state, bit}).hasTickBound();
  }
  bool transitionHandlesExact = false;
  bool directContinuous = false;
  bool retainContinuousHistory = true;
  // A closed two-state design with no external writers or force/release
  // can specialize frame stores while preserving source-ordered wakes.
  bool closedTwoStateFrameStores = false;
  // A read subscriber can change the publication route of a store. With
  // no language override or sampled observer, proven static-root reads retain
  // their direct addressing proof on either route.
  bool directSubscriberReads = false;
  // The same proof for a load that runs only as a process activation, such as
  // a load in a fused Observed resume, when language observers exist. An
  // observer evaluates in its own scoped publication view; no process
  // activation runs inside one. Holds only under --vpi=read.
  bool directActivationReads = false;
  // The roots some schedule.known.roots gate tests, by static handle ID,
  // mapped to their bit of the generated unknown summary, or `twoStateRoot`
  // for a root without an unknown plane. Bits follow the first test of each
  // root, so the roots one gate tests share summary words.
  static constexpr uint32_t twoStateRoot = UINT32_MAX;
  llvm::DenseMap<uint32_t, uint32_t> unknownSummaryBits;
  llvm::SmallVector<uint32_t> unknownSummaryRoots;
  // By summary bit: the root's steady pattern as absolute (offset, width)
  // pairs. A clear bit means the root's unknown plane holds X/Z exactly in
  // them.
  llvm::SmallVector<llvm::SmallVector<uint64_t, 0>> unknownSummaryPatterns;
  // The known.roots gates, each with its rescan backoff state
  // (schedule.native.known_gate).
  uint32_t unknownSummaryGates = 0;
  // By static handle ID: a root's `simulation.steady_unknown` bits, as
  // (offset, width) pairs within the root. A value-only read of the root
  // loads them as a constant X.
  llvm::DenseMap<uint32_t, llvm::SmallVector<std::pair<uint64_t, uint64_t>, 2>>
      steadyUnknown;
  /// The unknown plane a value-only read of `width` bits at `offset` within
  /// root `handle` observes.
  llvm::APInt getSteadyUnknown(uint32_t handle, uint64_t offset,
                               unsigned width) const {
    llvm::APInt mask(width, 0);
    auto found = steadyUnknown.find(handle);
    if (found == steadyUnknown.end())
      return mask;
    for (auto [low, bits] : found->second) {
      uint64_t begin = std::max(low, offset);
      uint64_t end = std::min(low + bits, offset + width);
      if (begin < end)
        mask.setBits(begin - offset, end - offset);
    }
    return mask;
  }
  uint64_t getUnknownSummaryPatternCount() const {
    uint64_t count = 0;
    for (const auto &ranges : unknownSummaryPatterns)
      count += ranges.size() / 2;
    return count;
  }
};

inline constexpr llvm::StringLiteral unknownSummaryName =
    "__talos_state_unknown_summary_v1";
inline constexpr llvm::StringLiteral unknownSummaryRootsName =
    "__talos_state_unknown_summary_roots_v1";
inline constexpr llvm::StringLiteral unknownSummaryPatternsName =
    "__talos_state_unknown_summary_patterns_v1";
inline constexpr llvm::StringLiteral unknownSummaryBackoffName =
    "__talos_state_unknown_summary_backoff_v1";

/// Loads of fixed ranges proved to run only as a process activation
/// (directActivationReads) under an installed generated plan, with the layout
/// they read through.
struct NativeActivationReads {
  const NativeStateLayout *layout = nullptr;
  llvm::DenseSet<mlir::Operation *> operations;
  /// The layout for `operation`, or null when it keeps the ordinary one.
  const NativeStateLayout *lookup(mlir::Operation *operation) const {
    return layout && operations.contains(operation) ? layout : nullptr;
  }
};

struct DirectStaticStateRange {
  uint64_t offset;
  uint64_t localOffset;
  uint32_t staticID;
  bool guarded;
  unsigned containerWidth = 0;
  std::optional<PackedAccessUnit> accessUnit{};
};

struct NativeStateAccessInfo {
  uint32_t root;
  bool inBounds;
  // A typed element is contained whenever its enclosing index guards pass.
  bool wholeOrInvalid;
  std::optional<PackedAccessUnit> accessUnit;
};

/// With --debug-check-wakeups, records in the function of `block` that it
/// stores `root` without a report.
void noteUnreportedStore(mlir::Block *block, uint32_t root);

bool emitUnwatchedFrameStore(mlir::ConversionPatternRewriter &rewriter,
                             mlir::Location location, mlir::Value handle,
                             mlir::Value value, const NativeStateLayout *layout,
                             const NativeStateAccessInfo *access,
                             bool continuous);
bool emitDirectDynamicPackedStore(
    mlir::ConversionPatternRewriter &rewriter, mlir::Location location,
    mlir::Value handle, mlir::Value value, mlir::Value unknown,
    const NativeStateLayout *layout, bool assumeClean, bool continuous,
    bool logicValue, bool twoState, schedule::SourceOwnerAttr sourceOwner,
    const NativeStateAccessInfo *access = nullptr, bool nbaEquivalent = false);
bool emitDirectDynamicBulkStore(
    mlir::ConversionPatternRewriter &rewriter, mlir::Location location,
    mlir::Value handle, mlir::Value valueBuffer, mlir::Value unknownBuffer,
    unsigned width, const NativeStateLayout *layout, bool assumeClean,
    bool continuous, bool logicValue, bool twoState,
    schedule::SourceOwnerAttr sourceOwner,
    const NativeStateAccessInfo *access = nullptr, bool nbaEquivalent = false,
    bool unwatchedPrivate = false);

/// Compiler-side field indices for talos_rt_native_schedule_plan. Keep all
/// LLVM literal construction and aggregate access tied to one named layout.
enum class NativeSchedulePlanField : int64_t {
  Size = 0,
  GraphLayoutChecksum,
  MutableState,
  MutableStateSize,
  ActorCapacity,
  Flags,
  StateValue,
  StateUnknown,
  StateBitCount,
  Bind,
  Run,
  FallbackSnapshot,
  NBARoots,
  NBARootCount,
  Reserved0,
  NBASites,
  NBASiteCount,
  FanoutEntries,
  FanoutEntryCount,
  ActorRoots,
  ActorRootCount,
  NBACommit,
  SpecializationFast,
  NBADirtyRoots,
  NBADirtyWordCount,
  Reserved1,
  NBADirtySummary,
  NBADirtySummaryWordCount,
  Reserved2,
  ClockKernels,
  ClockKernelCount,
  Reserved3,
  MergedFragments,
  MergedFragmentCount,
  TimeslotCoordinator,
  PromotionInvalidate,
  PromotionReady,
  PromotionInvalidateRange,
  PromotionRecheckRange,
  NBAOrderedCount,
  NBAOrderedBridge,
  RuntimeYield,
  NBAHandOver,
  NBACompleteCaptures,
  NBAQueuedRoots,
  WatchedRanges,
  WatchedRangeCount,
  UnreportedWrites,
  UnreportedWriteCount,
  NBAGeneratedRoots,
  Count,
};

mlir::LogicalResult
materializeNativePromotionRangeIndex(mlir::ModuleOp module,
                                     uint64_t bucketMinEntries = 4096);
mlir::LogicalResult materializeNativePromotionWrites(mlir::ModuleOp module);
bool materializeNativeGroupDataflow(mlir::LLVM::LLVMFuncOp function,
                                    uint64_t budget);
/// Refine a rejected collapsed group into ordered children. Leaves keep their
/// source activation identities; parents own no additional ready/proof state.
/// Returns original/candidate pairs, or an empty vector without changing the
/// original executor when the single-entry activation boundaries are unproved.
mlir::SmallVector<mlir::LLVM::LLVMFuncOp>
splitNativeEvalGroup(mlir::LLVM::LLVMFuncOp original,
                     mlir::LLVM::LLVMFuncOp candidate,
                     mlir::SymbolTable &symbols, uint64_t &budget);

mlir::LLVM::LLVMStructType
getNativeSchedulePlanLLVMType(mlir::MLIRContext *context);
uint64_t getNativeSchedulePlanSize(const llvm::DataLayout &dataLayout);
/// The target size of talos_rt_native_owner_revocation.
uint64_t getNativeOwnerRevocationSize(const llvm::DataLayout &dataLayout);

using ReferenceArgumentMap =
    llvm::DenseMap<mlir::Operation *, mlir::SmallVector<unsigned>>;

bool alignUp(uint64_t value, uint64_t alignment, uint64_t &result);
bool containsLogic(mlir::Type type);
std::optional<unsigned> nativeStateWidth(mlir::Type type);
mlir::Type convertProcessType(mlir::Type type, mlir::MLIRContext *context);
mlir::SmallVector<mlir::Value> flatten(mlir::ArrayRef<mlir::ValueRange> ranges);
mlir::Value llvmConstant(mlir::OpBuilder &builder, mlir::Location location,
                         mlir::Type type, uint64_t value);
mlir::Value entryAlloca(mlir::OpBuilder &builder, mlir::Location location,
                        mlir::Type elementType, uint64_t count,
                        unsigned alignment);
/// The address of `plane`, a storage plane of a value of the simulation type
/// `type`, for a runtime call that reads it: a new slot for an integer, and the
/// memory of an aggregate or of a packed value itself.
mlir::Value getPlaneAddress(mlir::OpBuilder &builder, mlir::Location location,
                            mlir::Type type, mlir::Value plane,
                            unsigned alignment);
/// An entry-block buffer whose contents live only from the insertion point to
/// the matching endTemporary. A large body has thousands of runtime-call
/// buffers; lifetime markers let LLVM color them into a few stack slots.
mlir::Value beginTemporary(mlir::OpBuilder &builder, mlir::Location location,
                           mlir::Type elementType, unsigned alignment);
/// The words the runtime reads to fill the events or strings that `operation`,
/// an aggregate.create_events or aggregate.create_strings, creates.
llvm::SmallVector<uint64_t> getAggregateMemberTable(mlir::Operation *operation);
/// Create them in the value plane `plane`, an integer or the address of a wide
/// aggregate's, and return the plane.
mlir::Value createAggregateMembers(mlir::ConversionPatternRewriter &rewriter,
                                   mlir::Operation *operation,
                                   mlir::Value plane);
void endTemporary(mlir::OpBuilder &builder, mlir::Location location,
                  mlir::Value storage);
/// The address `offset` bytes past `base`: a byte GEP, or a state window
/// address past a typed state-plane pointer.
mlir::Value byteGEP(mlir::OpBuilder &builder, mlir::Location location,
                    mlir::Value base, uint64_t offset);
mlir::Value elementGEP(mlir::OpBuilder &builder, mlir::Location location,
                       mlir::Value base, mlir::Type elementType,
                       uint64_t index);
mlir::Value fieldGEP(mlir::OpBuilder &builder, mlir::Location location,
                     mlir::Value base, mlir::Type structureType,
                     uint32_t field);
mlir::Value loadAt(mlir::OpBuilder &builder, mlir::Location location,
                   mlir::Value base, uint64_t offset, mlir::Type type,
                   unsigned alignment);
void storeAt(mlir::OpBuilder &builder, mlir::Location location,
             mlir::Value base, uint64_t offset, mlir::Value value,
             unsigned alignment);
mlir::Value loadAt(mlir::OpBuilder &builder, mlir::Location location,
                   mlir::Value base, ProcessInstanceField field,
                   mlir::Type type, unsigned alignment);
void storeAt(mlir::OpBuilder &builder, mlir::Location location,
             mlir::Value base, ProcessInstanceField field, mlir::Value value,
             unsigned alignment);
mlir::Value loadAt(mlir::OpBuilder &builder, mlir::Location location,
                   mlir::Value base, FragmentActionField field, mlir::Type type,
                   unsigned alignment);
void storeAt(mlir::OpBuilder &builder, mlir::Location location,
             mlir::Value base, FragmentActionField field, mlir::Value value,
             unsigned alignment);
mlir::Value castIntegerWidth(mlir::OpBuilder &builder, mlir::Location location,
                             mlir::Value value, mlir::Type target);
mlir::Value asI64(mlir::OpBuilder &builder, mlir::Location location,
                  mlir::Value value);
mlir::Value resizeNativeInteger(mlir::OpBuilder &builder,
                                mlir::Location location, mlir::Value value,
                                mlir::IntegerType result,
                                bool isSigned = false);
SignedI64Index resizeSignedIndexToI64(mlir::OpBuilder &builder,
                                      mlir::Location location,
                                      mlir::Value source);
mlir::Value insertValue(mlir::OpBuilder &builder, mlir::Location location,
                        mlir::Value aggregate, mlir::Value element,
                        int64_t index);
mlir::Value insertValue(mlir::OpBuilder &builder, mlir::Location location,
                        mlir::Value aggregate, mlir::Value element,
                        NativeSchedulePlanField field);
void emitNativeStateRetain(mlir::OpBuilder &builder, mlir::Location location,
                           mlir::Value handle);
void emitNativeStateRelease(mlir::OpBuilder &builder, mlir::Location location,
                            mlir::Value handle, bool ownerReference);
/// Check a runtime status. `callerKill`: the status may report that a callee
/// killed the calling process (IEEE 1800-2023 9.7).
mlir::Operation *reportManagedStatus(mlir::OpBuilder &builder,
                                     mlir::Location location,
                                     mlir::Value context, mlir::Value status,
                                     bool callerKill = false);
/// IEEE 1800-2023 18.14.1 initialization RNG binding; returns the activation
/// token.
mlir::Value emitRandomInitializationEnter(mlir::OpBuilder &builder,
                                          mlir::Location location,
                                          mlir::Value context, uint64_t scope);
void emitRandomInitializationLeave(mlir::OpBuilder &builder,
                                   mlir::Location location, mlir::Value context,
                                   mlir::Value activation);
/// Moves each initialization binding that encloses exactly one spawn onto
/// that spawn as native.initialization_scope, and drops empty bindings.
void foldNativeSpawnInitializationScopes(mlir::ModuleOp module);
mlir::Value managedObjectPointer(mlir::OpBuilder &builder,
                                 mlir::Location location, mlir::Value handle);
mlir::Value managedObjectHandle(mlir::OpBuilder &builder,
                                mlir::Location location, mlir::Value object);
mlir::Value managedContext(mlir::OpBuilder &builder, mlir::Location location);
std::pair<mlir::Value, mlir::Value>
managedContextAndLane(mlir::OpBuilder &builder, mlir::Location location);
mlir::Value makeNativeAssocKey(mlir::OpBuilder &builder,
                               mlir::Location location,
                               sim::AssocArrayType array,
                               mlir::ValueRange values);
/// The byte global holding the equality plan of element key type `typeID`.
std::string getArrayUniqueKeyPlanGlobalName(uint64_t typeID);
std::string getAssocKeyPlanGlobalName(uint64_t typeID);
/// The bytes of one plane of a value of `type` as the runtime stores it in a
/// container, or 0 if it cannot hold one.
uint64_t getStoredValueSize(mlir::Type type);
/// The byte global with the plan by which %p prints elements of the fixed array
/// type `typeID`.
std::string getElementPatternGlobalName(uint64_t typeID);
mlir::Value zeroNativeValue(mlir::OpBuilder &builder, mlir::Location location,
                            mlir::Type type);

std::string managedClassDescriptorName(mlir::SymbolRefAttr className);
std::string managedMethodThunkName(llvm::StringRef methodName);
std::string managedSynchronousMethodThunkName(llvm::StringRef methodName);
mlir::LogicalResult prepareNativeSynchronousTaskCalls(mlir::ModuleOp module);
std::string managedTypedMethodName(llvm::StringRef methodName);
mlir::LLVM::LLVMStructType
managedClassDescriptorType(mlir::MLIRContext *context);
mlir::FailureOr<llvm::StringMap<std::string>>
materializeNativeMethodTables(mlir::ModuleOp module,
                              mlir::ArrayRef<sim::SimClassDeclOp> classes,
                              const analysis::ClassDispatchAnalysis &dispatch);
mlir::LogicalResult
materializeTypedNativeMethodEntries(mlir::ModuleOp module,
                                    const llvm::DataLayout &dataLayout);
mlir::LLVM::GlobalOp makeByteArrayGlobal(mlir::ModuleOp module,
                                         mlir::Location location,
                                         llvm::StringRef name,
                                         llvm::StringRef bytes);
mlir::LLVM::GlobalOp makeConstantGlobal(
    mlir::ModuleOp module, mlir::Location location, mlir::Type type,
    llvm::StringRef name, mlir::LLVM::Linkage linkage, uint64_t alignment,
    llvm::function_ref<mlir::Value(mlir::OpBuilder &)> initializer);
/// A constant global initialized by an attribute. Pointer-free tables use
/// this form: translation builds the same ConstantDataArray/ConstantStruct an
/// insertvalue chain folds to, without one operation per field.
mlir::LLVM::GlobalOp makeConstantGlobal(mlir::ModuleOp module,
                                        mlir::Location location,
                                        mlir::Type type, llvm::StringRef name,
                                        mlir::LLVM::Linkage linkage,
                                        uint64_t alignment,
                                        mlir::Attribute value);
/// Emits the constant SAIF observation and cell tables and their registration
/// calls into the generated main (IEEE 1801-2018 Annex I).
mlir::LogicalResult materializeSAIFRegistration(
    mlir::ModuleOp module, mlir::OpBuilder &builder, mlir::Value runtimeContext,
    const NativeStateLayout &stateLayout, int64_t precisionFs);
/// The initializer attribute of a struct whose fields are all integers, one
/// value per field (truncated to the field's width).
mlir::ArrayAttr integerStructAttr(mlir::LLVM::LLVMStructType type,
                                  llvm::ArrayRef<uint64_t> values);
/// The initializer attribute of an array of `elementType` integers.
mlir::DenseElementsAttr integerArrayAttr(mlir::IntegerType elementType,
                                         llvm::ArrayRef<uint64_t> values);

/// The function `name` in `module`, or a new declaration of it at the start of
/// the module: a generated helper or a DPI import. Native runtime entries are
/// declared with declareNativeRuntime instead.
mlir::LLVM::LLVMFuncOp
getOrDeclareGeneratedFunction(mlir::ModuleOp module, llvm::StringRef name,
                              mlir::Type result,
                              mlir::ArrayRef<mlir::Type> arguments);
/// Defines the function `name` as a copy of `source`, in place of a
/// declaration callers already reference, and returns it; a function already
/// defined is returned as it is. NBA barrier variants are defined this way.
mlir::LLVM::LLVMFuncOp defineNBABarrierVariant(mlir::ModuleOp module,
                                               mlir::LLVM::LLVMFuncOp source,
                                               llvm::StringRef name);

/// Materialize the checkpoint handoff tuple referenced by Eval checkpoint
/// wrappers. Safe to call from both wrapper and accepted-plan construction.
mlir::LogicalResult
materializeEvalCheckpointHandoffGlobals(mlir::ModuleOp module);

/// Preserve the stable semantic native-partition boundary while replacing or
/// outlining executable functions during native lowering.
void copyNativePartition(mlir::Operation *source, mlir::Operation *target);

/// Build the link-complete physical partition manifest after every native
/// function, helper, and global has been materialized.
struct NativePhysicalPartitions;
mlir::FailureOr<std::shared_ptr<NativePhysicalPartitions>>
prepareNativePartitionManifest(mlir::ModuleOp module,
                               mlir::AnalysisManager manager);
std::unique_ptr<mlir::Pass> createInventoryNativeFunctionSymbolsPass();
mlir::LogicalResult
publishNativePartitionManifest(mlir::ModuleOp module,
                               const NativePhysicalPartitions &inventory);

/// Read the 2-state parts of a value of `type` out of a wider 4-state value: an
/// X or Z bit reads as 0, or, with `keepValue`, as its value bit (see
/// holdsUnionTag).
void readTwoStateParts(mlir::OpBuilder &builder, mlir::Location location,
                       mlir::Type type, bool keepValue,
                       llvm::SmallVectorImpl<mlir::Value> &planes);

mlir::LogicalResult lowerNativeDPICalls(mlir::Operation *root);
/// Callers batching many bodies pass one `symbols` cache: batching creates
/// only capture and table globals, never the spawn helpers it looks up.
void materializeNativeSpawnBatches(
    mlir::Operation *root, mlir::SymbolTableCollection *symbols = nullptr);
mlir::LogicalResult
lowerNativeFunctionBody(mlir::Operation *root,
                        NativeReturnLowering returnLowering,
                        NativeCallResultLowering callResultLowering);
mlir::LogicalResult
threadProcessStateThroughCFG(talos::sim::SimFuncOp function,
                             bool singleValuedArguments = false);
mlir::LogicalResult threadRuntimeStatuses(mlir::ModuleOp module,
                                          mlir::AnalysisManager manager);
void populateNativeManagedRootToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns);
void emitManagedRootRangePop(mlir::OpBuilder &builder, mlir::Location location,
                             mlir::Operation *scope);
/// The scope's managed-root range record, if it has one: the record its
/// schedule.gc.root_range.push and .pop operations name. Callers popping at
/// many exits look it up once and pass it to the overload below.
mlir::Value findManagedRootRangeRecord(mlir::Operation *scope);
void emitManagedRootRangePop(mlir::OpBuilder &builder, mlir::Location location,
                             mlir::Operation *scope, mlir::Value record);
mlir::LogicalResult materializeDPIThunks(mlir::ModuleOp module);
mlir::LogicalResult materializeDPIExportWrappers(mlir::ModuleOp module);
mlir::LogicalResult materializeNativeDPIExportThunks(mlir::ModuleOp module);
class LocalStorageLowering;
/// Immutable class metadata resolved once before parallel function conversion.
/// Operation keys survive until their corresponding conversion pattern runs.
struct NativeClassLowering {
  struct Dispatch {
    uint64_t ownerID = 0;
    uint64_t interfaceOrdinal = 0;
    bool isInterface = false;
    std::optional<std::pair<uint32_t, uint32_t>> vtablePath;
    /// The method may kill the process that called it (IEEE 1800-2023 9.7).
    bool mayKillCaller = false;
  };
  llvm::DenseMap<mlir::Operation *, uint64_t> fieldOffsets;
  llvm::DenseMap<mlir::Operation *, Dispatch> dispatches;
};
mlir::FailureOr<NativeClassLowering>
collectNativeClassLowering(mlir::ModuleOp module);
void populateManagedToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DataLayout &dataLayout, uint64_t stateBitCount,
    const NativeClassLowering &classes,
    const llvm::DenseMap<mlir::Operation *, uint64_t> &sampledOffsets,
    const llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
        &privateQueueAccesses,
    const llvm::DenseMap<mlir::Operation *, mlir::IntegerAttr>
        &covergroupSchemaTypes,
    const LocalStorageLowering *locals);
void populateManagedStringToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter);
void populateManagedContainerToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DataLayout &dataLayout,
    const llvm::DenseMap<mlir::Operation *, uint64_t> &sampledOffsets,
    const llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
        &privateQueueAccesses,
    const LocalStorageLowering *locals);
void populateManagedAssociativeToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const LocalStorageLowering *locals);
void populateManagedCoverageToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DataLayout &dataLayout, uint64_t stateBitCount,
    const llvm::DenseMap<mlir::Operation *, mlir::IntegerAttr> &schemaTypes);
void populateManagedReferenceToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DataLayout &dataLayout, uint64_t stateBitCount,
    const LocalStorageLowering *locals);
/// Turn reads and writes of one member or element of a wide aggregate property
/// that load and store the whole property into managed.element_load and
/// managed.element_store.
void fuseManagedElementAccesses(mlir::ModuleOp module);
void populateManagedElementAccessPatterns(mlir::RewritePatternSet &patterns,
                                          mlir::TypeConverter &converter,
                                          const llvm::DataLayout &dataLayout,
                                          const LocalStorageLowering *locals);
/// Whether `operation` may write or collect the managed heap.
bool mayChangeHeap(mlir::Operation *operation);
/// Whether a property of `type` holds no managed word.
bool holdsNoManagedWord(mlir::Type type);
/// The address of a property, after a check of the object handle.
mlir::Value checkedFieldAddress(mlir::ConversionPatternRewriter &rewriter,
                                mlir::Location location, mlir::Value object,
                                mlir::Value byteOffset);
/// Whether the runtime must see the writes of the object's properties: a watch
/// or an override of one exists.
mlir::Value loadWriteHooks(mlir::ConversionPatternRewriter &rewriter,
                           mlir::Location location, mlir::Value object);
/// The bit position one element of a fixed array occupies in its flat storage
/// planes, and whether the index names an element at all: an out-of-range or
/// unknown index reads the element default and writes nothing (IEEE 1800-2023
/// 7.4.5). An invalid index has the offset of the first element.
struct DynamicArrayAddress {
  mlir::Value valid;
  mlir::Value offset;
  unsigned elementWidth;
  uint64_t elementSpan;
  mlir::Type elementType;
};
std::optional<DynamicArrayAddress>
lowerDynamicArrayAddress(mlir::ConversionPatternRewriter &rewriter,
                         mlir::Location location, mlir::Type array,
                         mlir::ValueRange indexPlanes);
/// A storage plane of a real element, and the element from it.
mlir::Value toStoragePlane(mlir::ConversionPatternRewriter &rewriter,
                           mlir::Location location, mlir::Value value);
mlir::Value fromStoragePlane(mlir::ConversionPatternRewriter &rewriter,
                             mlir::Location location, mlir::Type elementType,
                             mlir::Value plane);
void populateAggregateToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    bool experimentalTwoState = false);
void populateControlToLLVMConversionPatterns(mlir::RewritePatternSet &patterns,
                                             mlir::TypeConverter &converter);
/// Function signature conversion appends to `zeroUnknownPlanes` the
/// converted block arguments that carry the unknown plane of a value proven
/// two-state; they are zero once conversion has remapped every use.
void populateFunctionTypeConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DenseSet<mlir::Value> &twoStateValues,
    llvm::SmallVectorImpl<mlir::Value> *zeroUnknownPlanes);
void populateEventToLLVMConversionPatterns(mlir::RewritePatternSet &patterns,
                                           mlir::TypeConverter &converter);
void populateSuspensionTypeConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DenseMap<mlir::Operation *, mlir::IntegerAttr> &observerIds);
void populateNativeHandleConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const llvm::DenseMap<uint64_t, uint64_t> &storageHandles,
    const llvm::DenseMap<uint64_t, uint64_t> &netHandles,
    const llvm::DenseMap<uint64_t, uint64_t> &driverHandles,
    const LocalStorageLowering *locals = nullptr,
    const llvm::DenseSet<mlir::Operation *> *inBoundsSelections = nullptr);
void populateOverrideToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    uint64_t stateBitCount, const llvm::DataLayout &dataLayout);
void populateReferenceLifetimeToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter);
void populateSchedulerToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter);
void populateKnownRootsToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const NativeStateLayout &layout);
void populateStateReadWriteToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    uint64_t stateBitCount, const NativeStateLayout *directLayout,
    bool experimentalTwoState,
    const llvm::DenseMap<mlir::Operation *, NativeStateAccessInfo>
        &stateAccesses,
    const LocalStorageLowering *locals = nullptr,
    const NativeStateLayout *layout = nullptr,
    const NativeActivationReads *activationReads = nullptr,
    const llvm::DenseSet<uint64_t> *combinationalCodeUnits = nullptr,
    const llvm::DenseSet<mlir::Operation *> *unwatchedPrivateStores = nullptr);
llvm::DenseSet<mlir::Operation *>
collectUnwatchedPrivateStores(llvm::ArrayRef<mlir::Operation *> functions);
void elideFreshConstructorStores(mlir::ModuleOp module);
void specializePrivateClassFields(mlir::ModuleOp module);
void materializeSmallValueTables(mlir::ModuleOp module);
struct SharedDriverResolverTable;
void annotateStaticDriverNets(mlir::ModuleOp module,
                              const NativeStateLayout &layout);
std::shared_ptr<const SharedDriverResolverTable>
prepareSharedDriverResolvers(mlir::ModuleOp module,
                             const NativeStateLayout &layout,
                             const NativeStateLayout *cleanLayout);
/// Without `directState`, driver contributions go through the runtime state
/// ABI even when capture specialization made the handle a constant (see the
/// caller of lowerPackedSimulationOperations).
void populateDriverToLLVMConversionPatterns(
    mlir::RewritePatternSet &patterns, mlir::TypeConverter &converter,
    const NativeStateLayout &layout, const NativeStateLayout &originalLayout,
    bool directState,
    std::shared_ptr<const SharedDriverResolverTable> sharedResolvers = nullptr);
void materializeNativeSchedulerGlobals(mlir::ModuleOp module);
void markLikelyTrue(mlir::cf::CondBranchOp branch);
/// Marks `branch` as one that almost never takes its true arm.
void markLikelyFalse(mlir::cf::CondBranchOp branch);
/// Whether `branch` directly follows the `schedule.known.roots` test that is
/// its condition and the test's only use, so the test lowers as branches to
/// the two successors.
bool branchesOnKnownRoots(mlir::cf::CondBranchOp branch);
mlir::Value staticSpecializationGuard(mlir::ConversionPatternRewriter &rewriter,
                                      mlir::Location location,
                                      uint32_t staticID, uint32_t flags);
mlir::Value
staticNBASpecializationGuard(mlir::ConversionPatternRewriter &rewriter,
                             mlir::Location location, uint32_t rootIndex,
                             bool guardedVisibility = false);
std::optional<DirectStaticStateRange>
resolveDirectStaticStateRange(mlir::Value handle, unsigned width,
                              const NativeStateLayout *layout);
mlir::Value getIncomingHandleOperand(
    mlir::BlockArgument argument, mlir::SuccessorOperands operands,
    const mlir::TypeConverter *converter = nullptr);
std::optional<uint64_t> resolveCFGConstantInteger(mlir::Value value);
// Load a finite selection of certified static handles, or return null without
// emitting loads. A conversion caller remaps incoming CFG values. isKnownZero
// tells whether the plane is zero in a range of state bits, given its offset
// and width; the result is zero without a load where that holds for each leaf.
// A fixed projection is checked against every leaf and the handle offset ABI.
mlir::Value tryLoadSelectedStaticStatePlane(
    mlir::OpBuilder &builder, mlir::Location location, mlir::Value handle,
    mlir::IntegerType resultType, schedule::StatePlane plane,
    const NativeStateLayout *directLayout, bool assumeClean,
    llvm::function_ref<bool(uint64_t, uint64_t)> isKnownZero = nullptr,
    llvm::function_ref<mlir::Value(mlir::Value)> remap = {},
    uint64_t additionalOffset = 0,
    const mlir::TypeConverter *converter = nullptr);
mlir::Value loadStatePlane(mlir::ConversionPatternRewriter &rewriter,
                           const mlir::TypeConverter &converter,
                           mlir::Location location, mlir::Value handle,
                           mlir::IntegerType resultType,
                           schedule::StatePlane plane, bool unknownFallback,
                           uint64_t stateBitCount,
                           const NativeStateLayout *directLayout = nullptr,
                           mlir::Value guardedPermission = {},
                           bool assumeClean = false,
                           const NativeStateAccessInfo *access = nullptr);
/// Store `input` into `statePlane` at the fixed plane bit offset `bitOffset`
/// of a direct root, merging it with the neighboring bits of its bytes unless
/// it fills them (or its access unit). With `trackChange`, returns whether the
/// stored bits changed; otherwise false.
mlir::Value storeDirectPackedPlane(mlir::OpBuilder &builder,
                                   mlir::Location location, mlir::Value input,
                                   schedule::StatePlane statePlane,
                                   uint64_t bitOffset, bool trackChange,
                                   unsigned containerWidth = 0,
                                   std::optional<PackedAccessUnit> unit = {});
mlir::Value storeStatePlane(mlir::ConversionPatternRewriter &rewriter,
                            mlir::Location location, mlir::Value handle,
                            mlir::Value input, schedule::StatePlane plane,
                            uint64_t stateBitCount,
                            const NativeStateLayout *directLayout = nullptr,
                            mlir::Value guardedPermission = {},
                            bool assumeClean = false, bool trackChange = true,
                            bool continuous = false);
/// Publishes a store's transition. With `storeOnChange`, the caller's plane
/// stores are emitted by this call: inside the changed path of the inline
/// change test (direct ranges up to 64 bits), or unconditionally first when
/// the transition goes through the runtime.
void notifySignal(
    mlir::ConversionPatternRewriter &builder, mlir::Location location,
    mlir::Value handle, uint64_t width, mlir::Value oldValue,
    mlir::Value oldUnknown, mlir::Value newValue, mlir::Value newUnknown,
    std::optional<DirectStaticStateRange> directRange = std::nullopt,
    schedule::SourceOwnerAttr sourceOwner = {}, bool nbaEquivalent = false,
    llvm::function_ref<void()> storeOnChange = {});
/// Use the compiler-owned closed state layout for eligible scalar publications.
void lowerRankedHandleTransitions(mlir::ModuleOp module,
                                  const NativeStateLayout &layout);
/// With `bytecodeLocal`, releases only private local storage, which native
/// lowering keeps on its stack, marking the allocations, the releases and
/// their edge blocks bytecode-only.
mlir::LogicalResult insertAutomaticOwnerReleases(talos::sim::SimFuncOp function,
                                                 bool bytecodeLocal = false);
mlir::LogicalResult
releaseNativeAutomaticState(mlir::ModuleOp module,
                            const ReferenceArgumentMap &referenceArguments);
void populateContextRuntimeToLLVMConversionPattern(
    mlir::RewritePatternSet &patterns, const mlir::TypeConverter &converter);
mlir::LogicalResult
materializeManagedMethodThunks(mlir::ModuleOp module,
                               const llvm::DataLayout &dataLayout);
mlir::LogicalResult materializeNativeObserverThunks(mlir::ModuleOp module);
mlir::Operation *getConvertedObserverBinding(mlir::Value value);
uint32_t getConvertedObserverCaptureCount(mlir::Operation *binding);
mlir::Operation::operand_range
getConvertedObserverCaptures(mlir::Operation *binding);
mlir::Operation::operand_range
getConvertedObserverDependencies(mlir::Operation *binding);
mlir::LogicalResult serializeComputedObserverRecord(
    mlir::Operation *operation, llvm::ArrayRef<mlir::Operation *> bindings,
    llvm::ArrayRef<mlir::ValueRange> initialPlanes,
    llvm::ArrayRef<int32_t> edges, llvm::ArrayRef<int32_t> conditionIndices,
    mlir::Value wait, uint64_t waitSize, mlir::OpBuilder &builder,
    mlir::SmallVectorImpl<mlir::Operation *> &observerBindings);
mlir::LogicalResult serializeComputedObserverWait(
    mlir::Operation *operation, mlir::Value wait, uint64_t waitSize,
    mlir::OpBuilder &builder,
    mlir::SmallVectorImpl<mlir::Operation *> &observerBindings);
mlir::LogicalResult serializeRuntimeWait(
    mlir::Operation *operation, mlir::Value wait, uint32_t kind, uint32_t count,
    mlir::OpBuilder &builder,
    mlir::SmallVectorImpl<mlir::Operation *> &observerBindings);
/// The wait-record flags serializeRuntimeWait stores for `operation`.
uint32_t runtimeWaitFlags(mlir::Operation *operation);
uint64_t stableProcessID(llvm::StringRef name);
/// Shares symbol resolution and callee verdicts across many processes.
struct UnmanagedNativeCache {
  mlir::SymbolTableCollection symbols;
  llvm::DenseMap<mlir::Operation *, bool> bodies;
};
/// Whether a process holds only scalar state and calls only unmanaged
/// functions, so its activations need no managed root scope. This reads
/// callee bodies: call it only where no function worker rewrites them.
bool isUnmanagedNativeProcess(sim::SimFuncOp function,
                              UnmanagedNativeCache &cache);
/// The same proof with every call treated as managed. It reads only
/// `function`, so a function-pass worker may use it.
bool isCallFreeUnmanagedNativeProcess(sim::SimFuncOp function);
mlir::LogicalResult makeProcessDescriptor(
    mlir::ModuleOp module, mlir::SymbolTable &embeddedSymbols,
    mlir::Location location, llvm::StringRef baseName, uint64_t stableID,
    const SimulationProcessFrameAnalysis &analysis,
    bool unmanagedNative = false, bool usesCoroutine = true,
    bool tableProcess = false, bool bytecodeFallbackOnly = false);
struct SampledManagedRootDemand {
  struct Property {
    uint64_t classID, offset, size;
  };
  llvm::SmallVector<Property> properties;
  bool hasSampledReadOps = false;
  llvm::DenseMap<uint64_t, uint32_t> byStorageOffset;
  uint32_t unknownMask = 0;
};
mlir::LogicalResult prepareManagedLowering(mlir::ModuleOp module,
                                           const llvm::DataLayout &dataLayout,
                                           SampledManagedRootDemand &demand);
mlir::LogicalResult
makeSchedulerMain(mlir::ModuleOp module, const NativeStateLayout &stateLayout,
                  bool useAOT, bool directEval, bool hasObserver,
                  const SampledManagedRootDemand &sampledManagedDemand);
void declareNativeRuntimeABI(mlir::ModuleOp module);
mlir::FailureOr<NativeStateLayout>
buildNativeStateLayout(mlir::ModuleOp module,
                       const llvm::DataLayout &dataLayout);
void materializeNativeStatePlanes(mlir::ModuleOp module,
                                  const NativeStateLayout &layout);
/// The generated --vpi=full delay-cell table (IEEE 1800-2023 38.32): the
/// state bit offset of each delay cell, the 2-state i64 state word holding one
/// active delay of a VPI-writable primitive or timing check, and the owner
/// records the generated main binds with talos_rt_v1_vpi_bind_delay_cells.
/// Neither exists without such an object, so a design without them lowers
/// exactly as before.
inline constexpr llvm::StringLiteral vpiDelayCellsGlobalName =
    "__talos_vpi_delay_cells";
inline constexpr llvm::StringLiteral vpiDelayCellOwnersGlobalName =
    "__talos_vpi_delay_cell_owners";
/// The generated --vpi=full gate-site table: the output drivers of each
/// VPI-writable gate without delays and the bytecode bodies that drive them,
/// which the generated main binds with talos_rt_v1_vpi_bind_gate_sites.
/// Neither exists without such a gate.
inline constexpr llvm::StringLiteral vpiGateSitesGlobalName =
    "__talos_vpi_gate_sites";
inline constexpr llvm::StringLiteral vpiGateFunctionsGlobalName =
    "__talos_vpi_gate_functions";
/// The state ranges each such body publishes before one of its site drives
/// in the same activation (VPIGateExposureAnalysis). Absent when no body has
/// any.
inline constexpr llvm::StringLiteral vpiGateExposuresGlobalName =
    "__talos_vpi_gate_exposures";
mlir::LogicalResult
materializeVPIDelayCells(mlir::ModuleOp module,
                         const NativeStateLayout &stateLayout);
void eliminateTwoStateUnknownPlane(mlir::ModuleOp module);
using NBAField = schedule::NBAAccumulatorField;
/// The byte offset of a generated NBA accumulator field in the record
/// layout: talos_rt_generated_nba_accumulator_256, or in a two-state
/// executable the same record without its X/Z field, which has no offset.
std::optional<uint64_t>
getNBAAccumulatorFieldOffset(schedule::NBAAccumulatorField field,
                             bool twoState);
/// The bytes of a generated NBA accumulator record in that layout.
uint64_t getNBAAccumulatorRecordBytes(bool twoState);
/// A typed access of word `word` of an NBA readiness index. With `root`, the
/// access is that root's own test or mark; with `canonicalCapture` too, the
/// root's capture is held where the runtime commits it.
schedule::NativeNBAIndexLoadOp
loadNBAIndex(mlir::OpBuilder &builder, mlir::Location location,
             schedule::NBAIndex index, uint64_t word,
             std::optional<uint32_t> root = std::nullopt,
             bool canonicalCapture = false);
schedule::NativeNBAIndexStoreOp
storeNBAIndex(mlir::OpBuilder &builder, mlir::Location location,
              mlir::Value value, schedule::NBAIndex index, uint64_t word,
              std::optional<uint32_t> root = std::nullopt,
              bool canonicalCapture = false);
/// Number the roots the module's known.roots gates test and materialize
/// their generated unknown summary, with the root records and ignored ranges
/// the runtime binds. Runs once the gates are final, before their lowering.
void assignUnknownSummary(mlir::ModuleOp module, NativeStateLayout &layout);
void materializeUnknownSummary(mlir::ModuleOp module,
                               const NativeStateLayout &layout);
/// Instrument every store into the generated unknown plane of a summarized
/// root to set the root's summary bit when it writes X or Z.
std::unique_ptr<mlir::Pass> createPublishNativeUnknownSummaryPass();
mlir::LogicalResult
prepareNativeUnknownSummaryPublication(mlir::ModuleOp module,
                                       mlir::AnalysisManager manager);

/// The direct calls of a function, and whether anything else refers to it.
struct PollCallers {
  llvm::SmallVector<mlir::LLVM::CallOp> calls;
  bool escapes = false;
};
/// Fills in the callers of the functions that `callers` names.
void collectPollCallers(mlir::ModuleOp module,
                        llvm::StringMap<PollCallers> &callers);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_PRIVATE_H
