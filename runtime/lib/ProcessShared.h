//===- ProcessShared.h - Process/scheduler internal linkage ----*- C++ -*-===//
//
// Declarations shared between the process/scheduler translation units that
// were split out of Process.cpp (ProcessAOT.cpp, ProcessNBA.cpp,
// ProcessNativeState.cpp).  Everything here has internal-to-libtalos_rt
// linkage; nothing is part of the public runtime ABI.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_PROCESSSHARED_H
#define TALOS_RUNTIME_LIB_PROCESSSHARED_H

#include "GeneratedNBAStorage.h"
#include "NativeWriterScope.h"
#include "ProcessContext.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "WakeupCheck.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

constexpr uint64_t kNativeLogicalProcessTag =
    TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;

extern std::mutex nativeScheduleRegistryMutex;
extern std::unordered_set<const void *> installedNativeScheduleStates;

class NativeAOTMutexScope {
public:
  explicit NativeAOTMutexScope(talos_rt_context *context)
      : previous(lockedNativeAOTContext), lock(context->mutex) {
    lockedNativeAOTContext = context;
  }
  NativeAOTMutexScope(const NativeAOTMutexScope &) = delete;
  NativeAOTMutexScope &operator=(const NativeAOTMutexScope &) = delete;
  ~NativeAOTMutexScope() { lockedNativeAOTContext = previous; }

private:
  talos_rt_context *previous;
  std::unique_lock<TalosContextMutex> lock;
};

class NativeAOTContextScope {
public:
  explicit NativeAOTContextScope(talos_rt_context *context)
      : previous(activeNativeAOTContext) {
    activeNativeAOTContext = context;
  }
  NativeAOTContextScope(const NativeAOTContextScope &) = delete;
  NativeAOTContextScope &operator=(const NativeAOTContextScope &) = delete;
  ~NativeAOTContextScope() { activeNativeAOTContext = previous; }

private:
  talos_rt_context *previous;
};

// Whether a VPI client can see a runtime publication or replay point. A
// write-capable client can mutate state between any two updates. A read-only
// client sees an update only through a cbValueChange delivery (IEEE 1800-2023
// 38.36.1, lrm-2023.txt:74046) or a lease that runs the slot region by region
// (cbNBASynch and the other observesRunningState reasons, 38.36.2,
// lrm-2023.txt:74356-74357). With neither, and no slot capture holding NBA
// events behind generated staging, no callback runs between the updates of a
// replay, so a shortcut that publishes the same final values to the same
// design waiters is exact. Without attached VPI runtime state this tests one
// field, as before.
bool talos_rt_vpi_client_may_observe_updates_unlocked(
    const talos_rt_context *context);
inline bool talos_rt_vpi_may_observe_updates_unlocked(
    const talos_rt_context *context) {
  return context->vpiState &&
         talos_rt_vpi_client_may_observe_updates_unlocked(context);
}

// An attached reader can register a future boundary without introducing
// work before this slot's NBA cut (4.4, 38.36.2). A scoped writer posts a
// current-time deadline when it actually publishes a value change. Check
// that deadline after each activation and before reusing a cut (38.36.1).
inline bool vpiQuietBeforeNBA(const talos_rt_context *context) {
  if (!context->vpiState)
    return true;
  if (!context->execution ||
      (context->execution->flags &
       (TALOS_RT_EXECUTION_VPI_READ | TALOS_RT_EXECUTION_VPI_WRITE)) !=
          TALOS_RT_EXECUTION_VPI_READ ||
      context->vpiObservationDemand ||
      (context->observedWriters && context->observedWriters->clockHandoff) ||
      context->vpiTimeCallbackActive ||
      (context->preponedSlotHooks &
       (kVPISignalSlotHook | kVPINextTimeSlotHook)))
    return false;
  auto future = [&](std::optional<uint64_t> deadline) {
    return !deadline || *deadline > context->schedulerTime;
  };
  return future(context->nextVPITimeCallback) &&
         future(context->nextVPISyncCallback);
}

/// Whether generated code may commit registers in a batch, and the runtime
/// deliver a change by the plan's rows, as far as the design tasks go. Each
/// live task has to have a proven wait, and the runtime has to read the planes
/// that generated code writes: then a commit asks the subscriptions of each
/// register that a task watches (IEEE 1800-2023 9.4.2). A plan with a calendar
/// of its own commits without the runtime, so no task may be queued there.
bool queuedDesignWaitsServed(const talos_rt_context *context);
inline __attribute__((always_inline)) bool
designWaitsServed(const talos_rt_context *context) {
  if (context->unprovenDesignTasks)
    return false;
  return context->scheduledDesignTasks.empty() ||
         queuedDesignWaitsServed(context);
}
/// Whether a design task is queued or running. A flag that generated code tests
/// in place of the whole environment may then not be raised: it would hide a
/// wait that begins later.
inline bool hasDesignTask(const talos_rt_context *context) {
  return !context->scheduledDesignTasks.empty() || context->runningDesignTasks;
}
/// A design task has come into the queue: the flags no longer hold.
void noteDesignTaskQueuedUnlocked(talos_rt_context *context);
/// A design task begins a wait, or `task` ends. The count follows.
void noteDesignWaitUnlocked(talos_rt_context *context,
                            ScheduledDesignTask &task,
                            talos_rt_suspend_kind kind,
                            const talos_rt_wait_record_v1 *record);
void noteDesignTaskEndUnlocked(talos_rt_context *context,
                               ScheduledDesignTask &task);

// A sufficient test for an installed runtime calendar to own static fanout.
// A publisher that already checked its shared planes, overrides and absence
// of runtime observers need only validate the remaining calendar state.
// A general caller also checks the forwarded assertion certificate: its
// reads at publication time remain valid under that plan (4.5, 9.4.2, 16.12).
template <bool UnobservedSharedSource>
inline bool cleanCalendarOwnsFanout(const talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !context->execution || context->nativeScheduleDeoptimized ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      !(plan->flags & (TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                       TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT)))
    return false;
  bool forwarded =
      plan->flags & TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS;
  if constexpr (!UnobservedSharedSource) {
    if (!forwarded || !context->stateValue.shared() ||
        !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS) ||
        context->vpiObservationDemand || context->exactEvents ||
        context->overridesActive() ||
        talos_rt_iff_reads_generated_state(context))
      return false;
  }
  return !context->nativeScheduleStopAtCleanBoundary &&
         !context->nativeScheduleExternalWritePending &&
         !context->nativeScheduleDirtyRootsPresent &&
         !(context->observedWriters &&
           context->observedWriters->clockHandoff) &&
         designWaitsServed(context) &&
         ((!context->activeComputedObserverWaiterCount &&
           !context->nativeDynamicSignalSubscriptions) ||
          (forwarded && context->nativeDynamicSignalSubscriptions ==
                            context->nativeComputedSignalSubscriptions));
}

inline bool isStaticControlAOT(const talos_rt_context *context) {
  return activeNativeAOTContext == context && context->nativeSchedulePlan &&
         (context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_STATIC_CONTROL) != 0;
}

//===----------------------------------------------------------------------===//
// Process frame bookkeeping (Process.cpp)
//===----------------------------------------------------------------------===//

void unregisterManagedFrameRoots(talos_rt_process_instance_v1 *instance);
/// Whether `instance` was created at its wait (TALOS_RT_SPAWN_STARTED) and
/// its body has not run yet.
bool hasPendingProcessStart(talos_rt_process_instance_v1 *instance);
/// Under signal diagnostics, counts an execution of a started (admitted)
/// owner's process body; an entry replay is not an activation.
void countStartedOwnerBodyActivation(talos_rt_process_instance_v1 *instance,
                                     talos_rt_context *context);
/// Before such an instance first executes in `tier`, runs the entry its
/// creation skipped. Afterwards the instance is exactly where its first
/// activation would have left it, or (TIME_ZERO) at its entry.
talos_rt_status replayPendingProcessStart(talos_rt_process_instance_v1 *instance,
                                          talos_rt_context *context,
                                          talos_rt_execution_tier tier);
void releaseOwnedNativeStates(talos_rt_context *context,
                              talos_rt_process_instance_v1 *instance);
/// Releases the references to automatic storage passed to an activation that
/// a disable or kill ends before it returns (IEEE 1800-2023 9.6.2, 9.7). An
/// activation that returns releases them itself.
void releasePassedReferences(talos_rt_context *context,
                             talos_rt_process_instance_v1 *instance);

//===----------------------------------------------------------------------===//
// Native state planes and dirty-root tracking (ProcessNativeState.cpp)
//===----------------------------------------------------------------------===//

/// Whether the plan's watched_ranges are sorted, disjoint and inside of their
/// states.
bool watchedRangesFit(const talos_rt_context *context,
                      const talos_rt_native_schedule_plan *plan);
/// Whether the entry lies inside a row of the plan's watched_ranges for the
/// same event.
bool watchedRangeCovers(const talos_rt_context *context,
                        const talos_rt_wait_entry_v1 &entry);
/// Whether generated code of the installed plan reports every event that ends
/// this wait of a design task: the wait names no variable, or it is a plain
/// change or edge wait of which each entry lies inside a row of the plan's
/// watched_ranges for the same event (IEEE 1800-2023 9.4.2). `record` is the
/// resolved record, so a reference counts as the variable that it leads to. A
/// wait with a condition, for a computed value, for managed or automatic
/// storage or of an unknown kind is not proven.
bool designWaitProven(const talos_rt_context *context,
                      talos_rt_suspend_kind kind,
                      const talos_rt_wait_record_v1 *record);
const NativeStaticState *findNativeStaticState(const talos_rt_context *context,
                                               uint32_t id);
// These leaf accesses also serve bytecode publication and NBA boundaries.
// Keep their bodies visible to callers without requiring whole-runtime LTO.
inline bool byteBit(const uint8_t *bytes, uint64_t bit) {
  return bytes && (bytes[bit / 8] & static_cast<uint8_t>(1u << (bit % 8))) != 0;
}

inline void setByteBit(uint8_t *bytes, uint64_t bit, bool value) {
  if (!bytes)
    return;
  uint8_t mask = static_cast<uint8_t>(1u << (bit % 8));
  if (value)
    bytes[bit / 8] |= mask;
  else
    bytes[bit / 8] &= static_cast<uint8_t>(~mask);
}
bool nativeMaskIntersectsRange(const std::vector<uint64_t> &mask,
                               uint64_t bitOffset, uint64_t bitWidth);
bool importNativeStatePlanesUnlocked(talos_rt_context *context,
                                     const uint8_t *value,
                                     const uint8_t *unknown, uint64_t bitCount);
// The scheduler loop's import at each step (runScheduler), with the running
// writers waiting beneath the run: while the planes are apart, it imports
// nothing and returns false until the run has suspended them
// (SchedulerRunHold::importSuspendingWriters).
bool importNativeStatePlanesBeneathRunUnlocked(talos_rt_context *context,
                                               const uint8_t *value,
                                               const uint8_t *unknown,
                                               uint64_t bitCount);
bool importNativeRootInitializerPlanesUnlocked(talos_rt_context *context);
bool exportNativeStatePlanesUnlocked(const talos_rt_context *context,
                                     uint8_t *value, uint8_t *unknown,
                                     uint64_t bitCount);
bool reconcileNativeRootToPlanesUnlocked(
    const talos_rt_context *context, const talos_rt_native_schedule_plan *plan,
    uint32_t id);
bool reconcileNativeDirtyRootsToPlanesUnlocked(
    const talos_rt_context *context, const talos_rt_native_schedule_plan *plan);
// After a generated coordinator the runtime called has written the plan's
// planes, bring the runtime's own planes current when they are not shared
// with it, as the native-plan loop does at each step.
bool importGeneratedPlanesUnlocked(talos_rt_context *context);
// A direct schedule's generated planes own clean bits even while a VPI
// lease requires the runtime to publish changes from a private copy.
const talos_rt_native_schedule_plan *
directStateReadPlanUnlocked(const talos_rt_context *context);
// Return the current direct planes or null to read the context's image
// after refreshing its requested clean bits. The caller validates the range.
const talos_rt_native_schedule_plan *
selectCanonicalReadPlanesUnlocked(talos_rt_context *context, uint64_t offset,
                                  uint64_t width);
// Refresh just the requested bits, excluding every runtime-dirty overlap.
void refreshCleanStateRangeUnlocked(talos_rt_context *context,
                                    const uint8_t *value,
                                    const uint8_t *unknown, uint64_t offset,
                                    uint64_t width);
// Refresh the selection and the clean portions of every overlapping
// static root before a write, release or transfer of publication ownership.
void refreshCleanRootsFromGeneratedPlanesUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth,
    const talos_rt_native_schedule_plan *plan = nullptr);
bool nativeStaticRootDirty(const talos_rt_context *context,
                           uint32_t staticState);
bool nativeStaticRootMarkedDirty(const talos_rt_context *context,
                                 uint32_t staticState);
bool nativeStaticSpecializationEnvironmentClean(
    const talos_rt_context *context);
bool nativePeriodicAOTEnvironmentClean(const talos_rt_context *context);
void markNativeDirtyRootUnlocked(talos_rt_context *context, uint32_t id,
                                 bool persistent);
void clearNativeDirtyRootUnlocked(talos_rt_context *context, uint32_t id,
                                  bool persistent);
void invalidateNativeStaticSpecializationFastUnlocked(
    talos_rt_context *context);
void invalidateNativeTwoStatePromotionUnlocked(talos_rt_context *context);
void invalidateNativeTwoStatePromotionRangeUnlocked(talos_rt_context *context,
                                                    uint64_t bitOffset,
                                                    uint64_t bitWidth);
void publishNativeKnownnessChangeUnlocked(
    const talos_rt_native_schedule_plan *plan, uint64_t bitOffset,
    uint64_t bitWidth, uint64_t oldUnknown, uint64_t newUnknown);
// The generated unknown summary: every runtime write into the generated
// unknown plane reports the roots it may have made differ from their
// patterns before generated code runs again. `Range` marks every root it
// overlaps; `Bits` marks only the roots whose pattern differs from `unknown`
// (bit 0 at `bitOffset`, at most 64 bits) in a `written` bit.
void markNativeUnknownRangeUnlocked(const talos_rt_context *context,
                                    uint64_t bitOffset, uint64_t bitWidth);
void markNativeUnknownBitsUnlocked(const talos_rt_context *context,
                                   uint64_t bitOffset, uint64_t bitWidth,
                                   uint64_t unknown,
                                   uint64_t written = UINT64_MAX);
void markNativeUnknownAllUnlocked(const talos_rt_context *context);
/// Whether every write the design-bytecode interpreter makes to design state
/// reports its own bit range to the generated unknown summary and promotion
/// certificates (talos_rt_sync_native_state_range_unlocked and the commit
/// helpers). True when the canonical planes are the generated planes: no
/// copy separates them, so the per-write reports are complete and a bytecode
/// activation needs no whole-plane invalidation (two-tier B1).
bool designBytecodeReportsWritesUnlocked(const talos_rt_context *context);
void verifyNativeUnknownRootsUnlocked(const NativeUnknownSummary &summary);
/// Every scheduler iteration checks this flag. Call the verifier only
/// when the design has a summary and verification is enabled.
inline void verifyNativeUnknownSummaryUnlocked(const talos_rt_context *context) {
  const auto *summary = context ? context->nativeUnknownSummary.get() : nullptr;
  if (summary && summary->verify) [[unlikely]]
    verifyNativeUnknownRootsUnlocked(*summary);
}
void refreshNativeStaticSpecializationFastUnlocked(talos_rt_context *context);
// Decide once, as the plan is installed, which waits its static fanout owns.
void indexFanoutOwnedWaitsUnlocked(talos_rt_context *context,
                                   const talos_rt_native_schedule_plan *plan,
                                   const talos_rt_static_fanout_entry *entries,
                                   uint64_t count);
// Whether static fanout of the installed plan wakes the wait that an actor
// holds at `continuation`, or the signal wait of a process.
bool talos_rt_static_fanout_owns_continuation_unlocked(
    const talos_rt_context *context, uint32_t actorSlot, uint32_t continuation);
bool talos_rt_static_fanout_owns_wait_unlocked(const talos_rt_context *context,
                                               const ScheduledProcess &process);
bool storeNativeScheduleStateUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth,
    uint64_t value, uint64_t unknown,
    std::optional<uint64_t> previousUnknown = std::nullopt);

// Range sync (NativeRangeSync.h).
// Builds the footprints of `plan` when its actor roots carry scope records
// (installation); otherwise, or out of memory, the runtime copies whole
// planes.
void installNativeRangeSyncUnlocked(
    talos_rt_context *context,
    const talos_rt_native_schedule_plan *plan) noexcept;
// Builds the range sync an application deferred to a step of the generated
// schedule's run where no generated writer runs
// (talos_rt_vpi_applications_may_run_unlocked).
void installDeferredNativeRangeSyncUnlocked(talos_rt_context *context) noexcept;

//===----------------------------------------------------------------------===//
// Scheduler queue maintenance (Process.cpp)
//===----------------------------------------------------------------------===//

inline bool isReactiveSchedulerRegion(uint32_t region) {
  return region >= TALOS_RT_REGION_REACTIVE && region <= TALOS_RT_REGION_RE_NBA;
}

/// Whether a thread that a disable resumes after the disabled block runs
/// before every other ready process. A program thread continues in the
/// Reactive region instead (IEEE 1800-2023 24.3.1).
inline bool disableResumesUrgently(uint32_t homeRegion) {
  return !isReactiveSchedulerRegion(homeRegion);
}

inline bool schedulerRegionEligible(const talos_rt_context *context,
                                    uint32_t region) {
  return !context->schedulerDrainingReactive ||
         isReactiveSchedulerRegion(region);
}

inline uint32_t nativeNBABarrierLowerBound(const talos_rt_context *context) {
  // IEEE 1800-2023 4.4.2.4, 4.4.2.8: the compiler's runtime-calendar
  // certificate stages static roots only in NBA/Re-NBA. Keep the general
  // inventory contract for plans without that compiler proof.
  bool certified = context->nativeSchedulePlan &&
                   (context->nativeSchedulePlan->flags &
                    TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL);
  if (context->schedulerDrainingReactive)
    return certified ? TALOS_RT_REGION_RE_NBA : TALOS_RT_REGION_REACTIVE;
  return certified ? TALOS_RT_REGION_NBA : TALOS_RT_REGION_ACTIVE;
}

inline void setSchedulerDrainingReactive(talos_rt_context *context,
                                         bool draining) {
  if (context->schedulerDrainingReactive == draining)
    return;
  context->schedulerDrainingReactive = draining;
  if (draining)
    talos_rt_observed_region_passed_unlocked(context);
  // Both native and bytecode ready caches depend on region eligibility.
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
}

bool nativeProcessReady(talos_rt_context &context,
                        const ScheduledProcess &process);
inline const talos_rt_wait_record_v1 *
designTaskCurrentWait(const ScheduledDesignTask &task) {
  if (task.waitSize < sizeof(talos_rt_wait_record_v1) ||
      task.waitOffset > task.frame.size() ||
      task.waitSize > task.frame.size() - task.waitOffset)
    return nullptr;
  return reinterpret_cast<const talos_rt_wait_record_v1 *>(task.frame.data() +
                                                           task.waitOffset);
}
inline uint32_t designTaskOrderingRegion(const ScheduledDesignTask &task,
                                         bool signalResume) {
  if (signalResume &&
      talos_rt_is_slot_final_clock_occurrence_wait(designTaskCurrentWait(task)))
    return TALOS_RT_REGION_POSTPONED;
  if (task.finalProcedure)
    return kFinalProcedureOrderingRegion;
  return task.queuedRegion == TALOS_RT_REGION_POSTPONED
             ? TALOS_RT_REGION_POSTPONED + 1
             : task.queuedRegion;
}
void indexScheduledProcessDelayUnlocked(talos_rt_context *context,
                                        const ScheduledProcess &process);
/// Collects garbage where the runtime advances time. Between time slots of a
/// runtime-driven schedule no activation runs: a designated collection point
/// for stretches that no generated periodic loop drives, and the point where
/// polled collection reclaims pressure that no poll reached.
talos_rt_status collectBetweenTimeSlots(talos_rt_context *context);
/// The earliest future delay of an Active-phase process. Delays that have
/// expired become poll candidates first, which advances
/// schedulerSelectionGeneration.
std::optional<uint64_t>
nextScheduledProcessDelayUnlocked(talos_rt_context *context);
void rebuildNativeSchedulerIndexUnlocked(talos_rt_context *context);
// Both installed tables are sorted by continuation. A looping process often
// returns to its final event control after an Active handoff (1800-2023 4.7).
inline uint32_t lookupNativeContinuation(
    const std::vector<std::pair<uint32_t, uint32_t>> &entries,
    uint32_t continuation, uint32_t fallback) {
  if (entries.empty())
    return fallback;
  if (entries.back().first == continuation)
    return entries.back().second;
  auto found = std::lower_bound(
      entries.begin(), entries.end(), continuation,
      [](const auto &entry, uint32_t value) { return entry.first < value; });
  return found != entries.end() && found->first == continuation ? found->second
                                                                : fallback;
}

uint32_t nativeAOTContinuationRank(const ScheduledProcess &scheduled,
                                   uint32_t continuation);
void updateNativeAOTContinuationRank(ScheduledProcess &scheduled,
                                     uint32_t continuation);
/// Whether the thread `logicalProcess` runs as has a live child process, for
/// which its wait fork waits (IEEE 1800-2023 9.6.1).
bool hasLiveChildUnlocked(const talos_rt_context *context,
                          uint64_t logicalProcess);
const talos_rt_wait_record_v1 *designTaskWait(const ScheduledDesignTask &task);
// Reads one bit of a packed signal handle; false when it is out of range.
bool talos_rt_read_signal_bit_unlocked(const talos_rt_context *context,
                                       uint64_t handle, uint64_t bitIndex,
                                       bool &value, bool &unknown);
talos_rt_status
adoptScheduledSuspendUnlocked(talos_rt_context *context,
                              ScheduledProcess &scheduled,
                              const talos_rt_fragment_action_v1 &action);
struct SchedulerRunOptions {
  // Select installed compiled executors for plan-owned actors. Other actors
  // and design tasks still execute under the same region arbitration.
  bool nativePlan = false;
  // A generated boundary may retain future clock deadlines. This restricts
  // time advancement, not which runnable regions the shared loop drains.
  bool currentSlotOnly = false;
  // A periodic checkpoint drain: the scheduler cannot call the coordinator,
  // because a coordinator that reaches another cold branch publishes its
  // checkpoint for a generated trampoline to queue. Return as soon as
  // generated ingress is pending, or at the eval cut that a yielded
  // coordinator waits for; the plan entry's next preparation drain calls the
  // coordinator, before other runtime work.
  bool returnGeneratedIngress = false;
  // A generated eval continuation stays on the stack. Drain Active/Inactive
  // work and return before the common NBA barrier instead of reentering it.
  bool stopBeforeNBA = false;
  // A generated transaction may hold its NBA captures locally. Include that
  // region in the same arbitration even when the canonical dirty set is empty.
  uint32_t localPendingNBARegion = UINT32_MAX;
  // Finish exactly one already-started generated NBA barrier. Its compiled
  // prefix has run, so only the remaining runtime queues may execute here.
  uint32_t completeNBABarrier = UINT32_MAX;
  bool generatedNBAChanged = false;
  // Only write-capable private continuations request this foreign-code cut.
  // Their canonical wrapper must export before an unscoped actor executes.
  // Use trailing padding: exceeding 16 bytes makes AArch64 pass the whole
  // options argument indirectly, taxing off/read calls as well.
  bool stopBeforeUnscopedActors = false;
};
static_assert(sizeof(SchedulerRunOptions) <= 16);
// A pre-NBA drain can certify that runtime Active work is exhausted
// even if generated Active work still holds back the Inactive batch.
enum class RuntimeDrain { None, Active, ActiveAndInactive };
talos_rt_status runScheduler(talos_rt_context *context,
                             SchedulerRunOptions options = {},
                             RuntimeDrain *drained = nullptr);
talos_rt_status executeNativeAOTNodeUnlocked(talos_rt_context *context,
                                             uint32_t actorSlot);
talos_rt_status runPreponedHooks(talos_rt_context *context,
                                 talos_rt_sampled_plane_copy copy = nullptr);
// Initialize the current slot once, regardless of which executor entered it.
// Reentry in the same slot preserves its sampled state and progress cursor.
talos_rt_status
enterSchedulerTimeSlotUnlocked(talos_rt_context *context,
                               talos_rt_sampled_plane_copy copy = nullptr);
bool talos_rt_vpi_pre_nba_sync_due_unlocked(talos_rt_context *context);
// Changes the bit of talos_rt_v1_time_step_notify if the current time step has
// not published it yet.
talos_rt_status publishTimeStepUnlocked(talos_rt_context *context);
talos_rt_status retireInvalidPowerNBAsUnlocked(talos_rt_context *context);
bool powerNBAAllowedUnlocked(talos_rt_context *context, uint64_t sequence,
                             uint8_t half);
// Freeze a ready Inactive/Re-Inactive batch before restarting arbitration.
talos_rt_status promoteInactiveResumptionsUnlocked(talos_rt_context *context,
                                                   uint32_t region);
inline uint32_t schedulerCohortRegion(uint32_t region) {
  if (region == TALOS_RT_REGION_INACTIVE)
    return TALOS_RT_REGION_ACTIVE;
  if (region == TALOS_RT_REGION_RE_INACTIVE)
    return TALOS_RT_REGION_REACTIVE;
  return region;
}
inline bool isInactiveSchedulerRegion(uint32_t region) {
  return region == TALOS_RT_REGION_INACTIVE ||
         region == TALOS_RT_REGION_RE_INACTIVE;
}
inline bool pollIndicesComplete(const talos_rt_context *context) {
  return context->scheduledProcessIndices.size() ==
             context->scheduledProcesses.size() &&
         context->scheduledDesignTaskIndices.size() ==
             context->scheduledDesignTasks.size();
}

// An indexed calendar admits every wake to the poll set before selection
// (IEEE 1800-2023 4.5, 9.4). Only an unindexed promotion must insert it.
// Stop when visit returns true, e.g. after promoting one deferred clock.
template <typename Frame, typename Visit>
bool visitInactiveCandidates(talos_rt_context *context, uint32_t region,
                             std::vector<Frame> &frames,
                             const talos::runtime::FlatU64Map<size_t> &indices,
                             talos::runtime::FlatU64Set &poll,
                             uint64_t Frame::*key, Visit visit) {
  bool indexed = pollIndicesComplete(context);
  uint32_t phase = context->schedulerRunningFinals ? 1u : 0u;
  auto check = [&](Frame &frame) {
    if (context->signalDiagnosticsEnabled)
      ++context->signalDiagnostics.candidateInventoryVisits;
    if (frame.queuedRegion != region || !frame.started || frame.phase != phase)
      return false;
    bool stop = visit(frame);
    if (!indexed && frame.queuedRegion != region)
      poll.insert(frame.*key);
    return stop;
  };
  if (!indexed) {
    for (auto &frame : frames)
      if (check(frame))
        return true;
  } else {
    for (uint64_t id : poll) {
      auto it = indices.find(id);
      if (it != indices.end() && it->second < frames.size() &&
          frames[it->second].*key == id && check(frames[it->second]))
        return true;
    }
  }
  return false;
}

// At the Inactive boundary a selected clock runs alone. A real #0 can
// also run without restarting selection if it is the entire batch: no
// other process in either index and no competing update (IEEE 1800-2023
// 4.4.2.3, 4.5). Leave cohort changes to the general admission path.
template <typename Scheduled>
inline bool tryResumeAtInactiveBoundary(talos_rt_context *context,
                                        Scheduled &selected, uint32_t limit) {
  if (selected.queuedRegion != TALOS_RT_REGION_INACTIVE ||
      context->schedulerCohortEnabled || limit <= TALOS_RT_REGION_INACTIVE)
    return false;
  if (selected.observedResumption != ObservedResumption::DeferredClock) {
    size_t candidates = context->nativePollCandidates.size() +
                        context->designPollCandidates.size();
    if (selected.suspendKind != TALOS_RT_SUSPEND_DELAY || candidates != 1 ||
        !pollIndicesComplete(context))
      return false;
  }
  // Only the selected frame moves, and the caller consumes it now.
  // The remaining candidates keep their order and generation. Any wake
  // from executing this frame still goes through normal publication.
  selected.queuedRegion = TALOS_RT_REGION_ACTIVE;
  selected.observedResumption = ObservedResumption::Ordinary;
  return true;
}
// IEEE 1800-2023 4.5: Inactive events move to Active as one set, so a later #0
// cannot overtake a pending sibling of the current batch; that sets `retry`, as
// selection must restart. IEEE 1801-2018 6.50/9.7: otherwise begin the cohort
// of the work about to run in `region` if cohorts are tracked. Primed children
// never come here and stay in their parent's cohort.
talos_rt_status admitSchedulerRegionUnlocked(talos_rt_context *context,
                                             uint32_t region, bool &retry);
talos_rt_status nextSchedulerCohortUnlocked(talos_rt_context *context,
                                            uint32_t region);
inline __attribute__((always_inline)) bool
hasSameDirectSignalWait(const ScheduledProcess &scheduled,
                        const talos_rt_wait_record_v1 *wait) {
  if (!wait || !scheduled.signalLatch ||
      scheduled.signalSubscriptions.size() != wait->count)
    return false;
  const bool conditional = (wait->flags & TALOS_RT_WAIT_EDGE_IFF) != 0;
  const talos_rt_wait_entry_v1 *entries = talos::process::waitEntries(wait);
  bool suppressActiveSelf =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) != 0;
  bool suppressOwnUpdates =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES) != 0;
  if (scheduled.signalLatch->suppressOwnUpdates != suppressOwnUpdates)
    return false;
  bool observesRealBits = (wait->flags & TALOS_RT_WAIT_REAL_BITS) != 0;
  // The second entry of an `iff` wait is its condition.
  if (scheduled.signalLatch->conditionWidth !=
          (conditional ? entries[1].reserved : 0) ||
      (conditional &&
       scheduled.signalLatch->conditionID != entries[1].stable_id))
    return false;
  const uint32_t events = conditional ? 1 : wait->count;
  for (uint32_t index = 0; index != events; ++index) {
    const SignalSubscription *subscription =
        scheduled.signalSubscriptions[index].get();
    if (entries[index].reserved == TALOS_RT_WAIT_WIDTH_MANAGED) {
      if (entries[index].stable_id == 0) {
        if (subscription)
          return false;
        continue;
      }
      if ((entries[index].stable_id &
           (kRecursiveWatchGroupBit | kClassWatchGroupBit)) != 0)
        return false;
      if (!subscription || subscription->stableID != entries[index].stable_id ||
          subscription->bitWidth != TALOS_RT_WAIT_WIDTH_MANAGED ||
          subscription->edge != entries[index].edge ||
          subscription->suppressActiveSelf != suppressActiveSelf ||
          subscription->observesRealBits != observesRealBits ||
          subscription->target != SignalSubscription::NativeManagedWait)
        return false;
      continue;
    }
    if (entries[index].stable_id == UINT64_MAX) {
      if (subscription)
        return false;
      continue;
    }
    if (!subscription || subscription->stableID != entries[index].stable_id ||
        subscription->bitWidth != entries[index].reserved ||
        subscription->edge != entries[index].edge ||
        subscription->suppressActiveSelf != suppressActiveSelf ||
        subscription->observesRealBits != observesRealBits ||
        subscription->target != SignalSubscription::NativeDirectWait)
      return false;
  }
  return true;
}
/// Ends a process's signal wait as it suspends on a delay. Plain source event
/// control subscriptions stay registered but disarmed for the next identical
/// event control to re-arm; any other registration is removed.
void releaseSignalWaitForDelay(talos_rt_context *context,
                               ScheduledProcess &scheduled);
/// Lists the subscriptions releaseSignalWaitForDelay parked again, when the
/// process reaches the identical event control (hasSameDirectSignalWait).
void unparkSignalWait(talos_rt_context *context, ScheduledProcess &scheduled);
uint32_t nextDueNBABarrierRegionUnlocked(const talos_rt_context *context,
                                         bool includeGenerated = true);

//===----------------------------------------------------------------------===//
// Signal fanout and transitions (Process.cpp)
//===----------------------------------------------------------------------===//

bool canUseStaticAOTFanout(const talos_rt_context *context);
/// Whether an NBA that generated code commits may be a clocking event that the
/// runtime has to note (IEEE 1800-2023 14.11). A plan that shares the calendar
/// commits the clock of a clocking block through the runtime; any other
/// publishes no NBA.
bool generatedCommitsHideClockingEvents(const talos_rt_context *context);
bool generatedActivePending(const talos_rt_context *context);
/// Whether the generated coordinator may run now. If not, no ready bit may be
/// left when the runtime selects, promotes or commits (IEEE 1800-2023 4.5).
bool coordinatorMayRun(const talos_rt_context *context);
/// Whether a generated body stands at an Active handoff (4.7). Only generated
/// code can run the rest of it, with the values that it has saved.
bool generatedBodySuspended(talos_rt_context *context);
/// Makes every ready bit the mark of its process and queues what generated code
/// has captured. The runtime runs the rest of the time step. Not while
/// generatedBodySuspended.
talos_rt_status endReadyBitsUnlocked(talos_rt_context *context);
/// `process` goes to sleep at an event control whose event it has caused itself
/// since it woke. The coordinator has the ready bit as record of that.
void recordSelfWakeUnlocked(talos_rt_context *context,
                            ScheduledProcess &process);
/// Fills context->readyBits.
void collectReadyBits(talos_rt_context *context);
bool isReady(const talos_rt_context *context, uint32_t bit);
/// The process that stands at `wait`, an actor slot and a continuation.
ScheduledProcess *processAtWait(talos_rt_context *context,
                                std::pair<uint32_t, uint32_t> wait);
bool canUseIndexedExternalAOTFanout(const talos_rt_context *context);
/// No runtime write, dirty root, override or lease is left for the generated
/// planes to take over.
bool nativeAOTUpdatesReconciled(const talos_rt_context *context);
/// The same, and generated code runs the clock loop: no watch of a clock has
/// handed its edges to the runtime.
bool nativeAOTTransientBoundaryClean(const talos_rt_context *context);
bool validNativeStatePlanesUnlocked(const talos_rt_context *context,
                                    const uint8_t *value,
                                    const uint8_t *unknown, uint64_t bitCount);
void indexNativeFanoutWindows(talos_rt_context &context,
                              const talos_rt_static_fanout_entry *entries);
void indexScalarNBAFanout(talos_rt_context &context,
                          const talos_rt_static_fanout_entry *entries);
bool publishScalarNBAChangeUnlocked(talos_rt_context *context,
                                    uint64_t stableID, uint64_t width,
                                    uint64_t changed, uint64_t posedge,
                                    uint64_t negedge);
class NativeNBAUpdateScope {
public:
  explicit NativeNBAUpdateScope(talos_rt_context &context)
      : applying(context.schedulerApplyingNativeUpdate), previous(applying) {
    applying = true;
  }
  ~NativeNBAUpdateScope() { applying = previous; }

private:
  bool &applying;
  bool previous;
};
size_t replayPackedFIFOPrefixUnlocked(talos_rt_context *context,
                                      uint32_t region, size_t start,
                                      bool &changed, bool &knownnessChange);
bool publishWholeNBAChangeUnlocked(talos_rt_context *context, uint32_t staticID,
                                   uint64_t low, uint64_t width,
                                   const uint8_t *changed);
bool publishStaticAOTSignalTransitionUnlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t *outSequence, bool indexedExternalDeposit = false);
// `establishesOverride` marks the publication that installs a force or assign
// procedural continuous assignment. Every other publication is filtered
// against the override masks; that one is the write the masks describe.
bool publishNativeSignalTransitionUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    const uint8_t *oldValue, const uint8_t *oldUnknown, const uint8_t *newValue,
    const uint8_t *newUnknown, bool establishesOverride = false,
    bool generatedIngress = false);
// Notify an already committed packed update without replaying its state.
bool publishCommittedSignalTransitionUnlocked(
    talos_rt_context *context, uint64_t bitOffset, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    const uint8_t *oldValue, const uint8_t *oldUnknown, const uint8_t *newValue,
    const uint8_t *newUnknown, const uint8_t *bitsChanged = nullptr);
talos_rt_status validateEventSnapshotTargetUnlocked(
    talos_rt_context *context, const talos_rt_event_snapshot_target_v1 &target,
    EventSnapshotTarget &resolved);
talos_rt_status registerExactEvent(
    talos_rt_context *context,
    const talos_rt_computed_wait_record_v1 *eventPlan, uint64_t eventPlanSize,
    uint32_t expectedStrobe, uint64_t observerCodeUnit,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    const talos_rt_event_snapshot_target_v1 *targets, uint32_t targetCount,
    decltype(&talos_rt_v1_event_snapshot_flush) snapshotFlush = nullptr);
bool captureEventSnapshotsUnlocked(
    talos_rt_context *context,
    const std::vector<EventSnapshotOccurrence> &occurrences,
    const ClockConditionPublicationView *sample);
void publishOverrideTransition(talos_rt_context *context, uint64_t bitOffset,
                               uint64_t bitWidth, const uint8_t *oldValue,
                               const uint8_t *oldUnknown,
                               const uint8_t *newValue,
                               const uint8_t *newUnknown);
void wakeMonitorProcessUnlocked(talos_rt_context *context,
                                uint64_t logicalToken);

//===----------------------------------------------------------------------===//
// AOT deadline heap and readiness (ProcessAOT.cpp)
//===----------------------------------------------------------------------===//

bool markNativeAOTActorReadyUnlocked(talos_rt_context *context,
                                     uint32_t actorSlot);
/// Arms the actors created at their wait once the root initializer has
/// finished, and raises the time-zero ready bit of each TIME_ZERO owner.
talos_rt_status armStartedNativeAOTActorsUnlocked(talos_rt_context *context);
/// Drops the arming index of the merged fragments (plan release/install).
void clearNativeAOTMergedFragmentIndexUnlocked(talos_rt_context *context);
talos_rt_status suspendNativeAOTTaskCallerUnlocked(talos_rt_context *context,
                                                   ScheduledProcess &scheduled);
void clearNativeAOTNodeReadyUnlocked(talos_rt_context *context, uint32_t node);
void setNativeAOTDeadlineUnlocked(talos_rt_context *context, uint32_t actorSlot,
                                  uint64_t deadline);
void removeNativeAOTDeadlineUnlocked(talos_rt_context *context,
                                     uint32_t actorSlot);
bool markDueNativeAOTDeadlinesUnlocked(talos_rt_context *context);
uint32_t findNativeAOTNodeUnlocked(const talos_rt_context *context,
                                   uint32_t actorSlot, uint32_t continuation);
talos_rt_status refreshNativeAOTReadyPhaseUnlocked(talos_rt_context *context);
talos_rt_status
initializeNativeAOTNodesUnlocked(talos_rt_context *context,
                                 const talos_rt_native_schedule_node *nodes,
                                 uint32_t nodeCount);
bool nativeClockOccurrencePrimaryReadsGeneratedState(
    const talos_rt_context *context,
    const GeneratedWriteRanges &generatedWrites);

//===----------------------------------------------------------------------===//
// Non-blocking assignment staging and commit (ProcessNBA.cpp)
//===----------------------------------------------------------------------===//

// Shared native pending-update selection for every execution policy. With an
// installed dirty index, retained generated payloads are not pending work.
uint32_t nextDueNativeNBABarrierRegionUnlocked(const talos_rt_context *context,
                                               bool includeGenerated);

/// Who needs the transitions of a root, as bits of staticNBARootHasFanout: a
/// row of the plan, a VPI client, an event that the runtime has in an index of
/// its own (talos_rt_note_event_index_unlocked).
constexpr uint8_t kPlannedNBARoot = 1u << 0;
constexpr uint8_t kWatchedNBARoot = 1u << 1;
constexpr uint8_t kEventIndexedNBARoot = 1u << 2;

// Plan installation indexes the first root for each static state. Sparse
// state IDs skip the reverse index, so search in the same order.
struct StaticNBARootLookup {
  const talos_rt_context *context;
  uint32_t state;

  uint32_t indexed() const {
    const auto &index = context->nativeScheduleNBARootIndex;
    return state < index.size() ? index[state] : UINT32_MAX;
  }

  // Preserve the indexed result when the plan has a reverse index.
  __attribute__((always_inline)) bool findSparse(uint32_t &root) const {
    if (context->nativeScheduleNBARootIndex.empty()) {
      for (root = 0; root != context->nativeScheduleNBARootCount; ++root)
        if (context->nativeScheduleNBARoots[root].static_state == state)
          return true;
      root = UINT32_MAX;
    }
    return false;
  }

  __attribute__((always_inline)) uint32_t find() const {
    uint32_t root = indexed();
    findSparse(root);
    return root;
  }
};

bool hasGeneratedNBAStages(const GeneratedNBAStorage &generated);
bool generatedNBAStagePending(const talos_rt_context *context,
                              uint32_t rootIndex);
bool hasGeneratedNBASlots(const talos_rt_static_nba_root &root);
void markStaticNBAAccumulatorPending(talos_rt_context *context,
                                     uint32_t rootIndex,
                                     StaticNBAAccumulator &accumulator);
void refreshStaticNBAAccumulatorsPending(talos_rt_context *context);
bool staticNBARootNeedsTransitions(const talos_rt_context *context,
                                   uint32_t rootIndex);
talos_rt_status commitStaticNBAAccumulatorsUnlocked(talos_rt_context *context,
                                                    uint32_t barrierRegion,
                                                    bool &changed);
talos_rt_status resolveClockingDriveConflictsUnlocked(talos_rt_context *context,
                                                      uint32_t barrierRegion);
talos_rt_status materializeGeneratedNBAAccumulatorUnlocked(
    talos_rt_context *context, uint32_t rootIndex, uint32_t execRegion);
/// Moves the nonblocking assignments that wait in storage of generated code to
/// the end of the runtime's queue. Only that queue has an order for all
/// assignments, so this must happen before the runtime accepts a later one of
/// the same time step, and before it performs any of the NBA region: updates
/// take place in the order in which they were issued, and no process that one
/// of them wakes runs before the last of them (IEEE 1800-2023 4.6(b), 10.4.2).
talos_rt_status takeOverGeneratedNBAsUnlocked(talos_rt_context *context);
/// Before the runtime queues an update: takes over what generated code has
/// captured, unless no one can see the order of the two. Processes run after
/// both, so only a VPI client or a condition that is tested at a change can.
/// `watched`: the update is of a variable that a VPI client watches.
talos_rt_status orderGeneratedNBAsUnlocked(talos_rt_context *context,
                                           bool watched = false);
/// From now on the queue of the runtime has the order of all assignments of
/// this round of the NBA region, and nba_queued_roots names their variables.
void beginOrderedNBAsUnlocked(talos_rt_context *context);
/// The round is over: forgets its variables. An order that has begun since is
/// that of the next round and stays.
void clearOrderedNBAsUnlocked(talos_rt_context *context);
/// Takes over what generated code has captured, directly before the runtime's
/// own commit, after which the order starts anew.
talos_rt_status commitGeneratedInOrderUnlocked(talos_rt_context *context);
/// The updates of an NBA region take place, or a time step begins: the next
/// round needs no order yet. A plan that was given up for good keeps it to the
/// end of the simulation. Nobody commits what the processes capture in
/// generated storage then, and their assignments mix with those of the runtime
/// in every round (IEEE 1800-2023 4.6(b), 10.4.2).
inline void endOrderedNBAsUnlocked(talos_rt_context *context) {
  context->generatedNBAsOrdered = context->nativeScheduleDeoptimized;
}
/// Whether someone sees the variables between two updates of the NBA region: a
/// VPI client that watches one (IEEE 1800-2023 38.36.1), or the condition of a
/// wait, which is tested when its event occurs (9.4.2.3).
inline bool nbaOrderVisibleUnlocked(const talos_rt_context *context) {
  return context->observedWriters ||
         (context->nativeSchedulePlan &&
          (context->nativeSchedulePlan->flags &
           TALOS_RT_NATIVE_SCHEDULE_NBA_CONDITIONS));
}
/// A generated clock loop goes on to its next time step by itself. An order
/// that a time step without an NBA region of the runtime left behind ends
/// there.
inline void dropPastNBAOrderUnlocked(talos_rt_context *context) {
  if (!context->generatedNBAsOrdered || context->nativeScheduleDeoptimized ||
      context->nbaOrderTime == context->schedulerTime)
    return;
  endOrderedNBAsUnlocked(context);
  clearOrderedNBAsUnlocked(context);
}
/// Before a commit of the NBA region: if the order is visible, what generated
/// code has captured goes behind the updates that wait in the queue.
/// All of them are older (orderGeneratedNBAsUnlocked).
void orderWatchedCommitUnlocked(talos_rt_context *context);
/// Before the generated commit of a shared calendar, in `region`. The order
/// stays: the coordinator first runs the bodies that became ready since, and
/// asks again before it commits (talos_rt_v1_scheduler_complete_eval_nba ends
/// it).
__attribute__((always_inline)) inline talos_rt_status
orderGeneratedCommitUnlocked(talos_rt_context *context, uint32_t region) {
  if (region == TALOS_RT_REGION_NBA && context->nbaOrderUsed) [[unlikely]] {
    if (context->wakeupCheck)
      if (talos_rt_status status =
              talos_rt_check_commit_order_unlocked(context, region);
          status != TALOS_RT_OK)
        return status;
    orderWatchedCommitUnlocked(context);
    if (context->generatedNBAsOrdered)
      return takeOverGeneratedNBAsUnlocked(context);
  }
  return TALOS_RT_OK;
}

namespace talos::process {
struct ValidatedSuspension;
}
/// The validated-suspension cache slot of a runtime-allocated process
/// instance (two-tier B2 Q6).
std::unique_ptr<talos::process::ValidatedSuspension> *
processValidatedSuspension(talos_rt_process_instance_v1 *instance);

#endif // TALOS_RUNTIME_LIB_PROCESSSHARED_H
