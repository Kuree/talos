//===- Process.cpp - Shared native/bytecode process instances ------------===//

#include "ComputedWaits.h"
#include "DesignBytecodeImage.h"
#include "DesignBytecodeNets.h"
#include "MonitorWaits.h"
#include "OwnerRevocation.h"
#include "ProcessAllocation.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessSchedulerScope.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RealTransitions.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "SlotConvergence.h"
#include "StaticSpecializationGuard.h"
#include "VPIGateDelays.h"
#include "VPIValueChange.h"
#include "WakeupCheck.h"
#include "talos/Runtime/ClockKernelReadySet.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <tuple>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

using namespace talos::process;
using namespace talos::runtime;

// Definitions for the AOT context state declared in ProcessShared.h.
std::mutex nativeScheduleRegistryMutex;
std::unordered_set<const void *> installedNativeScheduleStates;

namespace {

// Keep the ordinary NBA check tiny. Conditional services may call the
// runtime and allocate a stack frame; keep that work behind the existing tag.
// Not TALOS_RT_FEATURE_TEXT: one reference would keep that whole section.
__attribute__((noinline, cold)) bool
currentConditionalNBAUpdateUnlocked(talos_rt_context *context,
                                    ScheduledNBA &update) {
  if (update.commitGuard == NBACommitGuard::ProceduralPath ||
      update.commitGuard == NBACommitGuard::ProceduralDelivery)
    return prepareProceduralPathUpdate(context, update);
  if (update.commitGuard != NBACommitGuard::InertialPath)
    return powerNBAAllowedUnlocked(context, update.sequence,
                                   update.powerGuardHalf());
  if (update.inertialPathStrengthPair) {
    auto pending =
        context->inertialStrengthPathPending.find(update.inertialSite);
    if (pending == context->inertialStrengthPathPending.end() ||
        update.inertialPathBit >= pending->second.width ||
        update.inertialPathGeneration !=
            pending->second
                .generation[static_cast<size_t>(update.inertialPathBit)])
      return false;
    size_t index = static_cast<size_t>(update.inertialPathBit);
    if (pending->second.pulseControlled) {
      const auto &live = pending->second.liveSequences[index];
      return std::find(live.begin(), live.end(), update.sequence) != live.end();
    }
    return (update.inertialPathStrengthFinal
                ? pending->second.highSequence[index]
                : pending->second.lowSequence[index]) == update.sequence;
  }
  auto pending = context->inertialPathPending.find(update.inertialSite);
  if (pending == context->inertialPathPending.end() ||
      update.inertialPathBit >= pending->second.width ||
      update.inertialPathGeneration !=
          pending->second
              .generation[static_cast<size_t>(update.inertialPathBit)])
    return false;
  size_t index = static_cast<size_t>(update.inertialPathBit);
  if (index < pending->second.liveSequences.size() &&
      !pending->second.liveSequences[index].empty()) {
    const auto &live = pending->second.liveSequences[index];
    return std::find(live.begin(), live.end(), update.sequence) != live.end();
  }
  return pending->second.scheduledSequence[index] == update.sequence;
}

inline bool currentNativeNBAUpdateUnlocked(talos_rt_context *context,
                                           ScheduledNBA &update) {
  if (update.cancelled)
    return false;
  if (update.commitGuard == NBACommitGuard::None)
    return true;
  return currentConditionalNBAUpdateUnlocked(context, update);
}

// Each vector tail is indexed once during a mixed barrier. Indexed leaves are
// stable while callbacks append work; consumed slots are removed in one pass.
// This also handles native updates transferred from a delayed path calendar,
// whose sequence can precede the vector's last element.
struct DueUpdateCursor {
  using Index = talos::coverage::detail::IndexMap<uint64_t, size_t>;
  Index ordered;
  Index::iterator next = ordered.end();
  std::vector<uint8_t> consumed;
  size_t scanned = 0;

  template <typename Update>
  std::optional<size_t> peek(const talos_rt_context *context,
                             const std::vector<Update> &entries, uint64_t time,
                             uint32_t region) {
    consumed.resize(entries.size());
    for (; scanned != entries.size(); ++scanned) {
      const Update &entry = entries[scanned];
      if (entry.dueTime <= time && entry.execRegion == region) {
        auto inserted = ordered.emplace(entry.sequence, scanned).first;
        if (next == ordered.end() || entry.sequence < next->first)
          next = inserted;
      }
    }
    if constexpr (std::is_same_v<Update, ScheduledNBA>)
      while (next != ordered.end() && entries[next->second].cancelled)
        ++next;
    if constexpr (std::is_same_v<Update, ScheduledDesignNBA>)
      while (next != ordered.end() && !entries[next->second].sequence)
        ++next;
    return next == ordered.end() ? std::nullopt
                                 : std::optional<size_t>(next->second);
  }
  void consume() {
    consumed[next->second] = 1;
    ++next;
  }
  template <typename Update> void compact(std::vector<Update> &entries) {
    size_t ordinal = 0;
    entries.erase(
        std::remove_if(
            entries.begin(), entries.end(),
            [&](const Update &entry) {
              size_t current = ordinal++;
              if constexpr (std::is_same_v<Update, ScheduledNBA>)
                if (entry.cancelled && entry.retainedAutomaticID == 0)
                  return true;
              if constexpr (std::is_same_v<Update, ScheduledDesignNBA>)
                if (!entry.sequence)
                  return true;
              return current < consumed.size() && consumed[current];
            }),
        entries.end());
  }
};

struct MixedNBABarrierQueues {
  talos_rt_context *context;
  DueUpdateCursor native, design, events;
  explicit MixedNBABarrierQueues(talos_rt_context *context) : context(context) {
    assert(!context->schedulerDrainingNBAQueues);
    context->schedulerDrainingNBAQueues = true;
  }
  ~MixedNBABarrierQueues() {
    native.compact(context->scheduledNBAs);
    design.compact(context->scheduledDesignNBAs);
    events.compact(context->scheduledDesignEvents);
    context->schedulerDrainingNBAQueues = false;
  }
};

constexpr uint64_t kProcessAllocationMagic = UINT64_C(0x4f42454c4652414d);

struct ProcessAllocationMetadata {
  uint64_t magic;
  size_t size;
  size_t alignment;
  // The context tracing this frame's managed fields, set only for a frame
  // that has them (frameRoots == 2).
  talos_rt_context *managedRootContext = nullptr;
  // This instance's position in that context's managedRootProcesses.
  size_t managedRootIndex = 0;
  // Whether the frame layout has managed fields: 0 not checked yet, 1 none,
  // 2 some. A property of the descriptor, cached on first registration.
  uint8_t frameRoots = 0;
  uint64_t vpiSourceCallID = 0;
  // A process created at its wait (TALOS_RT_SPAWN_STARTED) whose body has not
  // run yet: the first execution through this instance replays its entry.
  const talos_rt_process_start_v1 *pendingStart = nullptr;
  // Created at its wait: an admitted generated owner, which should only ever
  // run through the coordinator (counted under signal diagnostics).
  bool startedOwner = false;
  // replayPendingProcessStart is running the skipped entry.
  bool replayingStart = false;
  // A virtual owner (TALOS_RT_SPAWN_VIRTUAL): the instance header only, until
  // materializeVirtualOwner gives it a frame of its own allocation.
  struct VirtualOwner {
    const talos_rt_process_start_v1 *start = nullptr;
    size_t captureSize = 0; // Capture bytes immediately follow this record.
    void *frame = nullptr;
    size_t frameSize = 0;
    size_t frameAlignment = 0;
    ~VirtualOwner() {
      if (frame)
        releaseProcessMemory(frame, frameSize, frameAlignment);
    }
  };
  VirtualOwner *virtualOwner = nullptr; // Stored in this allocation's tail.
  ~ProcessAllocationMetadata() {
    if (virtualOwner)
      std::destroy_at(virtualOwner);
  }
  // Recent suspensions validateAction accepted (two-tier B2 Q6), allocated
  // on the first cacheable suspension.
  std::unique_ptr<talos::process::ValidatedSuspension> validatedSuspension{};
};

constexpr size_t kProcessAllocationMetadataOffset =
    (sizeof(talos_rt_process_instance_v1) + alignof(ProcessAllocationMetadata) -
     1) &
    ~(alignof(ProcessAllocationMetadata) - 1);

ProcessAllocationMetadata *
processMetadata(talos_rt_process_instance_v1 *instance) {
  return reinterpret_cast<ProcessAllocationMetadata *>(
      reinterpret_cast<uint8_t *>(instance) + kProcessAllocationMetadataOffset);
}
talos_rt_status
registerManagedFrameRoots(talos_rt_process_instance_v1 *instance,
                          talos_rt_context *context) {
  if (!context)
    return TALOS_RT_OK;
  ProcessAllocationMetadata *metadata = processMetadata(instance);
  if (metadata->managedRootContext)
    return metadata->managedRootContext == context ? TALOS_RT_OK
                                                   : TALOS_RT_INVALID_LIFECYCLE;
  if (metadata->frameRoots == 0) {
    const talos_rt_frame_layout_v1 &layout =
        *instance->descriptor->frame_layout;
    bool hasManagedRoots = false;
    for (uint32_t index = 0; index != layout.field_count; ++index)
      hasManagedRoots |=
          layout.fields[index].flags == TALOS_RT_FRAME_MANAGED_ROOT ||
          layout.fields[index].flags == TALOS_RT_FRAME_CANDIDATE_ROOT;
    metadata->frameRoots = hasManagedRoots ? 2 : 1;
  }
  // A frame without managed fields records no context, so nothing refers to
  // the context once it is gone.
  if (metadata->frameRoots == 1)
    return TALOS_RT_OK;
  ContextMutexLock lock(context);
  // Only this function adds an instance, and it records the context, which
  // unregistering and detaching clear with the entry: an instance without a
  // context is not listed.
  metadata->managedRootIndex = context->managedRootProcesses.size();
  context->managedRootProcesses.push_back(instance);
  metadata->managedRootContext = context;
  return TALOS_RT_OK;
}

} // namespace

std::unique_ptr<talos::process::ValidatedSuspension> *
processValidatedSuspension(talos_rt_process_instance_v1 *instance) {
  return &processMetadata(instance)->validatedSuspension;
}

bool hasPendingProcessStart(talos_rt_process_instance_v1 *instance) {
  return processMetadata(instance)->pendingStart != nullptr;
}

const talos_rt_process_start_v1 *talos::process::virtualOwnerStart(
    const talos_rt_process_instance_v1 *instance) {
  // Only createVirtualOwnerRecord makes a frameless instance whose allocation
  // is the instance itself; read the allocation metadata only then (callers
  // may hold instances the runtime did not allocate).
  if (!instance || instance->frame || instance->allocation != instance)
    return nullptr;
  const auto &owner =
      processMetadata(const_cast<talos_rt_process_instance_v1 *>(instance))
          ->virtualOwner;
  return owner ? owner->start : nullptr;
}

namespace {
// Materialize the canonical frame and scratch space required by the source
// executor. Copy its original captures and wait. The instance address, token
// and slot stay valid for existing scheduler and reflection handles.
talos_rt_status materializeVirtualOwner(talos_rt_process_instance_v1 *instance,
                                        talos_rt_context *context) {
  ProcessAllocationMetadata::VirtualOwner *owner =
      processMetadata(instance)->virtualOwner;
  if (!owner || instance->frame)
    return TALOS_RT_OK;
  const talos_rt_process_start_v1 *start = owner->start;
  uint64_t nativeSize = 0, nativeAlignment = 1, scratchOffset = 0,
           scratchSize = 0;
  talos_rt_status status =
      validateDescriptor(*instance->descriptor, context, nativeSize,
                         nativeAlignment, scratchOffset, scratchSize);
  if (status != TALOS_RT_OK)
    return status;
  uint64_t alignment =
      std::max<uint64_t>({instance->descriptor->frame_layout->frame_alignment,
                          nativeAlignment, uint64_t{16}});
  uint64_t size = 0;
  if (addOverflow(scratchOffset, scratchSize, size) ||
      alignUp(std::max<uint64_t>(size, 1), alignment, size) ||
      size > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_MEMORY;
  void *frame = allocateProcessMemory(static_cast<size_t>(size),
                                      static_cast<size_t>(alignment));
  if (!frame)
    return TALOS_RT_OUT_OF_MEMORY;
  std::memset(frame, 0, static_cast<size_t>(size));
  if (owner->captureSize)
    std::memcpy(frame, owner + 1, owner->captureSize);
  const talos_rt_wait_record_v1 &record = *start->wait_record;
  std::memcpy(static_cast<uint8_t *>(frame) + start->wait_offset, &record,
              sizeof(record) +
                  uint64_t{record.count} * sizeof(talos_rt_wait_entry_v1));
  owner->frame = frame;
  owner->frameSize = static_cast<size_t>(size);
  owner->frameAlignment = static_cast<size_t>(alignment);
  // The native resume ABI addresses its scratch tail from allocation and
  // its captures from frame, just as for an eagerly allocated instance.
  instance->allocation = frame;
  instance->frame = frame;
  instance->frame_size = instance->descriptor->frame_layout->frame_size;
  instance->scratch_offset = scratchOffset;
  instance->scratch_size = scratchSize;
  if (context && context->signalDiagnosticsEnabled)
    ++context->startedOwnerDiagnostics.virtualMaterializations;
  return TALOS_RT_OK;
}
} // namespace

void countStartedOwnerBodyActivation(talos_rt_process_instance_v1 *instance,
                                     talos_rt_context *context) {
  if (!context || !context->signalDiagnosticsEnabled)
    return;
  const ProcessAllocationMetadata *metadata = processMetadata(instance);
  if (!metadata->startedOwner || metadata->replayingStart)
    return;
  ++context->startedOwnerDiagnostics.bodyActivations;
  if (context->schedulerTime != 0)
    ++context->startedOwnerDiagnostics.bodyActivationsAfterTimeZero;
}

talos_rt_status replayPendingProcessStart(talos_rt_process_instance_v1 *instance,
                                          talos_rt_context *context,
                                          talos_rt_execution_tier tier) {
  ProcessAllocationMetadata *metadata = processMetadata(instance);
  const talos_rt_process_start_v1 *start = metadata->pendingStart;
  if (!start)
    return TALOS_RT_OK;
  if (!instance->frame && metadata->virtualOwner)
    if (auto status = materializeVirtualOwner(instance, context);
        status != TALOS_RT_OK)
      return status;
  // The process was created waiting at `start->continuation` and its body has
  // never run, so a coroutine has no frame and a frameless body has stored no
  // continuation values. Run the entry first. For an admitted owner the
  // entry only computes values and arms this same wait (compiler
  // NativeStartAdmission.cpp), so it has no visible effect; a TIME_ZERO
  // owner's entry is the continuation's activation itself.
  metadata->pendingStart = nullptr;
  // A path that moved the instance elsewhere owns its state now.
  if (instance->continuation != start->continuation)
    return TALOS_RT_OK;
  instance->continuation = 0;
  if (context) {
    ++context->startedOwnerDiagnostics.entryReplays;
    if (context->schedulerTime == 0)
      ++context->startedOwnerDiagnostics.timeZeroEntryReplays;
  }
  if (start->flags & TALOS_RT_PROCESS_START_TIME_ZERO)
    return TALOS_RT_OK;
  talos_rt_fragment_action_v1 action{};
  metadata->replayingStart = true;
  talos_rt_status status =
      talos_rt_v1_process_instance_execute(instance, context, tier, &action);
  metadata->replayingStart = false;
  if (status != TALOS_RT_OK)
    return status;
  if (action.kind != TALOS_RT_FRAGMENT_SUSPEND ||
      action.continuation != start->continuation ||
      action.suspend_kind != start->wait_record->kind ||
      instance->continuation != start->continuation)
    return TALOS_RT_INVALID_LIFECYCLE;
  return TALOS_RT_OK;
}

void talos_rt_detach_managed_frame_roots_unlocked(
    talos_rt_context *context) noexcept {
  for (talos_rt_process_instance_v1 *instance : context->managedRootProcesses)
    if (processMetadata(instance)->managedRootContext == context)
      processMetadata(instance)->managedRootContext = nullptr;
  context->managedRootProcesses.clear();
}

void unregisterManagedFrameRoots(talos_rt_process_instance_v1 *instance) {
  ProcessAllocationMetadata *metadata = processMetadata(instance);
  if (!metadata->managedRootContext)
    return;
  talos_rt_context *context = metadata->managedRootContext;
  ContextMutexLock lock(context);
  // The tracing order of frames is immaterial: move the last entry into
  // this one's place.
  auto &roots = context->managedRootProcesses;
  size_t index = metadata->managedRootIndex;
  if (index >= roots.size() || roots[index] != instance)
    index = std::find(roots.begin(), roots.end(), instance) - roots.begin();
  if (index != roots.size()) {
    roots[index] = roots.back();
    processMetadata(roots[index])->managedRootIndex = index;
    roots.pop_back();
  }
  metadata->managedRootContext = nullptr;
}

void initializeProcessContextLock(talos_rt_context *context,
                                  std::unique_lock<TalosContextMutex> &lock) {
  if (lockedNativeAOTContext != context)
    lock = std::unique_lock<TalosContextMutex>(context->mutex);
}

TalosContextMutex *lockProcessContext(talos_rt_context *context) {
  context->mutex.lock();
  return &context->mutex;
}

static bool semaphoreWaitTargets(const talos_rt_wait_record_v1 *wait,
                                 talos_rt_object_v1 *semaphore) {
  if (!wait || wait->count != 1)
    return false;
  const talos_rt_wait_entry_v1 *entry = waitEntries(wait);
  return talos_rt_object_from_managed_word(entry[0].stable_id) == semaphore;
}

const talos_rt_wait_record_v1 *designTaskWait(const ScheduledDesignTask &task) {
  if (task.waitSize < sizeof(talos_rt_wait_record_v1) ||
      task.waitOffset > task.scratchOffset ||
      task.waitSize > task.scratchOffset - task.waitOffset)
    return nullptr;
  return reinterpret_cast<const talos_rt_wait_record_v1 *>(task.frame.data() +
                                                           task.waitOffset);
}

talos_rt_status
talos_rt_builtin_class_waiters(talos_rt_gc_lane_v1 *lane,
                               talos_rt_object_v1 *object,
                               std::vector<uint64_t> &outProcesses) {
  outProcesses.clear();
  if (!lane || !object)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  BuiltinClassKind kind = BuiltinClassKind::None;
  {
    ManagedObjectLease lease;
    talos_rt_status status = talos_rt_managed_object_acquire(
        lane, object, TALOS_RT_MANAGED_INVALID, &lease);
    if (status != TALOS_RT_OK)
      return status;
    kind = talos_rt_builtin_class_kind(lease);
  }
  uint32_t suspendKind =
      kind == BuiltinClassKind::Mailbox     ? TALOS_RT_SUSPEND_MAILBOX
      : kind == BuiltinClassKind::Semaphore ? TALOS_RT_SUSPEND_SEMAPHORE
                                            : TALOS_RT_SUSPEND_NONE;
  if (suspendKind == TALOS_RT_SUSPEND_NONE)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    std::vector<uint64_t> processes;
    auto append = [&](uint64_t token, uint64_t waitSize,
                      const talos_rt_wait_record_v1 *wait) {
      if (!wait || waitSize < sizeof(*wait) + sizeof(talos_rt_wait_entry_v1) ||
          wait->version != TALOS_RT_VERSION || wait->kind != suspendKind ||
          wait->count != 1)
        return false;
      const talos_rt_wait_entry_v1 *entry = waitEntries(wait);
      if (talos_rt_object_from_managed_word(entry->stable_id) == object)
        processes.push_back(token);
      return true;
    };
    for (const ScheduledProcess &process : context->scheduledProcesses) {
      if (!process.instance ||
          process.instance == context->activeNativeProcess ||
          (TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token) ==
              context->activeLogicalProcessToken ||
          process.suspendKind != suspendKind)
        continue;
      if (!append(TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token,
                  process.waitSize, currentWait(process)))
        return TALOS_RT_INVALID_FRAME;
    }
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated || task.id == context->activeLogicalProcessToken ||
          task.suspendKind != suspendKind)
        continue;
      if (!append(task.id, task.waitSize, designTaskWait(task)))
        return TALOS_RT_INVALID_FRAME;
    }
    outProcesses = std::move(processes);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status
talos_rt_vpi_bind_native_callsite(talos_rt_context *context,
                                  talos_rt_process_instance_v1 *callee,
                                  uint64_t callID, uint64_t preparedCallID) {
  if (!context || !callee || !callee->descriptor || callID > INT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *metadata = processMetadata(callee);
  if (metadata->magic != kProcessAllocationMagic ||
      callee->lifecycle != TALOS_RT_PROCESS_READY)
    return TALOS_RT_INVALID_FRAME;
  if (context->vpiState) {
    if (callID != preparedCallID)
      return TALOS_RT_INVALID_FRAME;
    if (callID) {
      auto status = talos_rt_cached_vpi_call_target(
          context, callID, callee->descriptor->handle.id);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
    }
  }
  metadata->vpiSourceCallID = callID;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_vpi_activation_callsite(talos_rt_context *context,
                                                 uint64_t *outCallID) {
  if (outCallID)
    *outCallID = 0;
  if (!context || !outCallID)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  if (context->activeNativeProcess) {
    auto *metadata = processMetadata(context->activeNativeProcess);
    if (metadata->magic != kProcessAllocationMagic)
      return TALOS_RT_INVALID_FRAME;
    *outCallID = metadata->vpiSourceCallID;
    return TALOS_RT_OK;
  }
  if (context->activeDesignTask) {
    *outCallID = context->activeDesignTask->vpiSourceCallID;
    return TALOS_RT_OK;
  }
  return TALOS_RT_INVALID_LIFECYCLE;
}

talos_rt_status
talos_rt_logical_process_origin(talos_rt_context *context,
                                uint64_t logicalProcess,
                                uint64_t *outCodeUnit) noexcept {
  if (!context || !logicalProcess || !outCodeUnit)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCodeUnit = UINT64_MAX;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (logicalProcess & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
      const uint64_t token =
          logicalProcess & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      auto found = context->scheduledProcessIndices.find(token);
      if (found == context->scheduledProcessIndices.end() ||
          found->second >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_HANDLE;
      const auto &process = context->scheduledProcesses[found->second];
      if (process.token != token || !process.instance ||
          context->killedNativeProcesses.count(token) ||
          context->terminatedNativeProcesses.count(token))
        return TALOS_RT_INVALID_HANDLE;
      const auto *origin =
          process.callers.empty() ? process.instance : process.callers.front();
      if (!origin || !origin->descriptor)
        return TALOS_RT_INVALID_HANDLE;
      *outCodeUnit = origin->descriptor->handle.id;
      return TALOS_RT_OK;
    }
    // Executing bytecode tasks are temporarily removed from the scheduler
    // vector. Their active record retains the same outermost activation.
    const ScheduledDesignTask *task = nullptr;
    if (context->activeLogicalProcessToken == logicalProcess &&
        context->activeDesignTask &&
        context->activeDesignTask->id == logicalProcess) {
      task = context->activeDesignTask;
    } else {
      auto found = context->scheduledDesignTaskIndices.find(logicalProcess);
      if (found != context->scheduledDesignTaskIndices.end() &&
          found->second < context->scheduledDesignTasks.size())
        task = &context->scheduledDesignTasks[found->second];
    }
    if (!task || task->id != logicalProcess || task->terminated)
      return TALOS_RT_INVALID_HANDLE;
    const uint32_t function =
        task->callers.empty() ? task->function : task->callers.front().function;
    const auto &image = context->designBytecodeImage;
    if (function >= image.functionCount)
      return TALOS_RT_INVALID_DESIGN;
    *outCodeUnit = talos::designbytecode::functionAt(image, function).id;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

// Query only the blocked portion of a wait. A process whose event occurrence
// is already latched may still be queued (or explicitly suspended), but it is
// no longer waiting on that event. This inspection does not evaluate observers
// or mutate scheduler readiness, subscriptions, or event generations.
talos_rt_status
talos_rt_named_event_waiters(talos_rt_context *context, uint64_t eventID,
                             std::vector<uint64_t> &outProcesses) {
  outProcesses.clear();
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (eventID == UINT64_MAX)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    std::vector<uint64_t> processes;
    auto inspect = [&](uint64_t token, uint32_t suspendKind,
                       const uint8_t *frame, uint64_t frameSize,
                       uint64_t waitOffset, uint64_t waitSize,
                       const std::vector<uint64_t> &generations,
                       uint32_t orderIndex, bool orderReady,
                       bool signalTriggered,
                       const talos_rt_execution_descriptor_v1 *execution) {
      if (suspendKind != TALOS_RT_SUSPEND_EVENT &&
          suspendKind != TALOS_RT_SUSPEND_EVENT_ORDER &&
          suspendKind != TALOS_RT_SUSPEND_OBSERVER)
        return true;
      if (!frame || waitOffset > frameSize ||
          waitSize > frameSize - waitOffset ||
          waitOffset % alignof(talos_rt_wait_record_v1) != 0)
        return false;
      const uint8_t *bytes = frame + waitOffset;
      bool matches = false;
      if (suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
        if (waitSize < sizeof(talos_rt_computed_wait_record_v1))
          return false;
        const auto *wait =
            reinterpret_cast<const talos_rt_computed_wait_record_v1 *>(bytes);
        if (!talos_rt_validate_computed_wait_record(execution, wait, waitSize))
          return false;
        if (signalTriggered)
          return true;
        const auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
            wait, wait->observers_offset, wait->observer_count);
        const auto *dependencies =
            computedWaitSpan<talos_rt_computed_dependency_v1>(
                wait, wait->dependencies_offset, wait->dependency_count);
        const auto *clauses = computedWaitSpan<talos_rt_computed_clause_v1>(
            wait, wait->clauses_offset, wait->clause_count);
        // An iff condition is evaluated when its primary occurs; events
        // mentioned only by that condition do not awaken the process.
        for (uint32_t index = 0; index != wait->clause_count; ++index) {
          const auto &primary = observers[clauses[index].primary_observer];
          for (uint32_t offset = 0; offset != primary.dependency_count;
               ++offset) {
            const auto &dependency =
                dependencies[primary.dependency_begin + offset];
            matches |= dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT &&
                       dependency.stable_id == eventID;
          }
        }
      } else {
        if (waitSize < sizeof(talos_rt_wait_record_v1))
          return false;
        const auto *wait =
            reinterpret_cast<const talos_rt_wait_record_v1 *>(bytes);
        if (wait->version != TALOS_RT_VERSION || wait->kind != suspendKind ||
            (wait->flags != 0 && (suspendKind != TALOS_RT_SUSPEND_EVENT ||
                                  wait->flags != TALOS_RT_WAIT_CONDITION)) ||
            wait->payload != 0 || wait->auxiliary != 0 || wait->count == 0 ||
            wait->count >
                (waitSize - sizeof(*wait)) / sizeof(talos_rt_wait_entry_v1))
          return false;
        const auto *entries = waitEntries(wait);
        for (uint32_t index = 0; index != wait->count; ++index)
          if (entries[index].edge != TALOS_RT_WAIT_EDGE_NONE ||
              entries[index].reserved != 0)
            return false;
        uint32_t first = 0;
        if (suspendKind == TALOS_RT_SUSPEND_EVENT_ORDER) {
          if (orderIndex > wait->count)
            return false;
          if (orderReady)
            return true;
          if (orderIndex == wait->count)
            return false;
          first = orderIndex;
        } else {
          if (generations.size() != wait->count)
            return false;
          for (uint32_t index = 0; index != wait->count; ++index) {
            auto found = context->events.find(entries[index].stable_id);
            uint64_t generation =
                found == context->events.end() ? 0 : found->second.generation;
            if (generation != generations[index])
              return true;
          }
        }
        for (uint32_t index = first; index != wait->count; ++index)
          matches |= entries[index].stable_id == eventID;
      }
      // Each scheduler record contributes once; native tokens have a disjoint
      // tag and both scheduler inventories enforce unique process identities.
      if (matches)
        processes.push_back(token);
      return true;
    };
    for (const ScheduledProcess &process : context->scheduledProcesses) {
      const uint64_t token =
          TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token;
      if (!process.instance || !process.started ||
          process.instance == context->activeNativeProcess ||
          token == context->activeLogicalProcessToken)
        continue;
      if (!inspect(
              token, process.suspendKind,
              static_cast<const uint8_t *>(process.instance->frame),
              process.instance->frame_size, process.waitOffset,
              process.waitSize, process.waitGenerations, process.waitOrderIndex,
              process.waitOrderReady || process.waitOrderFailed,
              process.signalTriggered, process.instance->descriptor->execution))
        return TALOS_RT_INVALID_FRAME;
    }
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated || !task.started ||
          task.id == context->activeLogicalProcessToken)
        continue;
      if (task.scratchOffset > task.frame.size() ||
          !inspect(task.id, task.suspendKind, task.frame.data(),
                   task.scratchOffset, task.waitOffset, task.waitSize,
                   task.waitGenerations, task.waitOrderIndex,
                   task.waitOrderReady || task.waitOrderFailed,
                   task.signalTriggered, context->execution))
        return TALOS_RT_INVALID_FRAME;
    }
    outProcesses = std::move(processes);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

bool talos_rt_initialize_event_order_wait_unlocked(
    talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    uint32_t &index, bool &ready, bool &failed) {
  index = 0;
  ready = false;
  failed = false;
  if (!context || !wait || wait->kind != TALOS_RT_SUSPEND_EVENT_ORDER ||
      wait->count == 0)
    return false;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  auto triggeredThisSlot = [&](uint64_t stableID) {
    auto found = context->events.find(stableID);
    return found != context->events.end() && found->second.generation != 0 &&
           found->second.lastTriggeredTime == context->schedulerTime;
  };

  // IEEE 1800-2017 15.5.4 permits only the first event to consume the
  // persistent triggered state. Any later event already triggered in this
  // slot therefore determines an immediate out-of-order failure.
  for (uint32_t later = 1; later != wait->count; ++later) {
    if (triggeredThisSlot(entries[later].stable_id)) {
      ready = true;
      failed = true;
      return true;
    }
  }
  if (triggeredThisSlot(entries[0].stable_id)) {
    index = 1;
    ready = wait->count == 1;
  }
  return true;
}

static bool updateEventOrderWait(const talos_rt_wait_record_v1 *wait,
                                 uint64_t stableID, uint32_t &index,
                                 bool &ready, bool &failed) {
  if (!wait || wait->kind != TALOS_RT_SUSPEND_EVENT_ORDER || wait->count == 0 ||
      index >= wait->count)
    return false;
  if (ready)
    return true;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);

  if (entries[index].stable_id == stableID) {
    ++index;
    if (index == wait->count) {
      ready = true;
      return true;
    }
    // One occurrence cannot satisfy two positions. Because the later alias
    // now has persistent triggered state, it is already out of order at the
    // point the expected occurrence was consumed.
    for (uint32_t later = index; later != wait->count; ++later) {
      if (entries[later].stable_id == stableID) {
        ready = true;
        failed = true;
        return true;
      }
    }
    return true;
  }
  for (uint32_t later = index + 1; later != wait->count; ++later) {
    if (entries[later].stable_id == stableID) {
      ready = true;
      failed = true;
      return true;
    }
  }
  // Repetitions of an event already consumed in the prescribed order are
  // explicitly harmless. Events outside the inventory are irrelevant.
  return true;
}

// A named event unblocks each process already waiting on it (15.5.1,
// 15.5.2). The saved generations also tell a rebuilt index which waits have
// already fired, even after a second trigger in the same slot.
static bool eventWaitReady(const talos_rt_context &context,
                           const ScheduledProcess &process,
                           const talos_rt_wait_record_v1 *wait) {
  if (!wait || process.waitGenerations.size() != wait->count)
    return false;
  const auto *entries = waitEntries(wait);
  for (uint32_t index = 0; index != wait->count; ++index) {
    auto found = context.events.find(entries[index].stable_id);
    uint64_t generation =
        found == context.events.end() ? 0 : found->second.generation;
    if (generation != process.waitGenerations[index])
      return true;
  }
  return false;
}

bool talos_rt_notify_event_order_waiters_unlocked(talos_rt_context *context,
                                                  uint64_t stableID) {
  if (!context)
    return false;
  // A process that suspend() suspended while it waits is desensitized to the
  // events until resume() (IEEE 1800-2023 9.7).
  for (ScheduledProcess &process : context->scheduledProcesses) {
    if (!process.instance || process.explicitlySuspended)
      continue;
    if (process.suspendKind == TALOS_RT_SUSPEND_EVENT) {
      // All triggers, including NBA updates, come through this walk. Leave
      // sleepers out of subsequent selections. A running process may already
      // be reusing the frame of its previous wait (15.5.2).
      if (process.instance == context->activeNativeProcess ||
          process.phase != (context->schedulerRunningFinals ? 1u : 0u))
        continue;
      const auto *wait = currentWait(process);
      if (!wait || process.waitGenerations.size() != wait->count)
        continue;
      const auto *entries = waitEntries(wait);
      for (uint32_t i = 0; i != wait->count; ++i) {
        if (entries[i].stable_id != stableID)
          continue;
        // resume() can already have put the token back in the poll set.
        // Its readiness still changes the order of a running batch.
        auto added = context->nativePollCandidates.insert(process.token);
        talos_rt_record_native_ready_publication_unlocked(
            context, process.token, added.second);
        break;
      }
      continue;
    }
    if (process.suspendKind != TALOS_RT_SUSPEND_EVENT_ORDER ||
        process.waitOrderReady)
      continue;
    if (!updateEventOrderWait(currentWait(process), stableID,
                              process.waitOrderIndex, process.waitOrderReady,
                              process.waitOrderFailed)) {
      context->schedulerStatus = TALOS_RT_INVALID_FRAME;
      return false;
    }
  }
  for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
    if (task.terminated || task.suspendKind != TALOS_RT_SUSPEND_EVENT_ORDER ||
        task.waitOrderReady || task.explicitlySuspended)
      continue;
    if (!updateEventOrderWait(designTaskWait(task), stableID,
                              task.waitOrderIndex, task.waitOrderReady,
                              task.waitOrderFailed)) {
      context->schedulerStatus = TALOS_RT_INVALID_FRAME;
      return false;
    }
  }
  return true;
}

// Calls `drop` once for each waiter, in arrival order.
template <typename Drop>
static void eraseMailboxWaiters(std::vector<MailboxWaiter> &waiters,
                                Drop drop) {
  waiters.erase(
      std::remove_if(waiters.begin(), waiters.end(),
                     [&](const MailboxWaiter &entry) { return drop(entry); }),
      waiters.end());
}

static bool mailboxWaiterLive(talos_rt_context *context,
                              const MailboxWaiter &waiter) {
  if (waiter.native) {
    const ScheduledProcess *process =
        findScheduledProcess(context, waiter.token);
    return process && process->instance &&
           process->suspendKind == TALOS_RT_SUSPEND_MAILBOX &&
           process->waitSequence == waiter.sequence;
  }
  const ScheduledDesignTask *task = findDesignTask(context, waiter.token);
  return task && !task->terminated &&
         task->suspendKind == TALOS_RT_SUSPEND_MAILBOX &&
         task->waitSequence == waiter.sequence;
}

talos_rt_status talos_rt_mailbox_wait_enqueue(talos_rt_context *context,
                                              const MailboxWaiter &waiter) {
  auto &waiters = context->mailboxWaiters;
  // Killed processes leave stale entries; drop them before growing.
  if (waiters.size() == waiters.capacity())
    eraseMailboxWaiters(waiters, [&](const MailboxWaiter &entry) {
      return !mailboxWaiterLive(context, entry);
    });
  TALOS_RT_TRY { waiters.push_back(waiter); }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
  return TALOS_RT_OK;
}

void talos_rt_mailbox_drop_cancelled_waiters(talos_rt_context *context) {
  std::unique_lock<TalosContextMutex> lock(context->mutex);
  while (!context->mailboxWaiters.empty()) {
    auto &waiters = context->mailboxWaiters;
    auto stale =
        std::find_if(waiters.begin(), waiters.end(), [&](const auto &entry) {
          return !mailboxWaiterLive(context, entry);
        });
    if (stale == waiters.end())
      return;
    talos_rt_object_v1 *mailbox = stale->mailbox;
    waiters.erase(stale);
    // The notification takes the transaction lock first.
    lock.unlock();
    talos_rt_mailbox_message_returned(mailbox);
    lock.lock();
  }
}

MailboxView talos_rt_mailbox_view(talos_rt_context *context,
                                  talos_rt_object_v1 *mailbox, uint32_t kind,
                                  uint64_t sequence, uint64_t limit) {
  MailboxView view;
  const bool putting = kind == TALOS_RT_WAIT_MAILBOX_NOT_FULL;
  // The entries are in arrival order.
  for (const MailboxWaiter &entry : context->mailboxWaiters) {
    bool put = entry.kind == TALOS_RT_WAIT_MAILBOX_NOT_FULL;
    if (entry.mailbox != mailbox || (put && !putting))
      continue;
    // Every blocked get frees the room of the message kept for it, so a put
    // counts the later ones too.
    if (entry.sequence >= sequence && (put || !putting)) {
      if (putting)
        continue;
      break;
    }
    if (!mailboxWaiterLive(context, entry))
      continue;
    if (put) {
      view.putPending = true;
      break;
    }
    if (entry.kind == TALOS_RT_WAIT_MAILBOX_PEEK) {
      view.peekPending = true;
      continue;
    }
    view.peekPending = false;
    if (++view.position >= limit)
      break;
  }
  return view;
}

MailboxView talos_rt_mailbox_operation_view(talos_rt_object_v1 *mailbox,
                                            uint32_t operation) {
  talos_rt_context *context = talos_rt_managed_object_context(mailbox);
  if (!context)
    return {};
  ContextMutexLock lock(context);
  auto &grant = context->mailboxGrant;
  if (grant.mailbox == mailbox) {
    // An untyped get checks the message type with one peek first. After a
    // mismatch it takes nothing, and the next operation, which also starts
    // with a peek, is a new one.
    bool checks = grant.kind == TALOS_RT_WAIT_MAILBOX_NOT_EMPTY &&
                  operation == TALOS_RT_WAIT_MAILBOX_PEEK && !grant.checked;
    if (grant.process == context->activeLogicalProcessToken &&
        (checks || grant.kind == operation)) {
      if (checks)
        grant.checked = true;
      else
        grant.mailbox = nullptr;
      return grant.view;
    }
    grant.mailbox = nullptr;
  }
  if (context->mailboxWaiters.empty())
    return {};
  return talos_rt_mailbox_view(context, mailbox, operation);
}

void talos_rt_mailbox_wait_grant(talos_rt_context *context,
                                 const talos_rt_wait_record_v1 *wait,
                                 uint64_t process, uint64_t &sequence) {
  if (!wait || wait->count != 1 || sequence == 0)
    return;
  talos_rt_object_v1 *mailbox =
      talos_rt_object_from_managed_word(waitEntries(wait)[0].stable_id);
  context->mailboxGrant = {
      mailbox, wait->flags, process, /*checked=*/false,
      talos_rt_mailbox_view(context, mailbox, wait->flags, sequence)};
  eraseMailboxWaiters(context->mailboxWaiters, [&](const MailboxWaiter &entry) {
    return entry.sequence == sequence;
  });
  // The waiters behind this one may be ready now.
  context->mailboxGeneration.fetch_add(1, std::memory_order_acq_rel);
  sequence = 0;
}

static talos_rt_status
semaphoreQueuedAcquisitionReady(talos_rt_context *context,
                                talos_rt_object_v1 *semaphore, bool &ready) {
  ready = false;
  uint64_t firstSequence = UINT64_MAX;
  const talos_rt_wait_record_v1 *first = nullptr;
  auto consider = [&](bool live, uint32_t suspendKind, uint64_t sequence,
                      const talos_rt_wait_record_v1 *wait) {
    if (live && suspendKind == TALOS_RT_SUSPEND_SEMAPHORE && sequence != 0 &&
        sequence < firstSequence && semaphoreWaitTargets(wait, semaphore)) {
      firstSequence = sequence;
      first = wait;
    }
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    consider(process.instance != nullptr &&
                 process.instance != context->activeNativeProcess,
             process.suspendKind, process.waitSequence, currentWait(process));
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    consider(!task.terminated, task.suspendKind, task.waitSequence,
             designTaskWait(task));
  if (!first)
    return TALOS_RT_OK;
  if (first->flags != 0 || first->payload > UINT32_MAX ||
      static_cast<int32_t>(first->payload) < 0 || first->auxiliary != 0)
    return TALOS_RT_INVALID_FRAME;
  return talos_rt_semaphore_keys_ready(
      semaphore, static_cast<int32_t>(first->payload), ready);
}

talos_rt_status talos_rt_semaphore_wait_ready(talos_rt_context *context,
                                              talos_rt_object_v1 *semaphore,
                                              int32_t keys,
                                              uint64_t waitSequence,
                                              bool &ready) {
  ready = false;
  if (!context || !semaphore || waitSequence == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  auto isEarlier = [&](uint32_t suspendKind, uint64_t sequence,
                       const talos_rt_wait_record_v1 *wait) {
    if (suspendKind != TALOS_RT_SUSPEND_SEMAPHORE || sequence == 0 ||
        sequence >= waitSequence || !wait || wait->count != 1)
      return false;
    const talos_rt_wait_entry_v1 *entry = waitEntries(wait);
    return talos_rt_object_from_managed_word(entry[0].stable_id) == semaphore;
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance && isEarlier(process.suspendKind, process.waitSequence,
                                      currentWait(process)))
      return TALOS_RT_OK;
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
    if (!task.terminated &&
        isEarlier(task.suspendKind, task.waitSequence, designTaskWait(task)))
      return TALOS_RT_OK;
  }
  return talos_rt_semaphore_keys_ready(semaphore, keys, ready);
}

extern "C" talos_rt_status
talos_rt_v1_semaphore_try_get(talos_rt_object_v1 *semaphore, int32_t keys,
                              uint32_t *outSuccess) {
  if (!outSuccess)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!semaphore)
    return TALOS_RT_NULL_HANDLE;
  *outSuccess = 0;
  if (keys < 0)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_context *context = talos_rt_managed_object_context(semaphore);
  if (!context)
    return TALOS_RT_INVALID_HANDLE;
  ContextMutexLock lock(context);
  if (keys != 0) {
    bool queuedAcquisitionReady = false;
    talos_rt_status status = semaphoreQueuedAcquisitionReady(
        context, semaphore, queuedAcquisitionReady);
    if (status != TALOS_RT_OK || queuedAcquisitionReady)
      return status;
  }
  return talos_rt_semaphore_try_get_raw(semaphore, keys, outSuccess);
}

talos_rt_status
talos_rt_semaphore_wait_acquire(const talos_rt_wait_record_v1 *wait,
                                bool &acquired) {
  acquired = false;
  if (!wait || wait->flags != 0 || wait->count != 1 ||
      wait->payload > UINT32_MAX || static_cast<int32_t>(wait->payload) < 0 ||
      wait->auxiliary != 0)
    return TALOS_RT_INVALID_FRAME;
  const talos_rt_wait_entry_v1 *entry = waitEntries(wait);
  uint32_t success = 0;
  talos_rt_status status = talos_rt_semaphore_try_get_raw(
      talos_rt_object_from_managed_word(entry[0].stable_id),
      static_cast<int32_t>(wait->payload), &success);
  acquired = success != 0;
  return status;
}

// IEEE 1800-2023 9.7: await() returns once its process terminates; 9.3.2,
// Table 9-1: join waits for every spawned process, join_any for one.
static bool terminationWaitReady(const talos_rt_context &context, uint32_t kind,
                                 const talos_rt_wait_record_v1 &wait) {
  const talos_rt_wait_entry_v1 *entries = waitEntries(&wait);
  if (kind == TALOS_RT_SUSPEND_AWAIT)
    return wait.count == 1 &&
           talos_rt_logical_process_terminated(&context, entries[0].stable_id);
  bool ready = wait.flags == 0;
  for (uint32_t index = 0; index != wait.count; ++index) {
    bool terminated =
        talos_rt_logical_process_terminated(&context, entries[index].stable_id);
    if (wait.flags == 0)
      ready &= terminated;
    else
      ready |= terminated;
  }
  return ready;
}

static bool terminationWait(uint32_t kind) {
  return kind == TALOS_RT_SUSPEND_AWAIT || kind == TALOS_RT_SUSPEND_JOIN;
}

// These wakes persist until the process runs. External changes to a wait
// (suspend, resume or disable) invalidate the selection (4.5, 9.7).
static bool latchedWake(const ScheduledProcess &process, bool signal) {
  return signal || process.suspendKind == TALOS_RT_SUSPEND_EVENT ||
         terminationWait(process.suspendKind);
}

template <bool RecordSchedulerEffects>
__attribute__((always_inline)) static inline bool
nativeWaitReadyImpl(talos_rt_context &context,
                    const ScheduledProcess &process) {
  if constexpr (RecordSchedulerEffects)
    if (context.signalDiagnosticsEnabled)
      ++context.signalDiagnostics.readinessCalls;
  const talos_rt_wait_record_v1 *wait = currentWait(process);
  if (!wait)
    return false;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  switch (process.suspendKind) {
  case TALOS_RT_SUSPEND_OBSERVER:
    return process.signalTriggered;
  case TALOS_RT_SUSPEND_EVENT:
    return eventWaitReady(context, process, wait);
  case TALOS_RT_SUSPEND_EVENT_ORDER:
    return process.waitOrderReady;
  case TALOS_RT_SUSPEND_MAILBOX: {
    if (wait->count != 1)
      return false;
    uint64_t generation = talos_rt_mailbox_generation(context);
    if (talos_rt_mailbox_wait_granted(process.waitGenerations))
      return true;
    if (talos_rt_mailbox_wait_unchanged(generation, process.waitGenerations))
      return false;
    talos_rt_object_v1 *mailbox =
        talos_rt_object_from_managed_word(entries[0].stable_id);
    bool ready = false;
    talos_rt_status status = talos_rt_mailbox_wait_ready(
        &context, mailbox, wait->flags, process.waitSequence, ready);
    if constexpr (RecordSchedulerEffects) {
      if (status != TALOS_RT_OK)
        context.schedulerStatus = status;
      else
        // The scheduler's own record (the inventory is not const).
        talos_rt_mailbox_wait_note(
            context, mailbox, wait->flags, ready, generation,
            const_cast<std::vector<uint64_t> &>(process.waitGenerations));
    }
    return status == TALOS_RT_OK && ready;
  }
  case TALOS_RT_SUSPEND_SEMAPHORE: {
    if (wait->count != 1 || wait->payload > UINT32_MAX)
      return false;
    bool ready = false;
    talos_rt_status status = talos_rt_semaphore_wait_ready(
        &context, talos_rt_object_from_managed_word(entries[0].stable_id),
        static_cast<int32_t>(wait->payload), process.waitSequence, ready);
    if constexpr (RecordSchedulerEffects)
      if (status != TALOS_RT_OK)
        context.schedulerStatus = status;
    return status == TALOS_RT_OK && ready;
  }
  case TALOS_RT_SUSPEND_AWAIT:
  case TALOS_RT_SUSPEND_JOIN:
    return terminationWaitReady(context, process.suspendKind, *wait);
  case TALOS_RT_SUSPEND_FRONTIER:
    return process.observedEpoch != context.schedulerEpoch;
  case TALOS_RT_SUSPEND_CHILDREN:
    return !hasLiveChildUnlocked(&context,
                                 kNativeLogicalProcessTag | process.token);
  case TALOS_RT_SUSPEND_FOREVER:
    return false;
  default:
    return false;
  }
}

template <typename Scheduled>
static bool signalWaitTriggered(const Scheduled &scheduled) {
  return scheduled.signalTriggered ||
         (scheduled.signalLatch && scheduled.signalLatch->triggered);
}

template <bool RecordSchedulerEffects>
__attribute__((always_inline)) static inline bool
nativeProcessReadyImpl(talos_rt_context &context,
                       const ScheduledProcess &process) {
  if (!schedulerRegionEligible(&context, process.queuedRegion))
    return false;
  if (process.explicitlySuspended)
    return false;
  if (!process.started || process.suspendKind == TALOS_RT_SUSPEND_NONE)
    return true;
  if (process.suspendKind == TALOS_RT_SUSPEND_DELAY)
    return process.wakeTime <= context.schedulerTime;
  // Signal subscriptions are installed only after action/wait validation.
  // Publications latch their readiness; the serialized wait is needed again
  // when adopting a new suspension, not on every ready-queue comparison.
  // Keep this path ahead of wait-probe diagnostics, as installed nodes were
  // before unification. All executors now use the same constant-time check.
  if (process.suspendKind == TALOS_RT_SUSPEND_CHANGE ||
      process.suspendKind == TALOS_RT_SUSPEND_EDGE)
    return signalWaitTriggered(process);
  return nativeWaitReadyImpl<RecordSchedulerEffects>(context, process);
}

bool nativeProcessReady(talos_rt_context &context,
                        const ScheduledProcess &process) {
  return nativeProcessReadyImpl<true>(context, process);
}

talos_rt_status promoteInactiveResumptionsUnlocked(talos_rt_context *context,
                                                   uint32_t region) {
  // IEEE 1800-2023 4.4/4.5 and IEEE 1801-2018 6.50/9.7: promote the
  // currently pending queue as a batch. A second #0 issued by one of these
  // actors must follow its already-pending siblings and their Active routing.
  uint32_t target = schedulerCohortRegion(region);
  auto visitNative = [&](auto visit) {
    return visitInactiveCandidates(
        context, region, context->scheduledProcesses,
        context->scheduledProcessIndices, context->nativePollCandidates,
        &ScheduledProcess::token, visit);
  };
  // Run one clock and settle its Active wakes before promoting any #0,
  // including those of the other tier (IEEE 1800-2023 4.5, 4.7).
  if (region == TALOS_RT_REGION_INACTIVE) {
    auto resumeClock = [&](auto &process) {
      if (process.observedResumption != ObservedResumption::DeferredClock ||
          process.explicitlySuspended || !signalWaitTriggered(process))
        return false;
      process.queuedRegion = target;
      process.observedResumption = ObservedResumption::Ordinary;
      if (++context->schedulerSelectionGeneration == 0)
        context->schedulerSelectionGeneration = 1;
      return true;
    };
    if (visitNative([&](auto &p) { return p.instance && resumeClock(p); }) ||
        visitInactiveCandidates(
            context, region, context->scheduledDesignTasks,
            context->scheduledDesignTaskIndices, context->designPollCandidates,
            &ScheduledDesignTask::id,
            [&](auto &t) { return !t.terminated && resumeClock(t); })) {
      return TALOS_RT_OK;
    }
  }
  bool promoted = false;
  visitNative([&](ScheduledProcess &process) {
    if (process.instance && nativeProcessReadyImpl<false>(*context, process)) {
      process.queuedRegion = target;
      promoted = true;
    }
    return false;
  });
  talos_rt_status status = talos_rt_promote_inactive_design_tasks_unlocked(
      context, region, promoted);
  if (status != TALOS_RT_OK)
    return status;
  auto promoteUpdates = [&](auto &entries) {
    for (auto &entry : entries)
      if (entry.dueTime <= context->schedulerTime &&
          entry.execRegion == region) {
        entry.execRegion = target;
        if constexpr (std::is_same_v<std::decay_t<decltype(entry)>,
                                     ScheduledNBA>)
          context->scheduledNBARegionLowerBound =
              std::min(context->scheduledNBARegionLowerBound, target);
        promoted = true;
      }
  };
  promoteUpdates(context->scheduledNBAs);
  promoteUpdates(context->scheduledDesignNBAs);
  promoteUpdates(context->scheduledDesignEvents);
  if (auto *replaceable = talos_rt_replaceable_events(context))
    for (auto &entry : replaceable->calendar)
      if (entry.first.first <= context->schedulerTime &&
          entry.second.execRegion == region) {
        entry.second.execRegion = target;
        promoted = true;
      }
  if (promoted) {
    if (context->schedulerCohortEnabled) {
      status = nextSchedulerCohortUnlocked(context, target);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (++context->schedulerSelectionGeneration == 0)
      context->schedulerSelectionGeneration = 1;
  }
  return TALOS_RT_OK;
}

static PostObservedPromotion
promotePostObservedProcess(talos_rt_context &context, uint64_t token) {
  ScheduledProcess *process = findScheduledProcess(&context, token);
  if (!process || !process->instance || !process->postObserved() ||
      process->queuedRegion != TALOS_RT_REGION_OBSERVED)
    return PostObservedPromotion::Stale;
  if (!nativeProcessReadyImpl<false>(context, *process))
    return PostObservedPromotion::Waiting;
  process->queuedRegion = process->homeRegion;
  process->observedResumption = ObservedResumption::Promoted;
  context.nativePollCandidates.insert(token);
  return PostObservedPromotion::Promoted;
}

void talos_rt_promote_post_observed_resumptions_unlocked(
    talos_rt_context *context) {
  // The active region set ended; the Observed region was processed.
  talos_rt_observed_region_passed_unlocked(context);
  std::vector<uint64_t> &pending = context->postObservedResumptions;
  if (context->postObservedMayRepeat) [[unlikely]] {
    std::sort(pending.begin(), pending.end());
    pending.erase(std::unique(pending.begin(), pending.end()), pending.end());
    context->postObservedMayRepeat = false;
  }
  size_t kept = 0;
  bool promoted = false;
  for (uint64_t logical : pending) {
    PostObservedPromotion result =
        (logical & kNativeLogicalProcessTag) != 0
            ? promotePostObservedProcess(*context,
                                         logical & ~kNativeLogicalProcessTag)
            : talos_rt_promote_post_observed_design_task_unlocked(context,
                                                                  logical);
    if (result == PostObservedPromotion::Waiting)
      pending[kept++] = logical;
    promoted |= result == PostObservedPromotion::Promoted;
  }
  pending.resize(kept);
  if (promoted) {
    // IEEE 1800-2023 4.4/4.5: Post-Observed returns to a new Active
    // evaluation cycle even when no Observed actor or NBA ran in between.
    if (context->schedulerCohortEnabled)
      nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_ACTIVE);
    if (++context->schedulerSelectionGeneration == 0)
      context->schedulerSelectionGeneration = 1;
  }
}

bool talos_rt_promote_observed_end_unlocked(talos_rt_context *context,
                                            uint64_t selected) {
  bool promoted =
      talos_rt_promote_observed_end_design_tasks_unlocked(context, selected);
  for (uint64_t token : context->nativePollCandidates) {
    if ((kNativeLogicalProcessTag | token) == selected)
      continue;
    ScheduledProcess *process = findScheduledProcess(context, token);
    if (!process || !process->instance ||
        process->observedResumption != ObservedResumption::End ||
        process->queuedRegion != TALOS_RT_REGION_OBSERVED ||
        !nativeProcessReadyImpl<false>(*context, *process))
      continue;
    process->urgent = true;
    promoted = true;
  }
  if (promoted && ++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
  return promoted;
}

/// Whether an exact index publishes the process's readiness, so the poll
/// candidates need not hold it: a signal subscription latches its trigger, and
/// the delay calendar admits a future delay when that time slot begins (see
/// admitDueProcessDelaysUnlocked). Readiness never depends on visiting such a
/// process earlier (IEEE 1800-2023 4.4-4.5).
__attribute__((always_inline)) static inline bool
indexedBlocked(const talos_rt_context &context,
               const ScheduledProcess &process) {
  if (!process.instance || !process.started || process.signalTriggered)
    return false;
  // A validated permanent wait has no wake source. The process remains
  // in the token map for status, disable and parent/child bookkeeping.
  if (process.suspendKind == TALOS_RT_SUSPEND_FOREVER)
    return true;
  if (process.suspendKind == TALOS_RT_SUSPEND_EVENT)
    return !eventWaitReady(context, process, currentWait(process));
  // Only Active-phase delays are kept in the calendar heap.
  if (process.suspendKind == TALOS_RT_SUSPEND_DELAY)
    return process.phase == 0 && (process.explicitlySuspended ||
                                  process.wakeTime > context.schedulerTime);
  bool signalSuspend = process.suspendKind == TALOS_RT_SUSPEND_CHANGE ||
                       process.suspendKind == TALOS_RT_SUSPEND_EDGE;
  if (signalSuspend || process.suspendKind == TALOS_RT_SUSPEND_OBSERVER)
    return !process.signalLatch || !process.signalLatch->triggered;
  return terminationWait(process.suspendKind) &&
         process.terminationParkSerial != 0;
}

void talos_rt_park_termination_wait_unlocked(talos_rt_context *context,
                                             ScheduledProcess &process) {
  process.terminationParkSerial = 0;
  if (!process.instance || !terminationWait(process.suspendKind))
    return;
  const talos_rt_wait_record_v1 *wait = currentWait(process);
  if (!wait || terminationWaitReady(*context, process.suspendKind, *wait))
    return;
  uint64_t serial = context->nextTerminationParkSerial++;
  if (serial == 0)
    return;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  bool registered = false;
  TALOS_RT_TRY {
    for (uint32_t index = 0; index != wait->count; ++index) {
      uint64_t awaited = entries[index].stable_id;
      if (awaited == 0 || talos_rt_logical_process_terminated(context, awaited))
        continue;
      auto &list = context->terminationWaiters[awaited];
      if (list.waiters.size() >= list.compactAt) {
        auto stale = [&](const std::pair<uint64_t, uint64_t> &entry) {
          const ScheduledProcess *waiter =
              findLiveScheduledProcess(context, entry.first);
          return !waiter || waiter->terminationParkSerial != entry.second;
        };
        list.waiters.erase(
            std::remove_if(list.waiters.begin(), list.waiters.end(), stale),
            list.waiters.end());
        list.compactAt = std::max<size_t>(8, 2 * list.waiters.size());
      }
      list.waiters.emplace_back(process.token, serial);
      registered = true;
    }
  }
  // Entries already added stay stale; the process remains a poll candidate.
  TALOS_RT_CATCH(const std::bad_alloc &) { return; }
  if (registered)
    process.terminationParkSerial = serial;
}

bool talos_rt_record_termination_unlocked(
    talos_rt_context *context, uint64_t logicalToken,
    const talos_rt_random_state_v1 &randomState) {
  // A handle can ask a finished process for its random state (18.13.4), and
  // the caller of an import call goes on with the state the exported task it
  // entered left (18.14.1, 35.5.1.5). Any other process keeps only its status.
  TerminatedTokenSet &terminated =
      (logicalToken & kNativeLogicalProcessTag) != 0
          ? context->terminatedNativeProcesses
          : context->terminatedDesignTasks;
  uint64_t token = logicalToken & ~kNativeLogicalProcessTag;
  bool keepsRandomState =
      context->exposedProcessHandles.erase(logicalToken) != 0 ||
      std::any_of(context->dpiHostActivations.begin(),
                  context->dpiHostActivations.end(), [&](const auto &host) {
                    return host.exportTask == logicalToken;
                  });
  bool inserted = keepsRandomState
                      ? terminated.insert(token, randomState).second
                      : terminated.insert(token).second;
  if (!inserted || context->terminationWaiters.empty())
    return inserted;
  auto found = context->terminationWaiters.find(logicalToken);
  if (found == context->terminationWaiters.end())
    return inserted;
  std::vector<std::pair<uint64_t, uint64_t>> waiters =
      std::move(found->second.waiters);
  context->terminationWaiters.erase(found);
  for (auto [token, serial] : waiters) {
    ScheduledProcess *waiter = findLiveScheduledProcess(context, token);
    if (!waiter || waiter->terminationParkSerial != serial)
      continue;
    // A process that left its wait without adopting another (a disable, a
    // task call) was made runnable there.
    if (!terminationWait(waiter->suspendKind)) {
      waiter->terminationParkSerial = 0;
      continue;
    }
    // A join still waiting for another process stays parked on it.
    const talos_rt_wait_record_v1 *wait = currentWait(*waiter);
    if (wait && !terminationWaitReady(*context, waiter->suspendKind, *wait))
      continue;
    TALOS_RT_TRY {
      auto added = context->nativePollCandidates.insert(token);
      talos_rt_record_native_ready_publication_unlocked(context, token,
                                                        added.second);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
      break;
    }
    waiter->terminationParkSerial = 0;
  }
  return inserted;
}

void talos_rt_unpark_termination_waiters_unlocked(
    talos_rt_context *context) noexcept {
  context->terminationWaiters.clear();
  for (ScheduledProcess &process : context->scheduledProcesses)
    if (process.terminationParkSerial != 0) {
      process.terminationParkSerial = 0;
      TALOS_RT_TRY { context->nativePollCandidates.insert(process.token); }
      TALOS_RT_CATCH(const std::bad_alloc &) {
        context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
      }
    }
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
}

// Slot-final timing coordinators sort after every ordinary executable region
// and NBA barrier at the current numeric time, but before true Postponed work.
// The stored queued/home region remains Observed so notifier publication is
// legal and no process ABI or event-region ordinal changes.
static bool isSlotFinalNativeWait(const talos_rt_context &context,
                                  const ScheduledProcess &process) {
  return (context.nativeSlotFinalWaitArmed || context.clockOccurrences) &&
         process.suspendKind == TALOS_RT_SUSPEND_EDGE &&
         talos_rt_is_slot_final_clock_occurrence_wait(currentWait(process));
}

static uint32_t schedulerOrderingRegion(const talos_rt_context &context,
                                        const ScheduledProcess &process,
                                        bool signalResume) {
  if (signalResume && isSlotFinalNativeWait(context, process))
    return TALOS_RT_REGION_POSTPONED;
  if (process.finalProcedure)
    return kFinalProcedureOrderingRegion;
  return process.queuedRegion == TALOS_RT_REGION_POSTPONED
             ? TALOS_RT_REGION_POSTPONED + 1
             : process.queuedRegion;
}

static bool activeProcessDelay(const ScheduledProcess &process) {
  return process.instance && process.started && process.phase == 0 &&
         process.suspendKind == TALOS_RT_SUSPEND_DELAY;
}

// An expired delay stays on the process for resume(). Only future delays
// belong in the calendar, and a due, unsuspended actor belongs in the poll set.
static bool appendProcessDelay(talos_rt_context *context,
                               const ScheduledProcess &process) {
  if (!activeProcessDelay(process))
    return false;
  if (process.wakeTime <= context->schedulerTime) {
    if (!process.explicitlySuspended)
      context->nativePollCandidates.insert(process.token);
    return false;
  }
  context->scheduledProcessDelayHeap.emplace_back(process.wakeTime,
                                                  process.token);
  return true;
}

talos_rt_status collectBetweenTimeSlots(talos_rt_context *context) {
  return talos_rt_managed_heap_collections_designated(context->managedHeap) ||
                 talos_rt_managed_heap_collections_polled(context->managedHeap)
             ? talos_rt_v1_gc_collect_pending(context)
             : TALOS_RT_OK;
}

// The calendar holds processes by token and design tasks by id with this bit,
// so that one query answers for both.
constexpr uint64_t kDesignTaskDeadline = uint64_t{1} << 63;

static bool activeTaskDelay(const ScheduledDesignTask &task) {
  return !task.terminated && task.started && task.phase == 0 &&
         task.suspendKind == TALOS_RT_SUSPEND_DELAY;
}

static bool delayCalendarIsStale(const talos_rt_context *context) {
  const size_t size = context->scheduledProcessDelayHeap.size();
  return size > 64 && size / 2 > context->scheduledProcesses.size() +
                                     context->scheduledDesignTasks.size();
}

static void rebuildDelayCalendar(talos_rt_context *context) {
  auto &heap = context->scheduledProcessDelayHeap;
  heap.clear();
  for (const ScheduledProcess &live : context->scheduledProcesses)
    appendProcessDelay(context, live);
  for (const ScheduledDesignTask &live : context->scheduledDesignTasks) {
    if (!activeTaskDelay(live))
      continue;
    if (live.wakeTime > context->schedulerTime)
      heap.emplace_back(live.wakeTime, live.id | kDesignTaskDeadline);
    else if (!live.explicitlySuspended)
      context->designPollCandidates.insert(live.id);
  }
  std::make_heap(heap.begin(), heap.end(), std::greater<>());
}

void indexScheduledProcessDelayUnlocked(talos_rt_context *context,
                                        const ScheduledProcess &process) {
  // AOT advances its own calendar and need not query the generic heap, so
  // lazy deletion on nextScheduledProcessDelayUnlocked alone is unbounded.
  // Rebuild amortized O(1) per insertion, retaining exactly the live calendar
  // needed if execution hands back to the generic scheduler.
  auto &heap = context->scheduledProcessDelayHeap;
  ++context->processDelayEpoch;
  if (delayCalendarIsStale(context)) {
    rebuildDelayCalendar(context);
    return;
  }
  if (appendProcessDelay(context, process))
    std::push_heap(heap.begin(), heap.end(), std::greater<>());
}

// A stale token can already have been compacted away. Use only the index,
// including on a miss, so pruning the calendar never scans the process table.
static const ScheduledProcess *processForDeadline(talos_rt_context *context,
                                                  uint64_t wakeTime,
                                                  uint64_t token) {
  auto it = context->scheduledProcessIndices.find(token);
  if (it == context->scheduledProcessIndices.end() ||
      it->second >= context->scheduledProcesses.size())
    return nullptr;
  const auto &process = context->scheduledProcesses[it->second];
  return process.token == token && activeProcessDelay(process) &&
                 process.wakeTime == wakeTime
             ? &process
             : nullptr;
}

static const ScheduledDesignTask *
designTaskForDeadline(const talos_rt_context *context, uint64_t wakeTime,
                      uint64_t token) {
  const uint64_t id = token & ~kDesignTaskDeadline;
  auto it = context->scheduledDesignTaskIndices.find(id);
  if (it == context->scheduledDesignTaskIndices.end() ||
      it->second >= context->scheduledDesignTasks.size())
    return nullptr;
  const auto &task = context->scheduledDesignTasks[it->second];
  return task.id == id && activeTaskDelay(task) && task.wakeTime == wakeTime
             ? &task
             : nullptr;
}

void talos_rt_index_design_task_unlocked(talos_rt_context *context,
                                         const ScheduledDesignTask &task) {
  if (task.terminated || talos_rt_design_signal_wait_blocked(task))
    return;
  if (!talos_rt_design_task_sleeps(context, task)) {
    context->designPollCandidates.insert(task.id);
    return;
  }
  auto &heap = context->scheduledProcessDelayHeap;
  ++context->processDelayEpoch;
  if (delayCalendarIsStale(context)) {
    rebuildDelayCalendar(context);
    return;
  }
  heap.emplace_back(task.wakeTime, task.id | kDesignTaskDeadline);
  std::push_heap(heap.begin(), heap.end(), std::greater<>());
}

// Admit due work before scanning candidates or querying the next deadline.
static talos_rt_status
admitDueProcessDelaysUnlocked(talos_rt_context *context) {
  auto &heap = context->scheduledProcessDelayHeap;
  bool admitted = false;
  while (!heap.empty() && heap.front().first <= context->schedulerTime) {
    auto [wakeTime, token] = heap.front();
    std::pop_heap(heap.begin(), heap.end(), std::greater<>());
    heap.pop_back();
    if (token & kDesignTaskDeadline) [[unlikely]] {
      // A suspended task stays out until it is resumed (9.7).
      const auto *task = designTaskForDeadline(context, wakeTime, token);
      if (!task || task->explicitlySuspended)
        continue;
      TALOS_RT_TRY { context->designPollCandidates.insert(task->id); }
      TALOS_RT_CATCH(const std::bad_alloc &) {
        context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
        return context->schedulerStatus;
      }
      admitted = true;
      continue;
    }
    const auto *process = processForDeadline(context, wakeTime, token);
    if (process && !process->explicitlySuspended) {
      TALOS_RT_TRY { context->nativePollCandidates.insert(token); }
      TALOS_RT_CATCH(const std::bad_alloc &) {
        context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
        return context->schedulerStatus;
      }
      admitted = true;
    }
  }
  if (admitted && ++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
  return TALOS_RT_OK;
}

std::optional<uint64_t>
nextScheduledProcessDelayUnlocked(talos_rt_context *context) {
  auto &heap = context->scheduledProcessDelayHeap;
  if (!heap.empty() && heap.front().first <= context->schedulerTime &&
      admitDueProcessDelaysUnlocked(context) != TALOS_RT_OK)
    return std::nullopt;
  while (!heap.empty()) {
    auto [wakeTime, token] = heap.front();
    if (token & kDesignTaskDeadline
            ? designTaskForDeadline(context, wakeTime, token) != nullptr
            : processForDeadline(context, wakeTime, token) != nullptr)
      return wakeTime;
    std::pop_heap(heap.begin(), heap.end(), std::greater<>());
    heap.pop_back();
  }
  return std::nullopt;
}

talos_rt_status
talos_rt_snapshot_future_time_queues_unlocked(const talos_rt_context *context,
                                              std::vector<uint64_t> &times) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  times.clear();
  const uint64_t now = context->schedulerTime;
  auto append = [&](uint64_t time) {
    if (time > now)
      times.push_back(time);
  };
  TALOS_RT_TRY {
    for (const ScheduledProcess &process : context->scheduledProcesses)
      if (activeProcessDelay(process))
        append(process.wakeTime);
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
      if (!task.terminated && task.phase == 0 && task.started &&
          task.suspendKind == TALOS_RT_SUSPEND_DELAY)
        append(task.wakeTime);
    for (const ScheduledNBA &update : context->scheduledNBAs)
      if (!update.cancelled)
        append(update.dueTime);
    for (const auto &entry : context->scheduledInertialPathNBAs)
      append(entry.first.time);
    for (const ScheduledManagedNBA &update : context->scheduledManagedNBAs)
      append(update.dueTime);
    for (const ScheduledDesignNBA &update : context->scheduledDesignNBAs)
      if (update.sequence)
        append(update.dueTime);
    for (const ScheduledDesignEvent &event : context->scheduledDesignEvents)
      append(event.dueTime);
    if (const ReplaceableEventFeatureState *replaceable =
            talos_rt_replaceable_events(context))
      for (const auto &entry : replaceable->calendar)
        append(entry.first.first);
    for (const auto &entry : context->scheduledPassSwitchEvents)
      append(entry.first.first);

    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    times.clear();
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    times.clear();
    return TALOS_RT_INVALID_DESIGN;
  }
}

bool talos_rt_current_time_queue_pending_unlocked(talos_rt_context *context) {
  if (!context)
    return false;
  const uint64_t now = context->schedulerTime;
  // The VPI read-only synchronization point precedes Postponed. An event
  // currently executing there (or later) therefore cannot keep the current
  // time queue visible.
  if (context->activeExecRegion < TALOS_RT_REGION_POSTPONED)
    return true;

  uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
  uint32_t unstartedActorRegion =
      talos_rt_peek_unstarted_actor_region(context, activePhase);
  for (const ScheduledProcess &process : context->scheduledProcesses) {
    if (!process.instance || process.phase != activePhase)
      continue;
    bool signalResume = process.signalTriggered ||
                        (process.signalLatch && process.signalLatch->triggered);
    bool runnable = nativeProcessReadyImpl<false>(*context, process);
    if (runnable && process.queuedRegion >= unstartedActorRegion &&
        (signalResume || process.atActiveHandoff()) && !process.urgent &&
        !process.prioritySignal)
      runnable = false;
    if (!runnable)
      continue;
    if (process.urgent ||
        schedulerOrderingRegion(*context, process, signalResume) <=
            TALOS_RT_REGION_POSTPONED)
      return true;
  }
  if (talos_rt_design_task_pending_before_read_only_unlocked(context))
    return true;

  for (const ScheduledNBA &update : context->scheduledNBAs)
    if (!update.cancelled && update.dueTime <= now &&
        update.execRegion < TALOS_RT_REGION_POSTPONED)
      return true;
  if (!context->scheduledInertialPathNBAs.empty() &&
      earliestInertial(context->scheduledInertialPathNBAs)->first.time <= now)
    return true;
  auto hasDueBeforeReadOnly = [now](const auto &entries) {
    return std::any_of(
        entries.begin(), entries.end(), [now](const auto &entry) {
          if constexpr (std::is_same_v<std::decay_t<decltype(entry)>,
                                       ScheduledDesignNBA>)
            if (!entry.sequence)
              return false;
          return entry.dueTime <= now &&
                 entry.execRegion < TALOS_RT_REGION_POSTPONED;
        });
  };
  for (uint32_t region : {TALOS_RT_REGION_NBA, TALOS_RT_REGION_RE_NBA})
    if (const ScheduledManagedNBA *update =
            context->scheduledManagedNBAs.front(region);
        update && update->dueTime <= now)
      return true;
  if (hasDueBeforeReadOnly(context->scheduledDesignNBAs) ||
      hasDueBeforeReadOnly(context->scheduledDesignEvents))
    return true;
  if (const ReplaceableEventFeatureState *replaceable =
          talos_rt_replaceable_events(context);
      replaceable &&
      std::any_of(replaceable->calendar.begin(), replaceable->calendar.end(),
                  [now](const auto &entry) {
                    return entry.first.first <= now &&
                           entry.second.execRegion < TALOS_RT_REGION_POSTPONED;
                  }))
    return true;
  if (!context->scheduledPassSwitchEvents.empty() &&
      context->scheduledPassSwitchEvents.begin()->first.first <= now)
    return true;

  for (const StaticNBAAccumulator &accumulator : context->staticNBAAccumulators)
    if (accumulator.valid && accumulator.execRegion < TALOS_RT_REGION_POSTPONED)
      return true;
  if (context->nativeScheduleHasGeneratedNBAAccumulators)
    for (uint32_t root = 0; root != context->nativeScheduleNBARootCount;
         ++root) {
      if (hasGeneratedNBASlots(context->nativeScheduleNBARoots[root]))
        return true;
      GeneratedNBAStorage generated(
          context->nativeScheduleNBARoots[root].generated_accumulator,
          context->twoState());
      if (generatedNBAStagePending(context, root) &&
          generated->exec_region < TALOS_RT_REGION_POSTPONED)
        return true;
    }
  return false;
}

static void refreshNativeSchedulerReadinessUnlocked(talos_rt_context *context) {
  context->nativePollCandidates.clear();
  context->dormantNativeFinals.clear();
  for (const ScheduledProcess &process : context->scheduledProcesses) {
    if (process.instance) {
      if (process.phase == 1 && !context->schedulerRunningFinals)
        context->dormantNativeFinals.insert(process.token);
      else if (process.phase == (context->schedulerRunningFinals ? 1u : 0u) &&
               !indexedBlocked(*context, process))
        context->nativePollCandidates.insert(process.token);
    }
  }
  // Periodic evaluation updates detached deadlines without maintaining the
  // generic calendar. Rebuild it from the restored actors at handoff too,
  // otherwise stale heap entries can hide every future clock edge.
  rebuildDelayCalendar(context);
}

void rebuildNativeSchedulerIndexUnlocked(talos_rt_context *context) {
  context->scheduledProcessIndices.clear();
  context->scheduledProcessTokens.clear();
  std::fill(context->nativeScheduleActorIndices.begin(),
            context->nativeScheduleActorIndices.end(), SIZE_MAX);
  context->scheduledProcessIndices.reserve(context->scheduledProcesses.size());
  context->scheduledProcessTokens.reserve(context->scheduledProcesses.size());
  context->nativePollCandidates.reserve(context->scheduledProcesses.size());
  context->scheduledProcessDelayHeap.reserve(
      context->scheduledProcesses.size());
  for (size_t index = 0; index != context->scheduledProcesses.size(); ++index) {
    const ScheduledProcess &process = context->scheduledProcesses[index];
    context->scheduledProcessIndices[process.token] = index;
    if (process.instance)
      context->scheduledProcessTokens.emplace(process.instance, process.token);
    if (process.aotActorSlot < context->nativeScheduleActorIndices.size())
      context->nativeScheduleActorIndices[process.aotActorSlot] = index;
  }
  refreshNativeSchedulerReadinessUnlocked(context);
}

void talos_rt_erase_automatic_bookkeeping_unlocked(talos_rt_context *context,
                                                   uint32_t automaticID) {
  if (!context)
    return;
  if (auto state = context->nativeAutomaticStates.find(automaticID);
      state != context->nativeAutomaticStates.end() &&
      state->second.managedRootRegistered) {
    state->second.managedRootRegistered = false;
  }
  if (auto state = context->nativeAutomaticStates.find(automaticID);
      state != context->nativeAutomaticStates.end() &&
      !state->second.managedRootByteOffsets.empty()) {
    state->second.managedRootByteOffsets.clear();
  }
  if (!context->signalValueSnapshots.empty()) {
    for (auto snapshot = context->signalValueSnapshots.begin();
         snapshot != context->signalValueSnapshots.end(); ++snapshot) {
      uint32_t id = 0;
      int64_t offset = 0;
      if (decodeNativeAutomatic(snapshot->first, id, offset) &&
          id == automaticID)
        context->signalValueSnapshots.erase(snapshot);
    }
    TALOS_RT_TRY { context->signalValueSnapshots.shrinkIfSparse(); }
    TALOS_RT_CATCH_ALL {}
  }

  uint64_t first = talos_rt_stable_handle_encode(
      TALOS_RT_STABLE_HANDLE_AUTOMATIC, automaticID, 0);
  if (first == UINT64_MAX)
    return;
  uint64_t last = first | UINT32_MAX;
  context->events.erase(context->events.lower_bound(first),
                        context->events.upper_bound(last));
}

void talos_rt_invalidate_signal_snapshots_unlocked(talos_rt_context *context,
                                                   uint64_t bitOffset,
                                                   uint64_t bitWidth) {
  if (!context || bitWidth == 0 || context->signalValueSnapshots.empty())
    return;
  // Iterating walks every slot, so keep the table sized to its live
  // snapshots after a burst of them has been erased.
  struct Shrink {
    talos_rt_context *context;
    ~Shrink() {
      TALOS_RT_TRY { context->signalValueSnapshots.shrinkIfSparse(); }
      TALOS_RT_CATCH_ALL {}
    }
  } shrink{context};
  // Snapshots are stored per canonical stable bit handle. For the common
  // scalar and narrow-write cases, erase the affected handles directly
  // instead of walking every snapshot retained by unrelated signals. Retain
  // the range scan for wide invalidations so the cost is bounded by the
  // smaller of the publication width and the snapshot population.
  if (bitWidth <= context->signalValueSnapshots.size()) {
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      if (bit > static_cast<uint64_t>(INT64_MAX))
        break;
      uint64_t handle =
          nativeHandleOffset(bitOffset, static_cast<int64_t>(bit));
      if (handle != UINT64_MAX)
        context->signalValueSnapshots.erase(handle);
    }
    return;
  }
  // Erasing leaves the other elements in place, so the walk continues.
  for (auto snapshot = context->signalValueSnapshots.begin();
       snapshot != context->signalValueSnapshots.end(); ++snapshot)
    if (rangesOverlap(snapshot->first, 1, bitOffset, bitWidth))
      context->signalValueSnapshots.erase(snapshot);
}

static talos_rt_status
createProcessInstance(talos_rt_context *context,
                      const talos_rt_process_descriptor_v1 *descriptor,
                      talos_rt_process_instance_v1 **outInstance) {
  if (!outInstance)
    return TALOS_RT_INVALID_ARGUMENT;
  *outInstance = nullptr;
  if (!descriptor)
    return TALOS_RT_INVALID_ARGUMENT;

  uint64_t nativeSize;
  uint64_t nativeAlignment;
  uint64_t scratchOffset;
  uint64_t scratchSize;
  if (context && descriptor->execution &&
      context->execution != descriptor->execution)
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_status status =
      validateDescriptor(*descriptor, context, nativeSize, nativeAlignment,
                         scratchOffset, scratchSize);
  if (status != TALOS_RT_OK)
    return status;

  uint64_t headerSize;
  uint64_t frameOffset;
  uint64_t tailSize;
  uint64_t totalSize;
  uint64_t frameAlignment = std::max<uint64_t>(
      descriptor->frame_layout->frame_alignment, nativeAlignment);
  uint64_t allocationAlignment = std::max<uint64_t>(
      {alignof(talos_rt_process_instance_v1), frameAlignment, uint64_t{16}});
  if (addOverflow(kProcessAllocationMetadataOffset,
                  sizeof(ProcessAllocationMetadata), headerSize) ||
      alignUp(headerSize, frameAlignment, frameOffset) ||
      addOverflow(scratchOffset, scratchSize, tailSize) ||
      addOverflow(frameOffset, tailSize, totalSize) ||
      alignUp(totalSize, allocationAlignment, totalSize) ||
      totalSize > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_MEMORY;

  void *allocation = allocateProcessMemory(
      static_cast<size_t>(totalSize), static_cast<size_t>(allocationAlignment));
  if (!allocation)
    return TALOS_RT_OUT_OF_MEMORY;
  std::memset(allocation, 0, static_cast<size_t>(totalSize));
  void *frame = static_cast<uint8_t *>(allocation) + frameOffset;
  auto *instance = ::new (allocation)
      talos_rt_process_instance_v1{descriptor,
                                   frame,
                                   frame,
                                   descriptor->frame_layout->frame_size,
                                   scratchOffset,
                                   scratchSize,
                                   nullptr,
                                   0,
                                   0,
                                   TALOS_RT_PROCESS_READY,
                                   TALOS_RT_OK,
                                   nullptr,
                                   nullptr,
                                   nullptr,
                                   0,
                                   0};
  ::new (static_cast<uint8_t *>(allocation) + kProcessAllocationMetadataOffset)
      ProcessAllocationMetadata{
          kProcessAllocationMagic, static_cast<size_t>(totalSize),
          static_cast<size_t>(allocationAlignment), nullptr};
  // An instance created for a context (a task call's callee, a spawned
  // child) gets its arguments written into its zeroed frame before it first
  // runs, and other activations' collection points can come first; trace its
  // managed fields from creation (IEEE 1800-2023 13.5.1, 8.29).
  if (context) {
    talos_rt_status status = guarded(
        context, [&] { return registerManagedFrameRoots(instance, context); });
    if (status != TALOS_RT_OK) {
      (void)talos_rt_v1_process_instance_destroy(instance);
      return status;
    }
  }
  *outInstance = instance;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_process_instance_create(
    const talos_rt_process_descriptor_v1 *descriptor,
    talos_rt_process_instance_v1 **outInstance) {
  return createProcessInstance(nullptr, descriptor, outInstance);
}

// The record of a virtual owner: the instance header and allocation metadata,
// no frame, plus a copy of the spawn's captures for materializeVirtualOwner.
static talos_rt_status createVirtualOwnerRecord(
    talos_rt_context *context, const talos_rt_process_descriptor_v1 *descriptor,
    const talos_rt_process_start_v1 *start, const void *captures,
    uint64_t captureSize, talos_rt_process_instance_v1 **outInstance) {
  *outInstance = nullptr;
  if (!context || !descriptor || !start ||
      (descriptor->execution && context->execution != descriptor->execution))
    return TALOS_RT_INVALID_DESIGN;
  uint64_t nativeSize = 0, nativeAlignment = 1, scratchOffset = 0,
           scratchSize = 0;
  talos_rt_status status =
      validateDescriptor(*descriptor, context, nativeSize, nativeAlignment,
                         scratchOffset, scratchSize);
  if (status != TALOS_RT_OK)
    return status;
  if (descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE)
    for (uint32_t i = 0; i < descriptor->frame_layout->field_count; ++i)
      if (descriptor->frame_layout->fields[i].flags &
          (TALOS_RT_FRAME_MANAGED_ROOT | TALOS_RT_FRAME_CANDIDATE_ROOT))
        return TALOS_RT_INVALID_ARGUMENT;
  if (captureSize > descriptor->frame_layout->frame_size)
    return TALOS_RT_INVALID_ARGUMENT;
  using Owner = ProcessAllocationMetadata::VirtualOwner;
  constexpr size_t alignment = std::max({alignof(talos_rt_process_instance_v1),
                                         alignof(ProcessAllocationMetadata),
                                         alignof(Owner), size_t{16}});
  constexpr size_t offset =
      (kProcessAllocationMetadataOffset + sizeof(ProcessAllocationMetadata) +
       alignof(Owner) - 1) &
      ~(alignof(Owner) - 1);
  uint64_t bytes;
  if (addOverflow(offset + sizeof(Owner), captureSize, bytes) ||
      alignUp(bytes, alignment, bytes) || bytes > SIZE_MAX)
    return TALOS_RT_OUT_OF_MEMORY;
  size_t allocationSize = static_cast<size_t>(bytes);
  void *allocation = allocateProcessMemory(allocationSize, alignment);
  if (!allocation)
    return TALOS_RT_OUT_OF_MEMORY;
  auto *instance = ::new (allocation)
      talos_rt_process_instance_v1{descriptor,  allocation,
                                   nullptr,     0,
                                   0,           0,
                                   nullptr,     0,
                                   0,           TALOS_RT_PROCESS_READY,
                                   TALOS_RT_OK, nullptr,
                                   nullptr,     nullptr,
                                   0,           0};
  auto *metadata = ::new (static_cast<uint8_t *>(allocation) +
                          kProcessAllocationMetadataOffset)
      ProcessAllocationMetadata{kProcessAllocationMagic, allocationSize,
                                alignment, nullptr};
  auto *owner = ::new (static_cast<uint8_t *>(allocation) + offset) Owner;
  metadata->virtualOwner = owner;
  owner->start = start;
  owner->captureSize = static_cast<size_t>(captureSize);
  if (captureSize)
    std::memcpy(static_cast<void *>(owner + 1), captures, owner->captureSize);
  *outInstance = instance;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_process_instance_create_for_context(
    talos_rt_context *context, const talos_rt_process_descriptor_v1 *descriptor,
    talos_rt_process_instance_v1 **outInstance) {
  if (!context) {
    if (outInstance)
      *outInstance = nullptr;
    return TALOS_RT_INVALID_ARGUMENT;
  }
  return createProcessInstance(context, descriptor, outInstance);
}

extern "C" talos_rt_status
talos_rt_v1_process_instance_frame(talos_rt_process_instance_v1 *instance,
                                   void **outFrame, uint64_t *outSize) {
  if (!outFrame || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  *outFrame = nullptr;
  *outSize = 0;
  if (!instance)
    return TALOS_RT_INVALID_ARGUMENT;
  if (instance->lifecycle == TALOS_RT_PROCESS_EXECUTING)
    return TALOS_RT_INVALID_LIFECYCLE;
  // A virtual owner's record has no frame until it runs outside the
  // generated coordinator.
  if (talos::process::virtualOwnerStart(instance)) {
    if (!(instance->descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE))
      return TALOS_RT_INVALID_LIFECYCLE;
    if (auto status =
            materializeVirtualOwner(instance, instance->ownership_context);
        status != TALOS_RT_OK)
      return status;
  }
  *outFrame = instance->frame;
  *outSize = instance->frame_size;
  return TALOS_RT_OK;
}

__attribute__((always_inline)) static inline talos_rt_status
executeNativeEntry(talos_rt_process_instance_v1 *instance) {
  talos_rt_status status;
  talos_rt_context *context = instance->context;
  TALOS_RT_TRY { status = instance->descriptor->native_execute(instance); }
  TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  if (context)
    compiledCodeReturned(context);
  return status;
}

// `actorSlot` names the static actor whose bound instance this is, if any.
// Counted, the native entry is a writer to the range sync (NativeWriterScope):
// an actor's descriptor entry stays in its footprint, whichever scheduler
// runs it; any other process's is open. A caller that has read the
// execution's flags may run it uncounted without TALOS_RT_EXECUTION_VPI_READ,
// and any caller without a range sync: a VPI application needs that flag,
// and an image with store marks tracks writes without writer brackets.
template <bool Counted>
__attribute__((always_inline)) static inline talos_rt_status
executeProcessInstance(talos_rt_process_instance_v1 *instance,
                       talos_rt_context *context,
                       talos_rt_execution_tier requestedTier,
                       talos_rt_fragment_action_v1 *outAction,
                       uint32_t actorSlot) {
  if (!outAction)
    return TALOS_RT_INVALID_ARGUMENT;
  *outAction = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  if (!instance || (requestedTier != TALOS_RT_TIER_NATIVE &&
                    requestedTier != TALOS_RT_TIER_BYTECODE))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  if (instance->lifecycle == TALOS_RT_PROCESS_EXECUTING ||
      instance->lifecycle == TALOS_RT_PROCESS_TERMINATED)
    return TALOS_RT_INVALID_LIFECYCLE;
  // The frame is materialized at the original continuation. A publishing
  // native descriptor keeps its original tier on a source handoff.
  if (processMetadata(instance)->virtualOwner) {
    if (talos_rt_status status = materializeVirtualOwner(instance, context);
        status != TALOS_RT_OK)
      return status;
    if (!(instance->descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE))
      requestedTier = TALOS_RT_TIER_BYTECODE;
  }
  uint32_t mask = requestedTier == TALOS_RT_TIER_NATIVE
                      ? TALOS_RT_TIER_MASK_NATIVE
                      : TALOS_RT_TIER_MASK_BYTECODE;
  if ((instance->descriptor->available_tiers & mask) == 0)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (context && instance->descriptor->execution &&
      context->execution != instance->descriptor->execution)
    return TALOS_RT_INVALID_DESIGN;
  if (requestedTier == TALOS_RT_TIER_BYTECODE &&
      instance->descriptor->design_bytecode && !context)
    return TALOS_RT_INVALID_DESIGN;
  if (!validContinuation(*instance->descriptor->frame_layout,
                         instance->continuation))
    return TALOS_RT_INVALID_CONTINUATION;
  if (requestedTier == TALOS_RT_TIER_BYTECODE) {
    if (!instance->descriptor->bytecode &&
        !instance->descriptor->design_bytecode)
      return TALOS_RT_TIER_UNAVAILABLE;
    talos_rt_status status =
        instance->descriptor->bytecode
            ? talos_rt_validate_bytecode_program(
                  *instance->descriptor->bytecode, instance->continuation)
            : talos_rt_validate_design_bytecode(
                  *instance->descriptor->design_bytecode, context, nullptr,
                  nullptr);
    if (status != TALOS_RT_OK)
      return status;
  }
  // Only a call that would execute replays a skipped entry.
  if (processMetadata(instance)->pendingStart)
    if (talos_rt_status status =
            replayPendingProcessStart(instance, context, requestedTier);
        status != TALOS_RT_OK)
      return status;
  countStartedOwnerBodyActivation(instance, context);

  // `tier` records the executor that owns the shared frame tail, not a future
  // scheduling preference. Perform every transition here so native coroutine
  // state is destroyed before bytecode can reuse that storage.
  if (instance->tier != 0 && instance->tier != requestedTier &&
      instance->tier == TALOS_RT_TIER_NATIVE && instance->native_handle) {
    instance->descriptor->native_destroy(instance);
    if (instance->native_handle)
      return TALOS_RT_INVALID_LIFECYCLE;
  }
  // Unless this activation is nested in another one, nothing on this thread
  // holds an unregistered managed value before it starts, so pressure that
  // suspensions carried here without reaching a poll is reclaimable. This
  // activation's own frame may already hold managed captures (a task's
  // arguments, written by its caller), so trace it from here on.
  if (context) {
    ProcessAllocationMetadata *metadata = processMetadata(instance);
    if (metadata->frameRoots != 1 && metadata->managedRootContext != context &&
        (!instance->ownership_context ||
         instance->ownership_context == context)) {
      talos_rt_status rootStatus = guarded(context, [&] {
        return registerManagedFrameRoots(instance, context);
      });
      if (rootStatus != TALOS_RT_OK)
        return rootStatus;
    }
    talos_rt_status collected =
        talos_rt_managed_heap_collect_between_activations(context);
    if (collected != TALOS_RT_OK)
      return collected;
  }
  SAIFExecutionScope activity(
      context, context ? context->activeLogicalProcessToken : 0, outAction);
  ManagedExecutionScope managedExecution(context);
  if (managedExecution.getStatus() != TALOS_RT_OK)
    return managedExecution.getStatus();
  bool installedActiveProcess = false;
  if (context) {
    ContextMutexLock lock(context);
    if (context->activeNativeProcess &&
        context->activeNativeProcess != instance)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (instance->ownership_context && instance->ownership_context != context)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (!context->activeNativeProcess) {
      context->activeNativeProcess = instance;
      installedActiveProcess = true;
    }
    instance->ownership_context = context;
  }
  instance->tier = requestedTier;
  instance->context = context;
  instance->action = outAction;
  instance->status = TALOS_RT_OK;
  instance->lifecycle = TALOS_RT_PROCESS_EXECUTING;

  talos_rt_status status;
  if (requestedTier == TALOS_RT_TIER_NATIVE) {
    if constexpr (Counted) {
      NativeWriterScope writer(context,
                               actorSlot == UINT32_MAX ? NativeWriter::Open
                                                       : NativeWriter::Actor,
                               actorSlot);
      status = executeNativeEntry(instance);
    } else {
      status = executeNativeEntry(instance);
    }
  } else {
    if (instance->descriptor->design_bytecode) {
      status = talos_rt_execute_design_bytecode(
          *instance->descriptor->design_bytecode, context, instance->frame,
          instance->scratch_offset + instance->scratch_size,
          instance->scratch_offset, instance->scratch_size,
          instance->continuation, 0, outAction);
    } else {
      talos_rt_fragment_descriptor_v1 descriptor{};
      descriptor.handle = {TALOS_RT_DESCRIPTOR_FRAGMENT, 0,
                           instance->descriptor->handle.id};
      descriptor.code_kind = TALOS_RT_FRAGMENT_BYTECODE;
      descriptor.code.bytecode = *instance->descriptor->bytecode;
      status = talos_rt_v1_fragment_execute(
          &descriptor, context, instance->frame,
          instance->scratch_offset + instance->scratch_size,
          instance->continuation, outAction);
    }
    // The legacy fragment interpreter writes shared planes in place without
    // reporting its footprint to the generated unknown summary; the design
    // interpreter reports every write when the planes are shared (B1).
    if (context &&
        !(instance->descriptor->flags & TALOS_RT_PROCESS_BYTECODE_READ_ONLY)) {
      ContextMutexLock lock(context);
      if (!instance->descriptor->design_bytecode ||
          !designBytecodeReportsWritesUnlocked(context))
        markNativeUnknownAllUnlocked(context);
    }
  }

  if (installedActiveProcess) {
    ContextMutexLock lock(context);
    if (context->activeNativeProcess == instance)
      context->activeNativeProcess = nullptr;
  }

  instance->context = nullptr;
  instance->action = nullptr;
  if (status == TALOS_RT_OK)
    status = validateAction(*instance, *outAction,
                            requestedTier == TALOS_RT_TIER_BYTECODE,
                            &processMetadata(instance)->validatedSuspension);
  instance->status = status;
  if (status != TALOS_RT_OK) {
    if (requestedTier == TALOS_RT_TIER_NATIVE && instance->native_handle) {
      instance->descriptor->native_destroy(instance);
      if (instance->native_handle)
        instance->status = status = TALOS_RT_INVALID_LIFECYCLE;
    }
    instance->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
    return status;
  }
  instance->continuation = outAction->continuation;
  instance->lifecycle =
      outAction->kind == TALOS_RT_FRAGMENT_TERMINATE
          ? TALOS_RT_PROCESS_TERMINATED
      : outAction->kind == TALOS_RT_FRAGMENT_SUSPEND ||
              outAction->kind == TALOS_RT_FRAGMENT_PROCESS_SUSPEND
          ? TALOS_RT_PROCESS_SUSPENDED
          : TALOS_RT_PROCESS_READY;
  if (instance->lifecycle == TALOS_RT_PROCESS_TERMINATED &&
      instance->ownership_context) {
    unregisterManagedFrameRoots(instance);
    releaseOwnedNativeStates(instance->ownership_context, instance);
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_process_instance_execute(talos_rt_process_instance_v1 *instance,
                                     talos_rt_context *context,
                                     talos_rt_execution_tier requestedTier,
                                     talos_rt_fragment_action_v1 *outAction) {
  return executeProcessInstance</*Counted=*/true>(
      instance, context, requestedTier, outAction, UINT32_MAX);
}

// The schedulers' call, with the execution's flags they have read: only a run
// with TALOS_RT_EXECUTION_VPI_READ counts the entry, out of line. The
// instance bound to the static actor slot `actorSlot` runs that actor's
// descriptor entries, as executeAOTNode runs them.
__attribute__((noinline)) static talos_rt_status
executeUncountedProcessInstance(talos_rt_process_instance_v1 *instance,
                                talos_rt_context *context,
                                talos_rt_execution_tier requestedTier,
                                talos_rt_fragment_action_v1 *outAction) {
  return executeProcessInstance</*Counted=*/false>(
      instance, context, requestedTier, outAction, UINT32_MAX);
}
__attribute__((noinline)) static talos_rt_status
executeCountedProcessInstance(talos_rt_process_instance_v1 *instance,
                              talos_rt_context *context,
                              talos_rt_execution_tier requestedTier,
                              talos_rt_fragment_action_v1 *outAction,
                              uint32_t actorSlot) {
  if (actorSlot >= context->nativeScheduleActors.size() ||
      context->nativeScheduleActors[actorSlot] != instance)
    actorSlot = UINT32_MAX;
  return executeProcessInstance</*Counted=*/true>(
      instance, context, requestedTier, outAction, actorSlot);
}
__attribute__((always_inline)) static inline talos_rt_status
executeScheduledProcessInstance(talos_rt_process_instance_v1 *instance,
                                talos_rt_context *context,
                                talos_rt_execution_tier requestedTier,
                                talos_rt_fragment_action_v1 *outAction,
                                uint32_t executionFlags, uint32_t actorSlot) {
  // Without a range sync a counted run counts nothing: test for one before
  // the actor's slot.
  return __builtin_expect((executionFlags & TALOS_RT_EXECUTION_VPI_READ) != 0 &&
                              context->nativeRangeSync,
                          0)
             ? executeCountedProcessInstance(instance, context, requestedTier,
                                             outAction, actorSlot)
             : executeUncountedProcessInstance(instance, context,
                                               requestedTier, outAction);
}

extern "C" talos_rt_status
talos_rt_v1_process_instance_destroy(talos_rt_process_instance_v1 *instance) {
  if (!instance)
    return TALOS_RT_INVALID_ARGUMENT;
  if (instance->lifecycle == TALOS_RT_PROCESS_EXECUTING)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (instance->observer_pin_count != 0) {
    instance->observer_destroy_pending = 1;
    return TALOS_RT_OK;
  }
  if (instance->ownership_context) {
    releasePassedReferences(instance->ownership_context, instance);
    releaseOwnedNativeStates(instance->ownership_context, instance);
  }
  unregisterManagedFrameRoots(instance);
  if (instance->native_handle) {
    instance->descriptor->native_destroy(instance);
    if (instance->native_handle)
      return TALOS_RT_INVALID_LIFECYCLE;
  }
  auto *metadata = processMetadata(instance);
  if (metadata->magic != kProcessAllocationMagic)
    return TALOS_RT_INVALID_LIFECYCLE;
  size_t allocationSize = metadata->size;
  size_t allocationAlignment = metadata->alignment;
  void *allocation = instance;
  metadata->magic = 0;
  std::destroy_at(metadata);
  std::destroy_at(instance);
  releaseProcessMemory(allocation, allocationSize, allocationAlignment);
  return TALOS_RT_OK;
}

// The last program has ended, which calls $finish (IEEE 1800-2023 24.3). The
// design still reacts to what the program did last: the scheduler makes the
// request once the time slot has no other work.
static void requestImplicitProgramFinishUnlocked(talos_rt_context *context) {
  if (!context->programTrackingSeen || !context->programTrackingSealed ||
      context->liveProgramInstances != 0 || context->schedulerRunningFinals)
    return;
  context->programFinishPending = true;
}

void talos_rt_program_register_unlocked(talos_rt_context *context,
                                        uint64_t logicalProcess,
                                        uint64_t programOwner, bool root) {
  if (!context || !logicalProcess || !programOwner)
    return;
  auto [owner, insertedOwner] =
      context->programProcesses.try_emplace(programOwner);
  if (insertedOwner)
    ++context->liveProgramInstances;
  owner->second.insert(logicalProcess);
  if (root)
    context->programRoots[programOwner].insert(logicalProcess);
  context->programTrackingSeen = true;
}

void talos_rt_program_complete_unlocked(talos_rt_context *context,
                                        uint64_t logicalProcess,
                                        uint64_t programOwner) {
  if (!context || !logicalProcess)
    return;
  talos_rt_unregister_exact_events_unlocked(context, logicalProcess);
  if (!programOwner)
    return;
  auto owner = context->programProcesses.find(programOwner);
  if (owner == context->programProcesses.end() ||
      owner->second.erase(logicalProcess) == 0)
    return;
  // IEEE 1800-2023 24.3: when all initial procedures of a program have
  // reached their end, the program terminates their descendant threads.
  if (auto roots = context->programRoots.find(programOwner);
      roots != context->programRoots.end() &&
      roots->second.erase(logicalProcess) != 0 && roots->second.empty()) {
    context->programRoots.erase(roots);
    if (!owner->second.empty()) {
      context->endedPrograms.push_back(programOwner);
      context->programsEnded.store(true, std::memory_order_relaxed);
    }
  }
  if (owner->second.empty()) {
    context->programProcesses.erase(owner);
    if (context->liveProgramInstances != 0)
      --context->liveProgramInstances;
  }
  requestImplicitProgramFinishUnlocked(context);
}

void talos_rt_program_seal_unlocked(talos_rt_context *context) {
  if (!context)
    return;
  context->programTrackingSealed = true;
  requestImplicitProgramFinishUnlocked(context);
}

talos_rt_status talos_rt_end_programs(talos_rt_context *context) {
  TALOS_RT_TRY {
    std::vector<uint64_t> members;
    for (;;) {
      {
        ContextMutexLock lock(context);
        if (context->endedPrograms.empty()) {
          context->programsEnded.store(false, std::memory_order_relaxed);
          return TALOS_RT_OK;
        }
        uint64_t owner = context->endedPrograms.back();
        context->endedPrograms.pop_back();
        members.clear();
        if (auto found = context->programProcesses.find(owner);
            found != context->programProcesses.end())
          members.assign(found->second.begin(), found->second.end());
      }
      // Each kill also ends the target's descendants (9.7), as $exit does
      // (24.7); a member a previous kill ended is already terminated.
      std::sort(members.begin(), members.end());
      for (uint64_t member : members) {
        talos_rt_process_control_disposition disposition =
            TALOS_RT_PROCESS_CONTROL_CONTINUE;
        talos_rt_status status = talos_rt_v1_process_control(
            context, member, TALOS_RT_PROCESS_CONTROL_KILL, &disposition);
        if (status != TALOS_RT_OK)
          return status;
      }
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_program_register(
    talos_rt_context *context, uint64_t logicalProcess, uint64_t programOwner) {
  if (!context || !logicalProcess || !programOwner)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    bool native = (logicalProcess & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0;
    if (!native)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t token = logicalProcess & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
    auto indexed = context->scheduledProcessIndices.find(token);
    if (indexed == context->scheduledProcessIndices.end() ||
        indexed->second >= context->scheduledProcesses.size())
      return TALOS_RT_INVALID_HANDLE;
    ScheduledProcess &process = context->scheduledProcesses[indexed->second];
    if (!process.instance || process.token != token)
      return TALOS_RT_INVALID_LIFECYCLE;
    // A dynamically spawned program-domain helper already inherited its
    // caller's owner in scheduler_add. The generated root annotation is then
    // redundant and must not replace that dynamic ancestry.
    if (process.programOwner)
      return TALOS_RT_OK;
    process.programOwner = programOwner;
    talos_rt_program_register_unlocked(context, logicalProcess, programOwner,
                                       /*root=*/true);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_add(talos_rt_context *context,
                          talos_rt_process_instance_v1 *instance,
                          uint32_t flags) {
  return talos_rt_v1_scheduler_add_ranked(context, instance, flags, UINT32_MAX);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_add_ranked(talos_rt_context *context,
                                 talos_rt_process_instance_v1 *instance,
                                 uint32_t flags, uint32_t scheduleRank) {
  return talos_rt_v1_scheduler_add_planned(context, instance, flags,
                                           scheduleRank, nullptr, nullptr, 0);
}

static talos_rt_status
addAOTProcess(talos_rt_context *context, talos_rt_process_instance_v1 *instance,
              uint32_t flags, uint32_t actorSlot, uint32_t initialRank,
              const uint32_t *continuations, const uint32_t *ranks,
              uint32_t continuationCount, const uint32_t *bytecodeContinuations,
              uint32_t bytecodeContinuationCount,
              const talos_rt_process_start_v1 *start);

/// Whether `start` is a signal wait at a continuation of `layout` whose
/// record fits the frame's wait field at `wait_offset`.
static bool validProcessStart(const talos_rt_frame_layout_v1 &layout,
                              const talos_rt_process_start_v1 &start) {
  const talos_rt_wait_record_v1 *record = start.wait_record;
  if (!record || start.continuation == 0 || start.reserved != 0 ||
      (start.flags & ~TALOS_RT_PROCESS_START_TIME_ZERO) != 0 ||
      !validContinuation(layout, start.continuation) ||
      (start.action_flags & TALOS_RT_ACTION_FRAME_WAIT_RECORD) == 0 ||
      (start.action_flags & kResumeActionFlags) ==
          TALOS_RT_ACTION_RESUME_POST_OBSERVED ||
      (start.action_flags & kResumeActionFlags) ==
          TALOS_RT_ACTION_RESUME_OBSERVED_END ||
      (start.action_flags &
       ~(TALOS_RT_ACTION_FRAME_WAIT_RECORD | kResumeActionFlags)) != 0 ||
      !talos_rt_valid_resume_action_flags(start.action_flags) ||
      record->version != TALOS_RT_VERSION ||
      (record->kind != TALOS_RT_SUSPEND_CHANGE &&
       record->kind != TALOS_RT_SUSPEND_EDGE) ||
      (record->flags & ~kPlainSignalWaitFlags) != 0 || record->count == 0 ||
      (record->kind == TALOS_RT_SUSPEND_CHANGE && record->count != 1) ||
      record->payload != 0 || record->auxiliary != 0)
    return false;
  const talos_rt_frame_field_v1 *field =
      findWaitField(layout, start.wait_offset);
  uint64_t recordSize = sizeof(*record) + uint64_t{record->count} *
                                              sizeof(talos_rt_wait_entry_v1);
  if (!field || field->size != start.wait_size || recordSize > start.wait_size)
    return false;
  const auto *entries = waitEntries(record);
  for (uint32_t index = 0; index != record->count; ++index)
    if (entries[index].edge > TALOS_RT_WAIT_CHANGE_TO_BITS ||
        entries[index].reserved == 0 ||
        (record->kind == TALOS_RT_SUSPEND_CHANGE &&
         entries[index].edge != TALOS_RT_WAIT_EDGE_CHANGE))
      return false;
  return true;
}

extern "C" uint64_t
talos_rt_v1_process_spawn(talos_rt_context *context,
                          const talos_rt_process_spawn_plan_v1 *plan,
                          const void *captures) {
  auto fail = [&](talos_rt_status status) -> uint64_t {
    talos_rt_v1_scheduler_fail(context, status);
    return 0;
  };
  bool started = plan && (plan->options & TALOS_RT_SPAWN_STARTED) != 0;
  if (!context || !plan || !plan->descriptor ||
      !plan->descriptor->frame_layout ||
      plan->capture_size > plan->descriptor->frame_layout->frame_size ||
      (plan->capture_size && !captures) ||
      (plan->options & ~(TALOS_RT_SPAWN_PRIME | TALOS_RT_SPAWN_PROGRAM_OWNER |
                         TALOS_RT_SPAWN_STARTED | TALOS_RT_SPAWN_VIRTUAL |
                         TALOS_RT_SPAWN_INHERIT_HOME)) ||
      started != (plan->start != nullptr) ||
      ((plan->options & TALOS_RT_SPAWN_VIRTUAL) &&
       (!started ||
        (plan->descriptor->available_tiers != TALOS_RT_TIER_MASK_BYTECODE &&
         (!context->execution ||
          context->execution != plan->descriptor->execution ||
          !(context->execution->flags &
            TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS))))) ||
      (started &&
       ((plan->options & TALOS_RT_SPAWN_PRIME) ||
        plan->actor_slot == UINT32_MAX ||
        !validProcessStart(*plan->descriptor->frame_layout, *plan->start))))
    return fail(TALOS_RT_INVALID_ARGUMENT);
  uint32_t scheduleFlags = plan->schedule_flags;
  if (plan->options & TALOS_RT_SPAWN_INHERIT_HOME) {
    if (!talos_rt_is_process_home_region(context->activeHomeRegion))
      return fail(TALOS_RT_INVALID_LIFECYCLE);
    scheduleFlags = (scheduleFlags & ~TALOS_RT_SCHEDULE_HOME_MASK) |
                    TALOS_RT_SCHEDULE_HOME(context->activeHomeRegion);
  }
  talos_rt_process_instance_v1 *instance = nullptr;
  bool virtualOwner = (plan->options & TALOS_RT_SPAWN_VIRTUAL) != 0;
  talos_rt_status status =
      virtualOwner
          ? createVirtualOwnerRecord(context, plan->descriptor, plan->start,
                                     captures, plan->capture_size, &instance)
          : talos_rt_v1_process_instance_create_for_context(
                context, plan->descriptor, &instance);
  if (status != TALOS_RT_OK)
    return fail(status);
  if (plan->capture_size && !virtualOwner)
    std::memcpy(instance->frame, captures, plan->capture_size);
  if (virtualOwner) {
    // The frame and its wait record exist only once materialized.
    instance->continuation = plan->start->continuation;
    instance->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
    processMetadata(instance)->pendingStart = plan->start;
    processMetadata(instance)->startedOwner = true;
  } else if (started) {
    // The instance is created suspended at its wait, with the record its
    // suspension would have stored.
    const talos_rt_wait_record_v1 &record = *plan->start->wait_record;
    std::memcpy(static_cast<uint8_t *>(instance->frame) +
                    plan->start->wait_offset,
                &record,
                sizeof(record) +
                    uint64_t{record.count} * sizeof(talos_rt_wait_entry_v1));
    instance->continuation = plan->start->continuation;
    instance->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
    processMetadata(instance)->pendingStart = plan->start;
    processMetadata(instance)->startedOwner = true;
  }
  if (plan->actor_slot == UINT32_MAX)
    status = talos_rt_v1_scheduler_add_planned(
        context, instance, scheduleFlags, plan->initial_rank,
        plan->continuations, plan->ranks, plan->continuation_count);
  else
    status = addAOTProcess(
        context, instance, scheduleFlags, plan->actor_slot, plan->initial_rank,
        plan->continuations, plan->ranks, plan->continuation_count,
        plan->bytecode_continuations, plan->bytecode_continuation_count,
        started ? plan->start : nullptr);
  if (status != TALOS_RT_OK) {
    talos_rt_v1_process_instance_destroy(instance);
    return fail(status);
  }
  // Once inserted, the scheduler owns the instance even if priming fails.
  if (plan->options & TALOS_RT_SPAWN_PRIME) {
    status = talos_rt_v1_scheduler_prime(context, instance);
    if (status != TALOS_RT_OK)
      return fail(status);
  }
  uint64_t token = talos_rt_v1_scheduler_process_token(context, instance) |
                   TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  if (plan->options & TALOS_RT_SPAWN_PROGRAM_OWNER)
    talos_rt_v1_scheduler_fail(
        context, talos_rt_v1_scheduler_program_register(context, token,
                                                        plan->program_owner));
  if (context->saif)
    talos_rt_saif_clone_process_unlocked(context, token, *plan, captures);
  return token;
}

extern "C" talos_rt_status
talos_rt_v1_process_spawn_batch(talos_rt_context *context,
                                const talos_rt_process_spawn_entry_v1 *entries,
                                const void *captures, uint32_t count) {
  if (!context || (count && !entries)) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
  // Match the original sequence of calls, including after a failed spawn.
  // scheduler_fail retains the first error; later calls retain their ownership
  // and process-token effects until normal scheduler cleanup.
  for (uint32_t index = 0; index != count; ++index) {
    const talos_rt_process_spawn_entry_v1 &entry = entries[index];
    uint64_t activation = 0;
    if (entry.initialization_scope) {
      talos_rt_status status = talos_rt_v1_random_initialization_enter(
          context, entry.initialization_scope, &activation);
      if (status != TALOS_RT_OK)
        return status;
    }
    talos_rt_v1_process_spawn(
        context, entry.plan,
        captures ? static_cast<const uint8_t *>(captures) + entry.capture_offset
                 : nullptr);
    if (entry.initialization_scope) {
      talos_rt_status status =
          talos_rt_v1_random_initialization_leave(context, activation);
      if (status != TALOS_RT_OK)
        return status;
    }
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_add_planned(
    talos_rt_context *context, talos_rt_process_instance_v1 *instance,
    uint32_t flags, uint32_t initialRank, const uint32_t *continuations,
    const uint32_t *ranks, uint32_t continuationCount) {
  uint32_t phase = 0;
  uint32_t homeRegion = TALOS_RT_REGION_ACTIVE;
  if (!context || !instance ||
      !talos_rt_decode_schedule_flags(flags, phase, homeRegion))
    return TALOS_RT_INVALID_ARGUMENT;
  if (continuationCount != 0 && (!continuations || !ranks))
    return TALOS_RT_INVALID_ARGUMENT;
  for (uint32_t index = 0; index != continuationCount; ++index)
    if (continuations[index] == 0 ||
        (index != 0 && continuations[index - 1] >= continuations[index]))
      return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    // A child spawned while a Final process is executing belongs to the same
    // Final phase unless its own entry kind already selected that phase. This
    // matches design-bytecode spawn inheritance and prevents a Reactive
    // report child from being stranded in the already-drained ordinary
    // phase. The check is confined to dynamic process creation.
    if (phase == 0 && context->activeDesignTaskID != 0)
      phase = context->activeDesignTaskPhase;
    if (phase == 0 && context->activeNativeProcess &&
        (context->activeLogicalProcessToken & kNativeLogicalProcessTag) != 0) {
      uint64_t activeToken =
          context->activeLogicalProcessToken & ~kNativeLogicalProcessTag;
      auto indexed = context->scheduledProcessIndices.find(activeToken);
      if (indexed != context->scheduledProcessIndices.end() &&
          indexed->second < context->scheduledProcesses.size()) {
        const ScheduledProcess &active =
            context->scheduledProcesses[indexed->second];
        if (active.token == activeToken &&
            active.instance == context->activeNativeProcess)
          phase = active.phase;
      }
    }
    // Instances created for a context are traced from creation; one created
    // without a context (by a host) is traced from when it is scheduled, as
    // collection points can come before its first activation. Frames start
    // zeroed, so fields not yet written trace as null.
    if (processMetadata(instance)->magic == kProcessAllocationMagic)
      if (talos_rt_status status = registerManagedFrameRoots(instance, context);
          status != TALOS_RT_OK)
        return status;
    ScheduledProcess process;
    process.instance = instance;
    if (context->nextNativeProcessToken == 0 ||
        context->nextProcessInsertionSequence == 0 ||
        context->nextProcessInsertionSequence == UINT64_MAX) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    if (context->nextNativeProcessToken >= kNativeLogicalProcessTag) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    process.token = context->nextNativeProcessToken++;
    // IEEE 1800-2023 9.6.1, 9.6.3, 9.7, 35.5.1.5: a process forked in an
    // exported task is a child of the thread the task runs on; so is the
    // activation of an exported task a nested import call enters.
    process.parent = (flags & TALOS_RT_SCHEDULE_DETACHED_CONTROLS) == 0
                         ? talos_rt_dpi_thread_of(
                               context, context->activeLogicalProcessToken)
                         : 0;
    if (process.parent != 0)
      context->logicalProcessParentsWithChildren.insert(process.parent);
    process.forked = talos_rt_forks_unlocked(context);
    if (countsSlotRuns(context))
      if (talos_rt_status status = talos_rt_note_spawn_unlocked(
              context, instance->descriptor, 0, process.slotRuns);
          status != TALOS_RT_OK)
        return status;
    // A detached waiter carries out an action of the thread that spawned it,
    // such as a pending assignment, and is no thread of its program: it
    // neither keeps the program running nor ends with it (IEEE 1800-2023
    // 24.3, 24.7).
    process.programOwner = (flags & TALOS_RT_SCHEDULE_DETACHED_CONTROLS) == 0
                               ? context->activeProgramOwner
                               : 0;
    process.initializationRandomScope =
        talos_rt_random_initialization_scope_unlocked(context);
    talos_rt_random_split_unlocked(context, process.random);
    if ((flags & TALOS_RT_SCHEDULE_DETACHED_CONTROLS) == 0)
      process.controls = context->activeControls;
    process.insertionSequence = context->nextProcessInsertionSequence++;
    process.observedEpoch = context->schedulerEpoch;
    process.phase = phase;
    process.initialProcess = (flags & TALOS_RT_SCHEDULE_INITIAL) != 0;
    process.startupProcess = (flags & TALOS_RT_SCHEDULE_STARTUP) != 0;
    process.rootProcess = (flags & TALOS_RT_SCHEDULE_ROOT) != 0;
    process.urgent = process.startupProcess;
    process.prioritySignal = (flags & TALOS_RT_SCHEDULE_PRIORITY_SIGNAL) != 0;
    context->scheduledFinalProcessPresent |= phase == 1;
    process.homeRegion = homeRegion;
    // Detached final processes are the assertion coordinators.
    process.finalProcedure = (flags & (TALOS_RT_SCHEDULE_FINAL |
                                       TALOS_RT_SCHEDULE_DETACHED_CONTROLS)) ==
                             TALOS_RT_SCHEDULE_FINAL;
    process.queuedRegion = homeRegion;
    process.scheduleRank = initialRank;
    if (context->execution && (context->execution->flags &
                               TALOS_RT_EXECUTION_REQUIRE_BYTECODE) != 0) {
      if ((instance->descriptor->available_tiers &
           TALOS_RT_TIER_MASK_BYTECODE) == 0) {
        context->schedulerStatus = TALOS_RT_TIER_UNAVAILABLE;
        return TALOS_RT_TIER_UNAVAILABLE;
      }
      instance->tier = TALOS_RT_TIER_BYTECODE;
    }
    if (talos_rt_status status =
            talos_rt_vpi_gate_bind_process_unlocked(context, process);
        status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return status;
    }
    process.continuationRanks.reserve(continuationCount);
    for (uint32_t index = 0; index != continuationCount; ++index)
      process.continuationRanks.emplace_back(continuations[index],
                                             ranks[index]);
    context->scheduledProcesses.push_back(std::move(process));
    uint64_t token = context->scheduledProcesses.back().token;
    TALOS_RT_TRY {
      context->scheduledProcessIndices[token] =
          context->scheduledProcesses.size() - 1;
      context->scheduledProcessTokens.emplace(instance, token);
      if (phase == 1 && !context->schedulerRunningFinals)
        context->dormantNativeFinals.insert(token);
      else if (phase == (context->schedulerRunningFinals ? 1u : 0u))
        context->nativePollCandidates.insert(token);
      // A final procedure goes last and holds nothing back.
      if ((flags & TALOS_RT_SCHEDULE_DETACHED_CONTROLS) == 0 &&
          !context->scheduledProcesses.back().finalProcedure)
        talos_rt_register_unstarted_actor(context, phase,
                                          kNativeLogicalProcessTag | token);
      if (context->scheduledProcesses.back().programOwner)
        talos_rt_program_register_unlocked(
            context, kNativeLogicalProcessTag | token,
            context->scheduledProcesses.back().programOwner);
    }
    TALOS_RT_CATCH_ALL {
      if (context->scheduledProcesses.back().programOwner)
        talos_rt_program_complete_unlocked(
            context, kNativeLogicalProcessTag | token,
            context->scheduledProcesses.back().programOwner);
      context->scheduledProcessIndices.erase(token);
      auto [begin, end] = context->scheduledProcessTokens.equal_range(instance);
      for (auto it = begin; it != end; ++it)
        if (it->second == token) {
          context->scheduledProcessTokens.erase(it);
          break;
        }
      context->nativePollCandidates.erase(token);
      if (phase == 1)
        context->dormantNativeFinals.erase(token);
      talos_rt_unregister_unstarted_actor(context, phase,
                                          kNativeLogicalProcessTag | token);
      context->scheduledProcesses.pop_back();
      context->schedulerCompactionPending |=
          context->schedulerDeadProcessCount != 0;
      TALOS_RT_RETHROW;
    }
    talos_rt_retain_controls_unlocked(
        context, context->scheduledProcesses.back().controls);
    // The scheduler now destroys the instance, before its context.
    instance->ownership_context = context;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

// The evaluator polls between Active owners. Only a latched wake needs a
// locked scan to distinguish a live cancellation from one already serviced.
[[gnu::noinline]] static uint32_t
resolvePendingPrioritySignal(talos_rt_context *context) {
  ContextMutexLock lock(context);
  auto triggered = [](const ScheduledProcess &process) {
    return process.instance && process.prioritySignal &&
           (process.signalTriggered ||
            (process.signalLatch && process.signalLatch->triggered));
  };
  // A computed wake enters the poll set at publication. Test those likely
  // waiters first. A parked or deoptimized calendar can have an incomplete
  // index, so only the full scan below may clear the priority latch.
  for (uint64_t token : context->nativePollCandidates) {
    auto it = context->scheduledProcessIndices.find(token);
    if (it != context->scheduledProcessIndices.end() &&
        it->second < context->scheduledProcesses.size() &&
        triggered(context->scheduledProcesses[it->second]))
      return 1;
  }
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (triggered(process))
      return 1;
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated && task.prioritySignal && task.signalTriggered)
      return 1;
  context->prioritySignalPending = false;
  return 0;
}

extern "C" uint32_t
talos_rt_v1_scheduler_priority_signal_pending(talos_rt_context *context) {
  return context && context->prioritySignalPending
             ? resolvePendingPrioritySignal(context)
             : 0;
}

extern "C" const uint8_t *
talos_rt_v1_scheduler_priority_signal_flag(const talos_rt_context *context) {
  static constexpr uint8_t idle = 0;
  return context ? &context->prioritySignalPending : &idle;
}

/// Whether the VPI Pre-NBA point (cbNBASynch callbacks and scheduled puts,
/// talos_rt_vpi_dispatch_sync_callbacks_unlocked) is due and may run now: the
/// test runScheduler makes before it selects a region.
bool talos_rt_vpi_pre_nba_sync_due_unlocked(talos_rt_context *context) {
  return context->nextVPISyncCallback &&
         *context->nextVPISyncCallback <= context->schedulerTime &&
         !context->vpiTimeCallbackActive && !context->schedulerRunningFinals &&
         !context->schedulerDrainingReactive &&
         talos_rt_vpi_sync_due_unlocked(context, TALOS_RT_VPI_SYNC_PRE_NBA);
}

static bool vpiPreNBASyncDueUnlocked(talos_rt_context *context) {
  return talos_rt_vpi_pre_nba_sync_due_unlocked(context);
}

/// Whether VPI work must run before a generated clock loop's next step. A
/// watched signal hands control back so its cbSignal callbacks run at the next
/// slot (IEEE 1800-2023 38.36.3). A VPI synchronization point still due once
/// the step has committed its NBA updates (a put, a cbNBASynch, a
/// cbReadWriteSynch or a cbReadOnlySynch made by a callback of those updates,
/// such as a cbValueChange) belongs to this slot: a Pre-NBA point keeps it
/// going, "while (any region in [Active ... Pre-Postponed] is nonempty)" (4.5,
/// lrm-2023.txt:3774), and the Post-NBA and Postponed points run after the NBA
/// events (4.4.3.4, lrm-2023.txt:3634-3635; 4.4.3.10, lrm-2023.txt:3666-3668).
/// The runtime runs them before time advances.
[[gnu::cold]] static uint32_t
vpiHandoffPendingUnlocked(talos_rt_context *context) {
  return talos_rt_vpi_signals_pending() ||
         (context->observedWriters && context->observedWriters->clockHandoff) ||
         (context->nextVPISyncCallback &&
          *context->nextVPISyncCallback <= context->schedulerTime &&
          !context->vpiTimeCallbackActive && !context->schedulerRunningFinals);
}

/// talos_rt_v1_scheduler_runtime_work_pending while the order of the updates is
/// visible, or while a root first watched mid-slot may still have unpublished
/// staged NBA updates (talos_rt_context::vpiNBACapture). With no runtime work
/// below the NBA cut, the runtime takes over what is staged if it has updates
/// of this round itself or a client can watch such a root. Otherwise the
/// coordinator commits, through its publishing barrier if there is such a root.
/// No application runs between this answer and the commit: one that begins to
/// watch does so before the cut, or in a callback of the runtime's commit. A
/// cut the call's word would have passed (armCaptureYieldWordUnlocked: every
/// cut of a COMMIT call, the first of a FIRST_CUT call) passes the same way,
/// without the query's over-report.
[[gnu::cold]] static uint32_t nbaCutAnswerUnlocked(talos_rt_context *context,
                                                   uint32_t region, bool work) {
  const bool noYield = context->vpiNBACapture & kVPINBACaptureNoYield;
  // The staging of an earlier slot has committed.
  if (context->vpiNBACapture &&
      context->vpiNBACaptureTime != context->schedulerTime)
    clearVPINBACaptureUnlocked(context);
  if (noYield) {
    work = false;
  } else if (context->vpiNBACapture & kVPINBACaptureFirstCut) {
    context->vpiNBACapture &= ~kVPINBACaptureFirstCut;
    work = false;
  }
  if (work)
    return 1;
  if (region != TALOS_RT_REGION_OBSERVED)
    return 0;
  const auto *plan = context->nativeSchedulePlan;
  const bool pending = context->vpiNBACapture & kVPINBACapturePending;
  dropPastNBAOrderUnlocked(context);
  // The end of the step in a generated clock loop drains the queue of the
  // runtime if it has hooks there.
  const bool drains =
      !noYield || context->nativeScheduleSingleStep ||
      (plan && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS));
  if (plan && drains && (context->nbaOrderUsed || pending)) {
    // The commit of the runtime calls the clients of each update before any
    // process runs (38.36.1), also those that began to watch after the staging.
    if (pending && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS))
      beginOrderedNBAsUnlocked(context);
    else
      orderWatchedCommitUnlocked(context);
    if (context->generatedNBAsOrdered) {
      const talos_rt_status status = takeOverGeneratedNBAsUnlocked(context);
      if (status != TALOS_RT_OK)
        context->schedulerStatus = status;
      if (noYield)
        context->postponedSlotHooks |= kVPIWriterSlotHook;
      return status == TALOS_RT_OK ? 0 : 1;
    }
  }
  if (!pending)
    return 0;
  snapshotNBAWaitRootsUnlocked(context);
  return TALOS_RT_RUNTIME_WORK_PUBLISH;
}

extern "C" uint32_t
talos_rt_v1_scheduler_runtime_work_pending(talos_rt_context *context,
                                           uint32_t region) {
  if (!context)
    return 1;
  ContextMutexLock lock(context);
  // Conservative: any process or design task that may be runnable (their
  // regions are not indexed here), or an update event of this slot due below
  // `region` (continuous, gate and path delays; not the coordinator's own
  // staging). A false positive costs one more coordinator call: the runtime
  // then finds nothing to run and passes FIRST_CUT (runScheduler).
  // The VPI Pre-NBA point precedes the NBA commit (IEEE 1800-2023 4.4.3.3):
  // a cbNBASynch callback or a scheduled put due there (applyScheduledPuts)
  // runs before the coordinator commits its staged NBA updates.
  const bool work =
      !context->nativePollCandidates.empty() ||
      !context->designPollCandidates.empty() ||
      (context->designReadyCohort && context->designReadyCohort->valid) ||
      nextDueNBABarrierRegionUnlocked(context, /*includeGenerated=*/false) <
          region ||
      (region > TALOS_RT_REGION_NBA && vpiPreNBASyncDueUnlocked(context));
  if ((context->vpiNBACapture &
       (kVPINBACapturePending | kVPINBACaptureOrdered)) ||
      context->nbaOrderUsed) [[unlikely]]
    return nbaCutAnswerUnlocked(context, region, work);
  return work ? 1 : 0;
}

extern "C" uint32_t
talos_rt_v1_scheduler_handoff_pending(talos_rt_context *context) {
  if (!context)
    return 1;
  ContextMutexLock lock(context);
  return talos_rt_v1_periodic_handoff_pending(context);
}

extern "C" uint32_t
talos_rt_v1_periodic_handoff_pending(talos_rt_context *context) {
  // Expiring a triggered state (15.5.3), publishing a strobed sample and a
  // process that asked for the next step all require entry to the next slot.
  // Test their hook bits together with the request of VPI.
  if (context->schedulerStatus != TALOS_RT_OK ||
      talos_rt_generated_deferred_reports_pending(context))
    return 1;
  constexpr uint16_t pending = kPendingStrobeHook | kCoverageSlotHook |
                               kTriggeredSlotHook | kNextStepSlotHook;
  constexpr uint32_t pendingMask = pending;
  constexpr uint32_t testedMask = pending | kHandoffSlotHook;
  static_assert(
      ((testedMask + (testedMask & (~testedMask + 1u))) & testedMask) == 0,
      "periodic handoff flags must form one contiguous bitmask");
  static_assert(
      ((pendingMask + (pendingMask & (~pendingMask + 1u))) & pendingMask) == 0,
      "pending handoff flags must form one contiguous bitmask");
  uint16_t hooks = context->preponedSlotHooks;
  if (hooks & (pending | kHandoffSlotHook)) [[unlikely]]
    return (hooks & pending) || vpiHandoffPendingUnlocked(context);
  return 0;
}

/// Whether `keys` holds a repeated value.
template <typename Key> static bool hasDuplicateKey(std::vector<Key> keys) {
  std::sort(keys.begin(), keys.end());
  return std::adjacent_find(keys.begin(), keys.end()) != keys.end();
}

/// Collect the ready sets of a plan for generatedActivePending. A plan whose
/// `#0` activations are not the highest bits of their set is malformed: the
/// coordinator takes the lowest bit first (IEEE 1800-2023 4.4.2.3, 4.5).
static bool
collectGeneratedActiveSets(const talos_rt_native_schedule_plan &plan,
                           std::vector<GeneratedActiveSet> &sets) {
  if (!(plan.flags & TALOS_RT_NATIVE_SCHEDULE_EVAL))
    return true;
  std::unordered_map<const uint64_t *, size_t> setOfWords;
  std::vector<std::pair<uint64_t, uint64_t>> bounds; // past Active, first #0
  for (uint64_t index = 0; index != plan.merged_fragment_count; ++index) {
    const talos_rt_native_merged_fragment &fragment =
        plan.merged_fragments[index];
    if (fragment.kernel >= plan.clock_kernel_count)
      continue;
    const talos_rt_native_clock_kernel &kernel =
        plan.clock_kernels[fragment.kernel];
    auto [found, added] =
        setOfWords.try_emplace(kernel.ingress_mask, sets.size());
    if (added) {
      sets.push_back({&kernel, {}});
      bounds.push_back({0, UINT64_MAX});
    }
    GeneratedActiveSet &set = sets[found->second];
    auto &[pastActive, firstDeferred] = bounds[found->second];
    if (kernel.ingress_word_count > set.kernel->ingress_word_count)
      set.kernel = &kernel;
    if (fragment.flags & TALOS_RT_MERGED_FRAGMENT_DEFERRED) {
      firstDeferred = std::min(firstDeferred, uint64_t{fragment.bit});
    } else {
      pastActive = std::max(pastActive, uint64_t{fragment.bit} + 1);
      if (set.active.size() <= fragment.bit / 64)
        set.active.resize(fragment.bit / 64 + 1);
      set.active[fragment.bit / 64] |= uint64_t{1} << (fragment.bit % 64);
    }
    if (pastActive > firstDeferred)
      return false;
  }
  return true;
}

/// Whether an activation of a generated body in the Active region is ready.
/// The ready sets are asked, as generated code sets their bits without any
/// other notice.
bool generatedActivePending(const talos_rt_context *context) {
  for (const GeneratedActiveSet &set : context->nativeScheduleActiveSets) {
    const uint64_t *ready = set.kernel->ingress_mask;
    const uint32_t words = set.kernel->ingress_word_count;
    // The first dirty level names every word that is not empty.
    if ((set.kernel->reserved & talos::runtime::dirtyClockKernelReadySet) &&
        words > 1) {
      for (uint32_t page = 0; page * 64 < set.active.size(); ++page)
        for (uint64_t dirty = ready[words + page]; dirty; dirty &= dirty - 1) {
          size_t word = page * 64 + __builtin_ctzll(dirty);
          if (word < set.active.size() && (ready[word] & set.active[word]))
            return true;
        }
      continue;
    }
    for (size_t word = 0; word != set.active.size(); ++word)
      if (ready[word] & set.active[word])
        return true;
  }
  return false;
}

// A procedural sample runs at its call (IEEE 1800-2023 19.3, 19.8). A
// sampling event in an uninstantiated type adds no work. Actual clocking
// and block event registrations require observers, checked separately.
static bool functionalCoverageOnly(const talos_rt_context *context) {
  if (!context->coverage || !context->coverage->schema)
    return false;
  const auto &schema = *context->coverage->schema;
  return schema.linePoints.empty() && schema.assertionPoints.empty() &&
         schema.fsmStates.empty() && schema.toggleObjects.empty();
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_install_aot(talos_rt_context *context,
                                  const talos_rt_native_schedule_plan *plan) {
  if (!context || !plan)
    return TALOS_RT_INVALID_ARGUMENT;
  if (plan->size != sizeof(talos_rt_native_schedule_plan)) {
    if (context->signalDiagnosticsEnabled)
      std::fprintf(stderr,
                   "talos-aot-install-reject plan-size=%llu runtime=%zu\n",
                   static_cast<unsigned long long>(plan->size),
                   sizeof(talos_rt_native_schedule_plan));
    return TALOS_RT_INVALID_ARGUMENT;
  }
  bool actorStorageFits = plan->mutable_state_size >=
                          uint64_t{plan->actor_capacity} * sizeof(void *);
  bool nbaTablesValid =
      plan->nba_reserved == 0 &&
      ((plan->nba_root_count == 0 && plan->nba_roots == nullptr) ||
       (plan->nba_root_count != 0 && plan->nba_roots != nullptr)) &&
      ((plan->nba_site_count == 0 && plan->nba_sites == nullptr) ||
       (plan->nba_site_count != 0 && plan->nba_sites != nullptr)) &&
      (plan->nba_site_count == 0 || plan->nba_root_count != 0) &&
      plan->nba_site_count <= std::numeric_limits<size_t>::max();
  bool fanoutTableValid =
      (plan->fanout_entry_count == 0 && plan->fanout_entries == nullptr) ||
      (plan->fanout_entry_count != 0 && plan->fanout_entries != nullptr);
  bool watchedRangesValid =
      (plan->watched_range_count == 0) == (plan->watched_ranges == nullptr) &&
      (plan->watched_range_count == 0 ||
       plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL);
  bool actorRootTableValid =
      (plan->actor_root_count == 0 && plan->actor_roots == nullptr) ||
      (plan->actor_root_count != 0 && plan->actor_roots != nullptr);
  bool clockKernelTableValid =
      plan->clock_kernel_reserved == 0 &&
      ((plan->clock_kernel_count == 0 && plan->clock_kernels == nullptr &&
        plan->merged_fragment_count == 0 && plan->merged_fragments == nullptr &&
        plan->timeslot_coordinator == nullptr) ||
       (plan->clock_kernel_count != 0 && plan->clock_kernels != nullptr &&
        plan->merged_fragment_count != 0 && plan->merged_fragments != nullptr &&
        plan->timeslot_coordinator != nullptr)) &&
      plan->merged_fragment_count <= std::numeric_limits<size_t>::max();
  bool nbaCommitValid = ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA) !=
                         0) == (plan->nba_commit != nullptr);
  uint32_t expectedNBADirtyWords = (plan->nba_root_count + 63) / 64;
  uint32_t expectedNBADirtySummaryWords = (expectedNBADirtyWords + 63) / 64;
  bool nbaDirtyRootsValid =
      plan->nba_dirty_reserved == 0 && plan->nba_dirty_summary_reserved == 0 &&
      ((plan->nba_dirty_word_count == 0 && plan->nba_dirty_roots == nullptr &&
        plan->nba_dirty_summary_word_count == 0 &&
        plan->nba_dirty_summary == nullptr) ||
       (plan->nba_dirty_word_count == expectedNBADirtyWords &&
        plan->nba_dirty_roots != nullptr &&
        plan->nba_dirty_summary_word_count == expectedNBADirtySummaryWords &&
        plan->nba_dirty_summary != nullptr));
  bool specializationFastValid =
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION) != 0) ==
          (plan->specialization_fast != nullptr) &&
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION) == 0 ||
       (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE |
                       TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA)) != 0);
  constexpr uint32_t staticExecutionRequirements =
      TALOS_RT_NATIVE_SCHEDULE_STATIC_CONTROL |
      TALOS_RT_NATIVE_SCHEDULE_GENERATED_ACTIONS;
  bool exactFanout =
      (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                      TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT)) != 0;
  bool cleanSuperstep =
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP) != 0;
  bool staticEvalIsland =
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND) != 0;
  bool cleanSuperstepValid =
      !cleanSuperstep ||
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC) != 0 &&
       (plan->flags & staticExecutionRequirements) ==
           staticExecutionRequirements &&
       exactFanout && !staticEvalIsland);
  bool staticEvalIslandValid =
      !staticEvalIsland ||
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC) == 0 &&
       (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) != 0 &&
       (plan->flags & staticExecutionRequirements) ==
           staticExecutionRequirements &&
       exactFanout && !cleanSuperstep);
  bool evalSchedulerValid =
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) == 0 ||
      ((cleanSuperstep || staticEvalIsland) && plan->clock_kernel_count != 0 &&
       plan->timeslot_coordinator && plan->promotion_invalidate &&
       plan->promotion_ready);
  bool runtimeCalendarEvalValid =
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      (staticEvalIsland && context->execution &&
       // The end of a slot evaluates the arguments of a monitor
       // (MonitorWaits.cpp). The plan has no other observers then.
       (context->execution->observer_count == 0 ||
        (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS |
                        TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS))) &&
       (!(context->execution->flags & TALOS_RT_EXECUTION_COVERAGE_SCHEMA) ||
        functionalCoverageOnly(context)) &&
       (!(context->execution->flags & TALOS_RT_EXECUTION_DPI_EXPORTS) ||
        (context->execution->flags &
         TALOS_RT_EXECUTION_UNREACHABLE_DPI_EXPORTS) ||
        (plan->flags & TALOS_RT_NATIVE_SCHEDULE_CONSTANT_QUERY_EXPORTS)));
  runtimeCalendarEvalValid &=
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS) ||
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS);
  runtimeCalendarEvalValid &=
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS) ||
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
       context->execution && context->execution->observer_count &&
       !context->stateValue.shared());
  runtimeCalendarEvalValid &=
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_CONSTANT_QUERY_EXPORTS) ||
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
       context->execution &&
       (context->execution->flags & TALOS_RT_EXECUTION_DPI_EXPORTS));
  runtimeCalendarEvalValid &=
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) ||
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL);
  bool statePlanesValid =
      plan->state_bit_count == 0
          ? plan->state_value == nullptr && plan->state_unknown == nullptr
          : plan->state_value != nullptr &&
                (plan->state_unknown != nullptr || context->twoState());
  if (!plan->mutable_state || plan->mutable_state_size == 0 ||
      plan->actor_capacity == 0 || !actorStorageFits || !statePlanesValid ||
      !nbaTablesValid || !fanoutTableValid || !watchedRangesValid ||
      !actorRootTableValid || !clockKernelTableValid || !nbaCommitValid ||
      !nbaDirtyRootsValid || !specializationFastValid ||
      ((plan->promotion_invalidate_range || plan->promotion_recheck_range) &&
       !plan->promotion_invalidate) ||
      !cleanSuperstepValid || !staticEvalIslandValid || !evalSchedulerValid ||
      !runtimeCalendarEvalValid ||
      // Postponed hooks end the slots of a generated eval loop.
      ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS) &&
       !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL)) ||
      (plan->flags & ~(TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC |
                       TALOS_RT_NATIVE_SCHEDULE_ROOT_SLOT_ZERO |
                       TALOS_RT_NATIVE_SCHEDULE_STATIC_CONTROL |
                       TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                       TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE |
                       TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA |
                       TALOS_RT_NATIVE_SCHEDULE_GENERATED_ACTIONS |
                       TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT |
                       TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION |
                       TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP |
                       TALOS_RT_NATIVE_SCHEDULE_EVAL |
                       TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND |
                       TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL |
                       TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC |
                       TALOS_RT_NATIVE_SCHEDULE_CONSTANT_QUERY_EXPORTS |
                       TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS |
                       TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS |
                       TALOS_RT_NATIVE_SCHEDULE_PUBLISHING_NBA |
                       TALOS_RT_NATIVE_SCHEDULE_PRIVATE_READY_STORES |
                       TALOS_RT_NATIVE_SCHEDULE_WATCHABLE_NBAS |
                       TALOS_RT_NATIVE_SCHEDULE_CONTEXT_IMPORTS |
                       TALOS_RT_NATIVE_SCHEDULE_NBA_CONDITIONS |
                       TALOS_RT_NATIVE_SCHEDULE_WHOLE_IMPORTS |
                       TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS)) != 0 ||
      !plan->bind || !plan->run || !plan->fallback_snapshot) {
    if (context->signalDiagnosticsEnabled)
      std::fprintf(
          stderr,
          "talos-aot-install-reject invalid-plan state=%d actors=%d "
          "planes=%d nba=%d fanout=%d actor-roots=%d clock-kernels=%d "
          "nba-commit=%d nba-dirty=%d specialization=%d superstep=%d "
          "island=%d eval=%d calendar=%d flags=0x%llx entries=%d\n",
          plan->mutable_state && plan->mutable_state_size != 0,
          plan->actor_capacity != 0 && actorStorageFits, statePlanesValid,
          nbaTablesValid, fanoutTableValid, actorRootTableValid,
          clockKernelTableValid, nbaCommitValid, nbaDirtyRootsValid,
          specializationFastValid, cleanSuperstepValid, staticEvalIslandValid,
          evalSchedulerValid, runtimeCalendarEvalValid,
          static_cast<unsigned long long>(plan->flags),
          plan->bind && plan->run && plan->fallback_snapshot);
    return TALOS_RT_INVALID_ARGUMENT;
  }
  const talos_rt_static_nba_root *nbaRoots = plan->nba_roots;
  uint32_t nbaRootCount = plan->nba_root_count;
  const talos_rt_static_nba_site *nbaSites = plan->nba_sites;
  uint64_t nbaSiteCount = plan->nba_site_count;
  const talos_rt_static_fanout_entry *fanoutEntries = plan->fanout_entries;
  uint64_t fanoutEntryCount = plan->fanout_entry_count;
  const talos_rt_static_actor_root *actorRoots = plan->actor_roots;
  uint64_t actorRootCount = plan->actor_root_count;
  const talos_rt_native_clock_kernel *clockKernels = plan->clock_kernels;
  uint32_t clockKernelCount = plan->clock_kernel_count;
  const talos_rt_native_merged_fragment *mergedFragments =
      plan->merged_fragments;
  uint64_t mergedFragmentCount = plan->merged_fragment_count;
  const unsigned accumulatorPlanes = context->twoState() ? 6 : 7;
  const size_t maxAccumulatorWords =
      SIZE_MAX / sizeof(uint64_t) / accumulatorPlanes;
  size_t rootWords = 0;
  for (uint32_t index = 0; index != nbaRootCount; ++index) {
    const talos_rt_static_nba_root &root = nbaRoots[index];
    if (root.static_state == 0 || root.bit_width == 0 ||
        root.bit_width > UINT64_MAX - 63 ||
        (root.bit_width + 7) / 8 > std::numeric_limits<size_t>::max() ||
        (root.generated_accumulator &&
         root.bit_width > TALOS_RT_GENERATED_NBA_MAX_BITS))
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t words = (root.bit_width + 63) / 64;
    if (words > maxAccumulatorWords - rootWords)
      return TALOS_RT_OUT_OF_MEMORY;
    rootWords += words;
    if (root.generated_slot_count && !root.generated_slots)
      return TALOS_RT_INVALID_ARGUMENT;
    for (uint64_t slot = 0; slot != root.generated_slot_count; ++slot) {
      const auto &entry = root.generated_slots[slot];
      bool whole = (entry.bit_width & TALOS_RT_NBA_SLOT_WHOLE_CHANGE) != 0;
      uint64_t width = entry.bit_width & ~TALOS_RT_NBA_SLOT_WHOLE_CHANGE;
      if (!entry.offset || !entry.value ||
          (!entry.unknown && !context->twoState()) || !entry.valid ||
          !entry.transition || !width || width > root.bit_width ||
          (whole ? (width != root.bit_width || width <= 64 || *entry.offset ||
                    root.generated_slot_count != 1 ||
                    root.generated_accumulator ||
                    !(plan->flags &
                      TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
                 : width > 64))
        return TALOS_RT_INVALID_ARGUMENT;
    }
  }
  for (uint64_t index = 0; index != nbaSiteCount; ++index) {
    const talos_rt_static_nba_site &site = nbaSites[index];
    if (site.site == UINT64_MAX || site.root >= nbaRootCount ||
        (site.storage != TALOS_RT_STATIC_NBA_FIXED_SLOT &&
         site.storage != TALOS_RT_STATIC_NBA_ROOT_ACCUMULATOR &&
         site.storage != TALOS_RT_STATIC_NBA_SEPARATE_EVENTS) ||
        (index != 0 && nbaSites[index - 1].site >= site.site))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  for (uint64_t index = 0; index != fanoutEntryCount; ++index) {
    const talos_rt_static_fanout_entry &entry = fanoutEntries[index];
    uint32_t route = entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK;
    uint32_t unknownFlags =
        entry.reserved &
        ~(TALOS_RT_FANOUT_ROUTE_MASK | TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF |
          TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_LIVE_INPUTS |
          TALOS_RT_FANOUT_DYNAMIC_WATCH | TALOS_RT_FANOUT_REAL_BITS);
    if (entry.static_state == 0 || entry.actor_slot >= plan->actor_capacity ||
        entry.continuation == 0 || entry.bit_width == 0 ||
        entry.compute_node == UINT32_MAX || unknownFlags != 0 ||
        ((entry.reserved & TALOS_RT_FANOUT_RANKED_WAIT) &&
         (route != TALOS_RT_FANOUT_RUNTIME ||
          !talos_rt_is_change_wait(entry.edge))) ||
        ((entry.reserved & TALOS_RT_FANOUT_DYNAMIC_WATCH) &&
         route != TALOS_RT_FANOUT_RUNTIME) ||
        (route != TALOS_RT_FANOUT_RUNTIME &&
         (((plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) == 0) ||
          route > TALOS_RT_FANOUT_PERIODIC_ALIAS)) ||
        entry.low_bit > UINT64_MAX - entry.bit_width ||
        entry.edge < TALOS_RT_WAIT_EDGE_CHANGE ||
        entry.edge > TALOS_RT_WAIT_CHANGE_TO_BITS ||
        (clockKernelCount != 0 &&
         (entry.kernel >= clockKernelCount ||
          entry.merged_bit / 64 >=
              clockKernels[entry.kernel].ingress_word_count)) ||
        (index != 0 &&
         std::tuple{fanoutEntries[index - 1].static_state,
                    fanoutEntries[index - 1].low_bit,
                    fanoutEntries[index - 1].bit_width,
                    fanoutEntries[index - 1].edge,
                    fanoutEntries[index - 1].actor_slot,
                    fanoutEntries[index - 1].continuation} >=
             std::tuple{entry.static_state, entry.low_bit, entry.bit_width,
                        entry.edge, entry.actor_slot, entry.continuation}))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  for (uint32_t index = 0; index != clockKernelCount; ++index) {
    const talos_rt_native_clock_kernel &kernel = clockKernels[index];
    if (kernel.static_state == 0 || kernel.bit_width == 0 ||
        kernel.low_bit > UINT64_MAX - kernel.bit_width ||
        kernel.edge < TALOS_RT_WAIT_EDGE_CHANGE ||
        kernel.edge > TALOS_RT_WAIT_CHANGE_TO_BITS || !kernel.ingress_mask ||
        kernel.ingress_word_count == 0 ||
        kernel.ingress_word_count > (uint64_t{UINT32_MAX} + 63) / 64 ||
        (kernel.reserved & ~(talos::runtime::indexedClockKernelReadySet |
                             talos::runtime::dirtyClockKernelReadySet)) != 0 ||
        kernel.reserved == (talos::runtime::indexedClockKernelReadySet |
                            talos::runtime::dirtyClockKernelReadySet) ||
        (((plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) != 0) &&
         !kernel.active_mask))
      return TALOS_RT_INVALID_ARGUMENT;
    // Kernels are strictly increasing; the order is transitive, so each
    // kernel need only follow its predecessor.
    if (index != 0) {
      const talos_rt_native_clock_kernel &other = clockKernels[index - 1];
      if (std::tuple{other.static_state, other.low_bit, other.bit_width,
                     other.edge} >= std::tuple{kernel.static_state,
                                               kernel.low_bit, kernel.bit_width,
                                               kernel.edge})
        return TALOS_RT_INVALID_ARGUMENT;
    }
  }
  for (uint64_t index = 0; index != mergedFragmentCount; ++index) {
    const talos_rt_native_merged_fragment &merged = mergedFragments[index];
    bool directFragmentValid =
        !merged.execute ||
        (merged.kernel < clockKernelCount && merged.continuation != 0 &&
         (merged.flags & TALOS_RT_MERGED_FRAGMENT_FALLBACK) == 0 &&
         (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP |
                         TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND)) != 0);
    if (merged.actor_slot >= plan->actor_capacity ||
        merged.compute_node == UINT32_MAX || !directFragmentValid ||
        (merged.flags &
         ~(TALOS_RT_MERGED_FRAGMENT_SHARED | TALOS_RT_MERGED_FRAGMENT_FALLBACK |
           TALOS_RT_MERGED_FRAGMENT_CHECKPOINT |
           TALOS_RT_MERGED_FRAGMENT_DEFERRED)) != 0 ||
        (merged.kernel < clockKernelCount &&
         merged.bit / 64 >= clockKernels[merged.kernel].ingress_word_count))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  std::vector<GeneratedActiveSet> activeSets;
  // Each static state has one NBA root, and each kernel bit one merged
  // fragment. Sorting keeps installation linearithmic for plans with tens of
  // thousands of entries.
  TALOS_RT_TRY {
    std::vector<uint32_t> rootStates(nbaRootCount);
    for (uint32_t index = 0; index != nbaRootCount; ++index)
      rootStates[index] = nbaRoots[index].static_state;
    std::vector<std::pair<uint32_t, uint32_t>> mergedBits(
        static_cast<size_t>(mergedFragmentCount));
    for (uint64_t index = 0; index != mergedFragmentCount; ++index)
      mergedBits[index] = {mergedFragments[index].kernel,
                           mergedFragments[index].bit};
    if (hasDuplicateKey(std::move(rootStates)) ||
        hasDuplicateKey(std::move(mergedBits)))
      return TALOS_RT_INVALID_ARGUMENT;
    if (!collectGeneratedActiveSets(*plan, activeSets))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  uint64_t scopedActorCount = 0;
  for (uint64_t index = 0; index != actorRootCount; ++index) {
    const talos_rt_static_actor_root &entry = actorRoots[index];
    bool scopeRecord = entry.static_state == 0 &&
                       (entry.flags == TALOS_RT_STATIC_ROOT_COMPLETE ||
                        (entry.flags & ~TALOS_RT_STATIC_ROOT_WRITES_COMPLETE) ==
                            TALOS_RT_STATIC_ROOT_UNSCOPED);
    const NativeStaticState *state =
        scopeRecord ? nullptr
                    : findNativeStaticState(context, entry.static_state);
    bool validRange = entry.low_bit == 0 && entry.bit_width == 0;
    if (state && (entry.flags & TALOS_RT_STATIC_ROOT_WRITE))
      validRange = entry.bit_width != 0 && entry.low_bit <= state->bitWidth &&
                   entry.bit_width <= state->bitWidth - entry.low_bit;
    // The rows ascend. Rows that differ only in their range are disjoint.
    bool ordered = index == 0;
    if (index != 0) {
      const talos_rt_static_actor_root &last = actorRoots[index - 1];
      auto lastKey = std::tie(last.actor_slot, last.static_state, last.flags);
      auto key = std::tie(entry.actor_slot, entry.static_state, entry.flags);
      ordered =
          lastKey < key || (lastKey == key && last.bit_width != 0 &&
                            last.low_bit + last.bit_width <= entry.low_bit);
    }
    if (entry.actor_slot >= plan->actor_capacity || entry.reserved != 0 ||
        entry.flags == 0 || !validRange ||
        (!scopeRecord && ((entry.flags & ~(TALOS_RT_STATIC_ROOT_READ |
                                           TALOS_RT_STATIC_ROOT_WRITE)) != 0 ||
                          !state)) ||
        (scopeRecord && index != 0 &&
         actorRoots[index - 1].actor_slot == entry.actor_slot &&
         actorRoots[index - 1].static_state == 0) ||
        !ordered)
      return TALOS_RT_INVALID_ARGUMENT;
    scopedActorCount += scopeRecord;
  }
  if (scopedActorCount && scopedActorCount != plan->actor_capacity)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->exactEvents)
      for (const auto &[owner, registration] :
           context->exactEvents->registrations) {
        (void)owner;
        if (registration->snapshotIdentity)
          return TALOS_RT_TIER_UNAVAILABLE;
      }
    if (context->nativeSchedulePlan || !context->scheduledProcesses.empty() ||
        !context->scheduledDesignTasks.empty() ||
        context->activeNativeProcess || context->designTaskExecuting) {
      if (context->signalDiagnosticsEnabled)
        std::fprintf(stderr,
                     "talos-aot-install-reject plan=%u processes=%zu "
                     "tasks=%zu active=%u design=%u\n",
                     context->nativeSchedulePlan != nullptr,
                     context->scheduledProcesses.size(),
                     context->scheduledDesignTasks.size(),
                     context->activeNativeProcess != nullptr,
                     context->designTaskExecuting);
      return TALOS_RT_INVALID_LIFECYCLE;
    }
    if (context->wakeupCheck &&
        !talos_rt_check_nba_roots_unlocked(context, plan))
      return context->schedulerStatus;
    if (context->execution && context->execution->checksum != 0 &&
        plan->graph_layout_checksum != context->execution->checksum)
      return TALOS_RT_LAYOUT_MISMATCH;
    if (plan->state_bit_count != 0 &&
        !validNativeStatePlanesUnlocked(context, plan->state_value,
                                        plan->state_unknown,
                                        plan->state_bit_count))
      return TALOS_RT_LAYOUT_MISMATCH;
    for (uint32_t index = 0; index != nbaRootCount; ++index) {
      const talos_rt_static_nba_root &root = nbaRoots[index];
      const NativeStaticState *state =
          findNativeStaticState(context, root.static_state);
      if (!state || state->bitWidth != root.bit_width)
        return TALOS_RT_LAYOUT_MISMATCH;
    }
    for (uint64_t index = 0; index != fanoutEntryCount; ++index) {
      const talos_rt_static_fanout_entry &entry = fanoutEntries[index];
      const NativeStaticState *state =
          findNativeStaticState(context, entry.static_state);
      if (!state || entry.low_bit > state->bitWidth ||
          entry.bit_width > state->bitWidth - entry.low_bit)
        return TALOS_RT_LAYOUT_MISMATCH;
      if (clockKernelCount != 0 && entry.kernel != UINT32_MAX &&
          (entry.kernel >= clockKernelCount ||
           entry.merged_bit / 64 >=
               clockKernels[entry.kernel].ingress_word_count))
        return TALOS_RT_LAYOUT_MISMATCH;
    }
    for (uint32_t index = 0; index != clockKernelCount; ++index) {
      const talos_rt_native_clock_kernel &kernel = clockKernels[index];
      const NativeStaticState *state =
          findNativeStaticState(context, kernel.static_state);
      if (!state || kernel.low_bit > state->bitWidth ||
          kernel.bit_width > state->bitWidth - kernel.low_bit)
        return TALOS_RT_LAYOUT_MISMATCH;
    }
    if (!watchedRangesFit(context, plan))
      return TALOS_RT_LAYOUT_MISMATCH;
    {
      std::lock_guard<std::mutex> registryLock(nativeScheduleRegistryMutex);
      if (!installedNativeScheduleStates.insert(plan->mutable_state).second) {
        if (context->signalDiagnosticsEnabled)
          std::fprintf(stderr, "talos-aot-install-reject duplicate-state\n");
        return TALOS_RT_INVALID_LIFECYCLE;
      }
    }
    if (plan->state_bit_count != 0 &&
        !importNativeStatePlanesUnlocked(context, plan->state_value,
                                         plan->state_unknown,
                                         plan->state_bit_count)) {
      std::lock_guard<std::mutex> registryLock(nativeScheduleRegistryMutex);
      installedNativeScheduleStates.erase(plan->mutable_state);
      return TALOS_RT_LAYOUT_MISMATCH;
    }
    TALOS_RT_TRY {
#if defined(__x86_64__) || defined(_M_X64)
      __builtin_cpu_init();
      // TODO: the AVX2 batch commits load the unknown plane unconditionally.
      // Add value-only variants so two-state designs keep the vector path.
      context->nativeScheduleAVX2 =
          !context->twoState() && __builtin_cpu_supports("avx2");
#else
      context->nativeScheduleAVX2 = false;
#endif
      // The root admits the initial AOT actors one at a time. Its slot
      // inventory lets both token maps grow once for that admission.
      if (plan->actor_capacity > context->scheduledProcesses.size()) {
        context->scheduledProcessIndices.reserve(plan->actor_capacity);
        context->scheduledProcessTokens.reserve(plan->actor_capacity);
      }
      context->nativeScheduleActors.assign(plan->actor_capacity, nullptr);
      context->nativeScheduleActorTokens.assign(plan->actor_capacity, 0);
      context->nativeScheduleActorIndices.assign(plan->actor_capacity,
                                                 SIZE_MAX);
      auto &actorRootRanges = context->nativeScheduleActorRootRanges;
      actorRootRanges.assign(plan->actor_capacity,
                             {actorRootCount, actorRootCount});
      for (uint64_t index = 0; index != actorRootCount; ++index) {
        auto &range = actorRootRanges[actorRoots[index].actor_slot];
        if (range.first == actorRootCount)
          range.first = index;
        range.second = index + 1;
      }
      installNativeRangeSyncUnlocked(context, plan);
      // IEEE 1800-2023 38.34 and 10.6.2: a deposit or a force on a source
      // changes what its readers may assume. Only write-capable compiler plans
      // carry the complete actor inventory needed for this inverse dependency
      // map.
      context->nativeScopedWrite.reset();
      if (scopedActorCount == plan->actor_capacity &&
          (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
          (plan->flags & TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION)) {
        context->nativeScopedWrite = std::make_unique<NativeScopedWriteState>();
        for (uint64_t index = 0; index != actorRootCount; ++index) {
          const auto &root = actorRoots[index];
          if (!root.static_state) {
            if (root.flags & TALOS_RT_STATIC_ROOT_UNSCOPED)
              context->nativeScopedWrite->unscopedActors.push_back(
                  root.actor_slot);
            continue;
          }
          auto &actors = context->nativeScopedWrite
                             ->rootDependentActors[root.static_state];
          if (actors.empty() || actors.back() != root.actor_slot)
            actors.push_back(root.actor_slot);
        }
      }
      // Periodic re-entry is frequent for trace-heavy models. The ownership
      // table is immutable, so build its write footprint once rather than
      // allocating one hash node per actor/root at every cold checkpoint.
      auto &generatedWrites = context->nativePeriodicGeneratedWrites;
      generatedWrites.clear();
      std::vector<uint8_t> generatedActors(plan->actor_capacity, 0);
      for (uint64_t index = 0; index != mergedFragmentCount; ++index)
        if (mergedFragments[index].execute &&
            !(mergedFragments[index].flags &
              TALOS_RT_MERGED_FRAGMENT_CHECKPOINT))
          generatedActors[mergedFragments[index].actor_slot] = 1;
      for (uint64_t index = 0; index != actorRootCount; ++index) {
        const auto &root = actorRoots[index];
        if ((root.flags & TALOS_RT_STATIC_ROOT_WRITE) != 0 &&
            generatedActors[root.actor_slot])
          generatedWrites.add(root.static_state, root.low_bit, root.bit_width);
      }
      // An NBA root's commit writes the bits that any actor staged.
      for (uint32_t index = 0; index != nbaRootCount; ++index)
        generatedWrites.add(nbaRoots[index].static_state, 0,
                            nbaRoots[index].bit_width);
      generatedWrites.finish();
      clearNativeAOTMergedFragmentIndexUnlocked(context);
      context->nativeScheduleNodes.clear();
      context->nativeScheduleNodeSource = nullptr;
      context->nativeScheduleActorNodes.clear();
      context->nativeScheduleFanoutNodes.clear();
      context->nativeScheduleFanoutRanges.clear();
      context->nativeFanoutWindows.clear();
      context->scalarNBAFanoutMasks.clear();
      context->packedNBAChanges.reset();
      context->nativeScheduleRuntimeFanoutIndices.clear();
      context->nativePeriodicFanoutByActor.clear();
      context->nativeScheduleReadyNodes.resize(0);
      context->nativeScheduleDeadlines.assign(plan->actor_capacity, UINT64_MAX);
      context->nativeScheduleDeadlineHeap.clear();
      context->nativeScheduleDeadlineHeap.reserve(plan->actor_capacity);
      context->nativeScheduleDeadlinePositions.assign(plan->actor_capacity,
                                                      UINT32_MAX);
      uint32_t maximumStaticID = 0;
      for (const auto &[id, state] : context->nativeStaticStates) {
        (void)state;
        maximumStaticID = std::max(maximumStaticID, id);
      }
      if (maximumStaticID <= context->nativeStaticStates.size()) {
        context->nativeScheduleStaticStateIndex.assign(
            static_cast<size_t>(maximumStaticID) + 1, {});
        for (const auto &[id, state] : context->nativeStaticStates)
          context->nativeScheduleStaticStateIndex[id] = state;
      }
      indexFanoutOwnedWaitsUnlocked(context, plan, fanoutEntries,
                                    fanoutEntryCount);
      context->nativeScheduleStaticStateFanoutEdges.assign(
          context->nativeScheduleStaticStateIndex.size(), 0);
      context->nativeScheduleFanoutRanges.assign(
          context->nativeScheduleStaticStateIndex.size(),
          {fanoutEntryCount, fanoutEntryCount});
      for (uint64_t index = 0; index != fanoutEntryCount; ++index) {
        const talos_rt_static_fanout_entry &entry = fanoutEntries[index];
        if (entry.static_state < context->nativeScheduleFanoutRanges.size()) {
          auto &range = context->nativeScheduleFanoutRanges[entry.static_state];
          if (range.first == fanoutEntryCount)
            range.first = index;
          range.second = index + 1;
        }
        if (entry.static_state <
            context->nativeScheduleStaticStateFanoutEdges.size())
          context->nativeScheduleStaticStateFanoutEdges[entry.static_state] |=
              static_cast<uint8_t>(uint32_t{1} << entry.edge);
        if ((entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK) ==
            TALOS_RT_FANOUT_RUNTIME)
          context->nativeScheduleRuntimeFanoutIndices.push_back(index);
      }
      indexNativeFanoutWindows(*context, fanoutEntries);
      if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
          !nbaRootCount && clockKernelCount)
        indexScalarNBAFanout(*context, fanoutEntries);
      size_t dirtyWords =
          (context->nativeScheduleStaticStateIndex.size() + 63) / 64;
      size_t dirtySummaryWords = (dirtyWords + 63) / 64;
      context->nativeScheduleTransientDirtyMask.assign(dirtyWords, 0);
      context->nativeSchedulePersistentDirtyMask.assign(dirtyWords, 0);
      context->nativeScheduleTransientDirtySummary.assign(dirtySummaryWords, 0);
      context->nativeSchedulePersistentDirtySummary.assign(dirtySummaryWords,
                                                           0);
      context->staticNBAAccumulators.clear();
      // A root can be a whole RAM even when only a tiny view is ever staged.
      // Bind all payload and transition windows in one demand-zero allocation;
      // do not touch unreferenced pages or copy seven root-sized vectors.
      CanonicalPlane backing;
      backing.assign(rootWords * accumulatorPlanes, 0);
      context->staticNBAStorage.swap(backing);
      uint64_t *nextWords = context->staticNBAStorage.data();
      context->staticNBAAccumulators.reserve(nbaRootCount);
      context->staticNBAAccumulatorsPending = false;
      context->staticNBAPendingAccumulatorCount = 0;
      context->staticNBASlowRoots.assign(nbaRootCount, 0);
      context->staticNBASlowRootsPresent = false;
      context->staticNBASeparateRoots.assign(nbaRootCount, 0);
      for (uint64_t index = 0; index != nbaSiteCount; ++index)
        if (nbaSites[index].storage == TALOS_RT_STATIC_NBA_SEPARATE_EVENTS)
          context->staticNBASeparateRoots[nbaSites[index].root] = 1;
      context->staticNBARootHasFanout.assign(nbaRootCount, 0);
      context->nativeScheduleGeneratedNBAStageCounts.assign(nbaRootCount, 0);
      context->nativeScheduleGeneratedNBAOffsets.assign(nbaRootCount,
                                                        UINT64_MAX);
      context->nativeScheduleGeneratedBatchEligible = nbaRootCount != 0;
      context->nativeScheduleHasGeneratedNBAAccumulators = false;
      for (uint32_t index = 0; index != nbaRootCount; ++index) {
        const talos_rt_static_nba_root &root = nbaRoots[index];
        context->nativeScheduleHasGeneratedNBAAccumulators |=
            root.generated_accumulator != nullptr || root.generated_slot_count;
        const talos_rt_static_fanout_entry *fanout = std::lower_bound(
            fanoutEntries, fanoutEntries + fanoutEntryCount, root.static_state,
            [](const auto &entry, uint32_t staticState) {
              return entry.static_state < staticState;
            });
        if (fanout != fanoutEntries + fanoutEntryCount &&
            fanout->static_state == root.static_state)
          context->staticNBARootHasFanout[index] = kPlannedNBARoot;
        const NativeStaticState *state =
            findNativeStaticState(context, root.static_state);
        bool generatedRoot =
            root.generated_accumulator && state &&
            state->bitWidth == root.bit_width &&
            state->bitOffset <= plan->state_bit_count &&
            root.bit_width <= plan->state_bit_count - state->bitOffset;
        bool generatedBatchRoot = generatedRoot && root.bit_width == 256 &&
                                  context->staticNBARootHasFanout[index] == 0;
        context->nativeScheduleGeneratedBatchEligible &= generatedBatchRoot;
        if (generatedRoot)
          context->nativeScheduleGeneratedNBAOffsets[index] = state->bitOffset;
        size_t words = root.bit_width / 64 + (root.bit_width % 64 != 0);
        auto &accumulator = context->staticNBAAccumulators.emplace_back();
        auto slice = [&]() -> StaticNBAAccumulator::Words {
          auto *first = nextWords;
          nextWords += words;
          return {first, words};
        };
        accumulator.value = slice();
        if (context->twoState())
          accumulator.unknown.assignZero(words);
        else
          accumulator.unknown.bind(reinterpret_cast<uint8_t *>(slice().data()),
                                   words);
        accumulator.writeMask = slice();
        accumulator.transient = slice();
        accumulator.changed = slice();
        accumulator.posedge = slice();
        accumulator.negedge = slice();
        if (root.generated_accumulator)
          GeneratedNBAStorage(root.generated_accumulator, context->twoState())
              .clear();
        for (uint64_t slot = 0; slot != root.generated_slot_count; ++slot)
          *root.generated_slots[slot].valid = 0;
      }
      context->nativeScheduleNBASiteIndex.clear();
      context->nativeScheduleNBARootIndex.clear();
      uint32_t maxNBAStaticState = 0;
      for (uint32_t index = 0; index != nbaRootCount; ++index)
        maxNBAStaticState =
            std::max(maxNBAStaticState, nbaRoots[index].static_state);
      // Without the table, every NBA staged outside its static site (each one
      // to a VPI-watched root, for instance) scans all roots for its own. A
      // compiled design numbers its states densely, so the table may span
      // whatever the static state table already spans, as well as any small
      // range.
      uint64_t denseRootLimit = std::min<uint64_t>(
          UINT64_C(1) << 20,
          std::max<uint64_t>(1024, uint64_t{nbaRootCount} * 4));
      if (nbaRootCount != 0 &&
          (maxNBAStaticState <= denseRootLimit ||
           maxNBAStaticState <
               context->nativeScheduleStaticStateIndex.size())) {
        context->nativeScheduleNBARootIndex.assign(
            size_t{maxNBAStaticState} + 1, UINT32_MAX);
        for (uint32_t index = 0; index != nbaRootCount; ++index) {
          uint32_t &mapped =
              context->nativeScheduleNBARootIndex[nbaRoots[index].static_state];
          if (mapped == UINT32_MAX)
            mapped = index;
        }
      }
      uint64_t denseSiteLimit = std::min<uint64_t>(
          UINT64_C(1) << 20,
          std::max<uint64_t>(1024, nbaSiteCount <= UINT64_MAX / 4
                                       ? nbaSiteCount * 4
                                       : UINT64_MAX));
      if (nbaSiteCount != 0 &&
          nbaSites[nbaSiteCount - 1].site <= denseSiteLimit) {
        context->nativeScheduleNBASiteIndex.assign(
            static_cast<size_t>(nbaSites[nbaSiteCount - 1].site) + 1,
            UINT32_MAX);
        for (uint64_t index = 0; index != nbaSiteCount; ++index)
          context->nativeScheduleNBASiteIndex[nbaSites[index].site] =
              nbaSites[index].root;
      }
    }
    TALOS_RT_CATCH_ALL {
      std::lock_guard<std::mutex> registryLock(nativeScheduleRegistryMutex);
      installedNativeScheduleStates.erase(plan->mutable_state);
      TALOS_RT_RETHROW;
    }
    // Generated promotion state is storage owned by the plan image, not by a
    // runtime context.  A plan may therefore be installed again after the
    // previous context is destroyed.  Reset its latch and all selected routes
    // before making the plan visible to this fresh context.
    if (plan->promotion_invalidate)
      plan->promotion_invalidate();
    if (context->nativeStateSpecializationFast) {
      *context->nativeStateSpecializationFast = 0;
    }
    context->nativeSchedulePlan = plan;
    context->nbaOrderUsed |= nbaOrderVisibleUnlocked(context);
    context->nativeScheduleActiveSets = std::move(activeSets);
#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(_WIN32)
    // Direct forwarding activations publish each input before another such
    // activation can change it. No evaluator in this plan can read a later
    // unpublished value. Reuse the initialized generated planes for bytecode
    // and Preponed capture as well (1800-2023 4.6(a), 16.5.1, 16.12).
    if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS) &&
        plan->state_bit_count &&
        plan->state_bit_count == context->nativeStateBitCount &&
        plan->state_value == context->nativeStateValue &&
        plan->state_unknown == context->nativeStateUnknown &&
        !context->vpiObservationDemand && !context->saif &&
        !context->nativeStateSharingRevokedByVPI &&
        reinterpret_cast<uintptr_t>(plan->state_value) % alignof(uint64_t) ==
            0 &&
        reinterpret_cast<uintptr_t>(plan->state_unknown) % alignof(uint64_t) ==
            0) {
      context->stateValue.bind(plan->state_value, context->stateValue.size());
      context->stateUnknown.bind(plan->state_unknown,
                                 context->stateUnknown.size());
      context->nativeStateSharingAllowed = true;
    }
#endif
    context->nativeScheduleExecutableFragments =
        std::any_of(plan->merged_fragments,
                    plan->merged_fragments + plan->merged_fragment_count,
                    [](const talos_rt_native_merged_fragment &fragment) {
                      return fragment.execute != nullptr;
                    });
    // Metadata-only clock tables historically route every unmarked row to
    // ingress. An explicitly ranked wait always wakes its frame.
    bool metadataOnly = plan->merged_fragment_count != 0 &&
                        !context->nativeScheduleExecutableFragments;
    context->nativeScheduleIngressMask =
        metadataOnly
            ? (TALOS_RT_FANOUT_RANKED_WAIT | TALOS_RT_FANOUT_DYNAMIC_WATCH)
            : TALOS_RT_FANOUT_ROUTE_MASK;
    if (plan->specialization_fast)
      *plan->specialization_fast = 0;
    context->nativeScheduleNBARoots = nbaRoots;
    context->nativeScheduleNBARootCount = nbaRootCount;
    context->nativeScheduleNBASites = nbaSites;
    context->nativeScheduleNBASiteCount = nbaSiteCount;
    context->nativeScheduleFanoutEntries = fanoutEntries;
    context->nativeScheduleFanoutEntryCount = fanoutEntryCount;
    context->nativeScheduleActorRoots = actorRoots;
    context->nativeScheduleActorRootCount = actorRootCount;
    context->nativeScheduleClockIngressPending = false;
    context->nativeScheduleDirectActorSlot = UINT32_MAX;
    context->nativeScheduleDeoptimized = false;
    talos_rt_note_event_indexes_unlocked(context);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_activate_clock_kernel(
    talos_rt_context *context, uint32_t kernel, uint32_t mergedBit) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
    if (!plan)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (kernel >= plan->clock_kernel_count)
      return TALOS_RT_INVALID_ARGUMENT;
    const talos_rt_native_clock_kernel &record = plan->clock_kernels[kernel];
    uint32_t word = mergedBit / 64;
    if (word >= record.ingress_word_count)
      return TALOS_RT_INVALID_ARGUMENT;
    // The scheduler mutex serializes both leaf and derived-index updates.
    // Parallel producers must merge private sets at this boundary.
    talos::runtime::publishClockKernelReady(record, mergedBit);
    context->nativeScheduleClockIngressPending = true;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_run_clock_coordinator(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_native_schedule_run run = nullptr;
  talos_rt_native_timeslot_coordinator coordinator = nullptr;
  void *mutableState = nullptr;
  bool hasDirectFragments = false;
  TALOS_RT_TRY {
    {
      ContextMutexLock lock(context);
      const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
      if (!plan || !plan->timeslot_coordinator || !plan->run)
        return TALOS_RT_INVALID_LIFECYCLE;
      // A deposit from an executing runtime checkpoint, or from foreign code
      // that generated code calls (a DPI call at a kernel checkpoint, IEEE
      // 1800-2023 35.5.3), has already published its ingress. The enclosing
      // scheduler must settle it after that code returns; recursively
      // entering run_until here can replay that actor or spin on its
      // still-active handoff. A value-change callback uses the same path:
      // vpiNoDelay makes the new value visible immediately (38.34,
      // build/lrm-2023.txt:73564), and the enclosing scheduler consumes the
      // published ingress after the callback returns (4.5, 4.10, 38.36.1,
      // build/lrm-2023.txt:3759,4002,74040).
      if (context->nativeScheduleRunning || context->activeNativeProcess ||
          context->vpiTimeCallbackActive ||
          activeNativeAOTContext == context)
        return TALOS_RT_OK;
      // IEEE 1800-2023 38.36.3: a deposit in a callback before the first time
      // slot (cbEndOfCompile, cbStartOfSimulation) sets an initial value; the
      // scheduler's first slot settles it.
      if (context->schedulerPreponedTime == UINT64_MAX)
        return TALOS_RT_OK;
      // Else the next step of the scheduler ends the use of the ready bits.
      if ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) &&
          !coordinatorMayRun(context))
        return TALOS_RT_OK;
      run = plan->run;
      coordinator = plan->timeslot_coordinator;
      mutableState = plan->mutable_state;
      hasDirectFragments = context->nativeScheduleExecutableFragments;
      // The metadata-only entry consumes this ingress now. Clear before the
      // callback so reentry cannot replay it, while a new publication made
      // by the callback remains pending for the enclosing shared driver.
      if (!hasDirectFragments)
        context->nativeScheduleClockIngressPending = false;
    }
    // Generated coordinators call scheduler services and therefore acquire
    // the context mutex themselves.  Never retain it across this boundary.
    // Legacy/metadata-only plans use the coordinator as their complete
    // external-deposit handoff. A plan with executable fragments must enter
    // through `run`, which establishes the trusted transaction before the
    // generated coordinator calls clean bodies.
    return hasDirectFragments ? run(mutableState, context)
                              : coordinator(mutableState, context);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_direct_fragment_enter(
    talos_rt_context *context, uint32_t actorSlot, uint32_t continuation,
    talos_rt_process_instance_v1 **outInstance) {
  if (!context || !outInstance)
    return TALOS_RT_INVALID_ARGUMENT;
  *outInstance = nullptr;
  if (activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      context->nativeScheduleDirectActorSlot != UINT32_MAX ||
      context->activeNativeProcess ||
      actorSlot >= context->nativeScheduleActors.size())
    return TALOS_RT_INVALID_LIFECYCLE;
  talos_rt_process_instance_v1 *actor =
      context->nativeScheduleActors[actorSlot];
  size_t index = context->nativeScheduleActorIndices[actorSlot];
  if (!actor || actor->continuation != continuation ||
      index >= context->scheduledProcesses.size())
    return TALOS_RT_INVALID_CONTINUATION;
  // A wrapper that is not raw-capture loads captures from the frame.
  if (talos_rt_status status = materializeVirtualOwner(actor, context);
      status != TALOS_RT_OK)
    return status;
  ScheduledProcess &scheduled = context->scheduledProcesses[index];
  if (scheduled.instance != actor || !scheduled.started ||
      scheduled.aotActorSlot != actorSlot || scheduled.signalTriggered ||
      !scheduled.controls.empty() ||
      (scheduled.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       scheduled.suspendKind != TALOS_RT_SUSPEND_EDGE &&
       scheduled.suspendKind != TALOS_RT_SUSPEND_OBSERVER))
    return TALOS_RT_INVALID_LIFECYCLE;
  if (talos_rt_status status = noteProcessRunUnlocked(context, scheduled);
      status != TALOS_RT_OK)
    return status;
  // The generated ready bit selected this activation and was consumed before
  // entering the wrapper. Keep the runtime occurrence bit clear while the
  // body runs so a transition published by the body can represent a distinct
  // activation of the same wait.
  actor->context = context;
  actor->lifecycle = TALOS_RT_PROCESS_EXECUTING;
  context->nativeScheduleDirectActorSlot = actorSlot;
  context->activeNativeProcess = actor;
  context->activeHomeRegion = scheduled.homeRegion;
  context->activeExecRegion = scheduled.queuedRegion;
  context->activeLogicalProcessToken =
      kNativeLogicalProcessTag | scheduled.token;
  context->activeProgramOwner = scheduled.programOwner;
  context->controlEscapePending = false;
  context->activeLogicalProcessParent = scheduled.parent;
  context->activeWaitOrderFailed = false;
  talos_rt_flush_deferred_reports_at_resume(
      context, context->activeLogicalProcessToken, scheduled.suspendKind,
      [&] { return currentWait(scheduled); });
  if (context->saif)
    talos_rt_saif_direct_enter_unlocked(context,
                                        context->activeLogicalProcessToken);
  *outInstance = actor;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_direct_fragment_leave(talos_rt_context *context,
                                            uint32_t actorSlot) {
  if (!context || activeNativeAOTContext != context ||
      lockedNativeAOTContext != context ||
      context->nativeScheduleDirectActorSlot != actorSlot ||
      actorSlot >= context->nativeScheduleActors.size())
    return TALOS_RT_INVALID_LIFECYCLE;
  talos_rt_process_instance_v1 *actor =
      context->nativeScheduleActors[actorSlot];
  size_t index = context->nativeScheduleActorIndices[actorSlot];
  if (!actor || context->activeNativeProcess != actor ||
      index >= context->scheduledProcesses.size())
    return TALOS_RT_INVALID_LIFECYCLE;
  actor->context = nullptr;
  actor->lifecycle = TALOS_RT_PROCESS_SUSPENDED;
  // Do not clear signalTriggered here: the direct body can update a signal in
  // its own event expression before suspending on the same wait again. Such a
  // publication is the next activation, not the one consumed on entry.
  if (context->saif)
    talos_rt_saif_direct_leave_unlocked(context);
  context->nativeScheduleDirectActorSlot = UINT32_MAX;
  context->activeNativeProcess = nullptr;
  context->activeHomeRegion = UINT32_MAX;
  context->activeExecRegion = UINT32_MAX;
  context->activeLogicalProcessToken = 0;
  context->activeProgramOwner = 0;
  context->controlEscapePending = false;
  context->activeLogicalProcessParent = 0;
  context->activeWaitOrderFailed = false;
  if (context->schedulerSlotProgress == UINT64_MAX) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return context->schedulerStatus;
  }
  ++context->schedulerSlotProgress;
  ++context->signalDiagnostics.aotNodeExecutions;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_scheduler_add_aot(
    talos_rt_context *context, talos_rt_process_instance_v1 *instance,
    uint32_t flags, uint32_t actorSlot, uint32_t initialRank,
    const uint32_t *continuations, const uint32_t *ranks,
    uint32_t continuationCount, const uint32_t *bytecodeContinuations,
    uint32_t bytecodeContinuationCount) {
  return addAOTProcess(context, instance, flags, actorSlot, initialRank,
                       continuations, ranks, continuationCount,
                       bytecodeContinuations, bytecodeContinuationCount,
                       nullptr);
}

static talos_rt_status
addAOTProcess(talos_rt_context *context, talos_rt_process_instance_v1 *instance,
              uint32_t flags, uint32_t actorSlot, uint32_t initialRank,
              const uint32_t *continuations, const uint32_t *ranks,
              uint32_t continuationCount, const uint32_t *bytecodeContinuations,
              uint32_t bytecodeContinuationCount,
              const talos_rt_process_start_v1 *start) {
  if (!context || !instance)
    return TALOS_RT_INVALID_ARGUMENT;
  if (bytecodeContinuationCount != 0 && !bytecodeContinuations)
    return TALOS_RT_INVALID_ARGUMENT;
  if (bytecodeContinuationCount != 0 && (instance->descriptor->available_tiers &
                                         TALOS_RT_TIER_MASK_BYTECODE) == 0)
    return TALOS_RT_TIER_UNAVAILABLE;
  for (uint32_t index = 0; index != bytecodeContinuationCount; ++index)
    if (!validContinuation(*instance->descriptor->frame_layout,
                           bytecodeContinuations[index]) ||
        (index != 0 &&
         bytecodeContinuations[index - 1] >= bytecodeContinuations[index]))
      return TALOS_RT_INVALID_CONTINUATION;
  ContextTransaction transaction(context);
  const talos_rt_native_schedule_plan *plan = nullptr;
  {
    ContextMutexLock lock(context);
    plan = context->nativeSchedulePlan;
    if (!plan || context->nativeScheduleDeoptimized ||
        actorSlot >= context->nativeScheduleActors.size())
      return TALOS_RT_INVALID_LIFECYCLE;
    if (context->nativeScheduleActors[actorSlot])
      return TALOS_RT_INVALID_ARGUMENT;
    if (uint64_t token = context->nativeScheduleActorTokens[actorSlot])
      if (ScheduledProcess *owner = findScheduledProcess(context, token);
          owner && owner->instance)
        return TALOS_RT_INVALID_ARGUMENT;
  }
  talos_rt_status status = talos_rt_v1_scheduler_add_planned(
      context, instance, flags, initialRank, continuations, ranks,
      continuationCount);
  if (status != TALOS_RT_OK)
    return status;
  auto rollback = [&] {
    ContextMutexLock lock(context);
    auto *found = findScheduledProcessByInstance(context, instance);
    if (!found)
      return;
    talos_rt_release_controls_unlocked(context, found->controls);
    context->nativePollCandidates.erase(found->token);
    context->scheduledProcessIndices.erase(found->token);
    context->scheduledProcesses.erase(
        context->scheduledProcesses.begin() +
        (found - context->scheduledProcesses.data()));
    context->schedulerCompactionPending |=
        context->schedulerDeadProcessCount != 0;
    rebuildNativeSchedulerIndexUnlocked(context);
  };
  uint64_t actorToken = 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    auto *found = findScheduledProcessByInstance(context, instance);
    if (!found)
      status = TALOS_RT_INVALID_LIFECYCLE;
    else {
      if (bytecodeContinuationCount == 0)
        found->bytecodeContinuations.clear();
      else
        found->bytecodeContinuations.assign(bytecodeContinuations,
                                            bytecodeContinuations +
                                                bytecodeContinuationCount);
      found->aotActorSlot = actorSlot;
      actorToken = found->token;
      if (start) {
        // IEEE 1800-2023 9.2: "There shall be no implied order of execution
        // between initial and always procedures" (also 4.7). This one starts
        // already suspended at its single wait, exactly as its first
        // activation would leave it; its owner is generated code. Static
        // fanout can wake it from here on. The root initializer performs every
        // declaration initializer before its first spawn and its own stores
        // publish no transitions, so no initializer write reaches it (6.8).
        talos_rt_unregister_unstarted_actor(context, found->phase,
                                            kNativeLogicalProcessTag |
                                                found->token);
        found->started = true;
        // A waiting process is not a scheduling candidate until a wake
        // (indexedBlocked); add_planned queued it as an unstarted one.
        context->nativePollCandidates.erase(found->token);
        found->suspendKind = start->wait_record->kind;
        found->terminationParkSerial = 0;
        noteNativeSlotFinalWait(context, start->wait_record);
        if (context->wakeupCheck) [[unlikely]]
          talos_rt_note_sleep_unlocked(
              context, kNativeLogicalProcessTag | found->token,
              start->wait_record->kind, start->wait_record);
        found->waitOffset = start->wait_offset;
        found->waitSize = start->wait_size;
        updateNativeAOTContinuationRank(*found, start->continuation);
        found->observedEpoch = context->schedulerEpoch;
        found->signalTriggered = false;
        found->startupProcess = false;
        found->urgent = false;
        if (!talos_rt_next_queued_region(
                found->homeRegion, found->suspendKind, 1, start->action_flags,
                found->queuedRegion, found->observedResumption) ||
            found->postObserved())
          status = TALOS_RT_INVALID_ARGUMENT;
      }
      if (status == TALOS_RT_OK)
        status = talos_rt_bind_observed_net_writer_unlocked(
            context, actorSlot, *found, *instance);
      if (status == TALOS_RT_OK)
        status = talos_rt_vpi_gate_bind_process_unlocked(context, *found);
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { status = TALOS_RT_INVALID_ARGUMENT; }
  if (status != TALOS_RT_OK) {
    rollback();
    return status;
  }
  status = plan->bind(plan->mutable_state, context, actorSlot, instance);
  bool bound = status == TALOS_RT_OK;
  if (bound) {
    ContextMutexLock lock(context);
    ScheduledProcess *scheduled = findScheduledProcess(context, actorToken);
    if (context->nativeSchedulePlan != plan ||
        context->nativeScheduleActors[actorSlot] || !scheduled ||
        scheduled->instance != instance) {
      status = TALOS_RT_INVALID_LIFECYCLE;
    } else {
      auto index = context->scheduledProcessIndices.find(actorToken);
      if (index == context->scheduledProcessIndices.end()) {
        status = TALOS_RT_INVALID_LIFECYCLE;
      } else {
        context->nativeScheduleActors[actorSlot] = instance;
        context->nativeScheduleActorTokens[actorSlot] = actorToken;
        context->nativeScheduleActorIndices[actorSlot] = index->second;
        // A started actor is not ready. The root initializer's completion
        // (which seals program tracking) adds what its suspension would have
        // done beyond the wait record: a runtime subscription when static
        // fanout does not own the wait, and the time-zero activation. A spawn
        // after that point is armed at once; once registered, the scheduler
        // owns the instance, so an arming failure fails the scheduler.
        if (start) {
          bool queued = false;
          TALOS_RT_TRY {
            context->nativeScheduleStartedPending.emplace_back(actorSlot,
                                                               start);
            queued = true;
          }
          TALOS_RT_CATCH_ALL { status = TALOS_RT_OUT_OF_MEMORY; }
          if (queued) {
            if (context->programTrackingSealed)
              if (talos_rt_status armed =
                      armStartedNativeAOTActorsUnlocked(context);
                  armed != TALOS_RT_OK &&
                  context->schedulerStatus == TALOS_RT_OK)
                context->schedulerStatus = armed;
            return TALOS_RT_OK;
          }
          // Not queued: fall through to the rollback below.
        } else if (!markNativeAOTActorReadyUnlocked(context, actorSlot))
          status = TALOS_RT_INVALID_CONTINUATION;
        else
          return TALOS_RT_OK;
      }
    }
  }
  if (bound) {
    talos_rt_status clearStatus =
        plan->bind(plan->mutable_state, context, actorSlot, nullptr);
    if (clearStatus != TALOS_RT_OK)
      status = clearStatus;
    ContextMutexLock lock(context);
    context->nativeScheduleActors[actorSlot] = nullptr;
    context->nativeScheduleActorTokens[actorSlot] = 0;
    context->nativeScheduleActorIndices[actorSlot] = SIZE_MAX;
    removeNativeAOTDeadlineUnlocked(context, actorSlot);
  }
  // Roll back the generic ownership record as one transaction. The caller
  // retains ownership when add_aot fails.
  rollback();
  return status;
}

extern "C" uint64_t
talos_rt_v1_scheduler_process_token(talos_rt_context *context,
                                    talos_rt_process_instance_v1 *instance) {
  if (!context || !instance)
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (auto *process = findScheduledProcessByInstance(context, instance))
      return TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process->token;
  }
  TALOS_RT_CATCH_ALL {}
  return 0;
}

extern "C" uint64_t talos_rt_v1_process_current(talos_rt_context *context) {
  if (!context)
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    // IEEE 1800-2023 9.7, 35.5.1.5, 35.8: an exported task runs on the thread
    // of its import task's caller, which process::self() names there too.
    uint64_t thread =
        talos_rt_dpi_thread_of(context, context->activeLogicalProcessToken);
    if (thread != 0)
      context->exposedProcessHandles.insert(thread);
    return thread;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" talos_rt_status
talos_rt_v1_process_status(talos_rt_context *context, uint64_t logicalProcess,
                           talos_rt_process_state *outState);

/// The executing design task with this identity: the active one, or one whose
/// current statement runs another process (IEEE 1800-2023 21.2.3).
static const ScheduledDesignTask *
findExecutingDesignTask(const talos_rt_context *context,
                        uint64_t logicalProcess) {
  if (context->activeDesignTask &&
      context->activeDesignTask->id == logicalProcess)
    return context->activeDesignTask;
  for (const auto *priming = context->primingDesignTask; priming;
       priming = priming->outer)
    if (priming->task->id == logicalProcess)
      return priming->task;
  return nullptr;
}

/// The state of a caller parked in an import call: that of the part of its
/// thread that can run (talos_rt_dpi_host_thread). Once that exported task
/// has ended, the call is returning to the thread, which then runs.
static talos_rt_status
dpiHostStatusUnlocked(talos_rt_context *context, uint64_t logicalProcess,
                      talos_rt_process_state *outState) {
  talos_rt_status status = talos_rt_v1_process_status(
      context, talos_rt_dpi_host_thread(context, logicalProcess), outState);
  if (status == TALOS_RT_OK && (*outState == TALOS_RT_PROCESS_FINISHED ||
                                *outState == TALOS_RT_PROCESS_KILLED))
    *outState = TALOS_RT_PROCESS_RUNNING;
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_process_status(talos_rt_context *context, uint64_t logicalProcess,
                           talos_rt_process_state *outState) {
  if (!context || !outState)
    return TALOS_RT_INVALID_ARGUMENT;
  if (logicalProcess == 0)
    return TALOS_RT_NULL_HANDLE;
  *outState = TALOS_RT_PROCESS_FINISHED;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if ((logicalProcess & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0) {
      uint64_t token = logicalProcess & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      if (context->killedNativeProcesses.count(token) != 0) {
        *outState = TALOS_RT_PROCESS_KILLED;
        return TALOS_RT_OK;
      }
      if (context->terminatedNativeProcesses.count(token) != 0)
        return TALOS_RT_OK;
      if (context->activeLogicalProcessToken == logicalProcess) {
        *outState = TALOS_RT_PROCESS_RUNNING;
        return TALOS_RT_OK;
      }
      // IEEE 1800-2023 35.5.1.5: a caller parked in an import call is the
      // thread that runs the exported task it called.
      if (talos_rt_dpi_host_activation(context, logicalProcess))
        return dpiHostStatusUnlocked(context, logicalProcess, outState);
      auto indexed = context->scheduledProcessIndices.find(token);
      if (indexed == context->scheduledProcessIndices.end() ||
          indexed->second >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_HANDLE;
      const ScheduledProcess *process =
          &context->scheduledProcesses[indexed->second];
      if (process->token != token || !process->instance)
        return TALOS_RT_INVALID_HANDLE;
      *outState =
          process->explicitlySuspended ? TALOS_RT_PROCESS_EXPLICITLY_SUSPENDED
          // The process whose statement runs the active one has the
          // record of the wait it resumed from.
          : process->suspendKind != TALOS_RT_SUSPEND_NONE &&
                  process->instance->lifecycle != TALOS_RT_PROCESS_EXECUTING
              ? TALOS_RT_PROCESS_WAITING
              : TALOS_RT_PROCESS_RUNNING;
      return TALOS_RT_OK;
    }
    if (context->killedDesignTasks.count(logicalProcess) != 0) {
      *outState = TALOS_RT_PROCESS_KILLED;
      return TALOS_RT_OK;
    }
    if (context->terminatedDesignTasks.count(logicalProcess) != 0)
      return TALOS_RT_OK;
    // An executing task leaves scheduledDesignTasks. It is still the one
    // running while a write it makes evaluates another process's wait
    // (DesignBytecodeObservers), which makes that process the active one.
    if (context->activeLogicalProcessToken == logicalProcess ||
        findExecutingDesignTask(context, logicalProcess)) {
      *outState = TALOS_RT_PROCESS_RUNNING;
      return TALOS_RT_OK;
    }
    if (talos_rt_dpi_host_activation(context, logicalProcess))
      return dpiHostStatusUnlocked(context, logicalProcess, outState);
    auto indexed = context->scheduledDesignTaskIndices.find(logicalProcess);
    if (indexed == context->scheduledDesignTaskIndices.end() ||
        indexed->second >= context->scheduledDesignTasks.size())
      return TALOS_RT_INVALID_HANDLE;
    const ScheduledDesignTask &task =
        context->scheduledDesignTasks[indexed->second];
    if (task.id != logicalProcess)
      return TALOS_RT_INVALID_HANDLE;
    if (task.terminated)
      return TALOS_RT_OK;
    *outState = task.explicitlySuspended ? TALOS_RT_PROCESS_EXPLICITLY_SUSPENDED
                : task.suspendKind != TALOS_RT_SUSPEND_NONE
                    ? TALOS_RT_PROCESS_WAITING
                    : TALOS_RT_PROCESS_RUNNING;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_process_event_pending(
    talos_rt_context *context, uint64_t logicalProcess, uint32_t *outPending) {
  if (outPending)
    *outPending = 0;
  if (!context || !logicalProcess || !outPending)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    // Read the latch directly: readiness also tests the current region and
    // can run sensitivity evaluators, neither of which is appropriate while
    // qualifying an IEEE 1801-2018 9.7.3 NBA transaction.
    auto pending = [](const auto &process) {
      return process.signalTriggered ||
             (process.signalLatch && process.signalLatch->triggered);
    };
    if (logicalProcess & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
      uint64_t token = logicalProcess & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      if (context->killedNativeProcesses.count(token) ||
          context->terminatedNativeProcesses.count(token))
        return TALOS_RT_OK;
      auto index = context->scheduledProcessIndices.find(token);
      if (index == context->scheduledProcessIndices.end() ||
          index->second >= context->scheduledProcesses.size())
        return TALOS_RT_INVALID_HANDLE;
      const auto &process = context->scheduledProcesses[index->second];
      if (process.token != token || !process.instance)
        return TALOS_RT_INVALID_HANDLE;
      *outPending = pending(process);
      return TALOS_RT_OK;
    }
    if (context->killedDesignTasks.count(logicalProcess) ||
        context->terminatedDesignTasks.count(logicalProcess))
      return TALOS_RT_OK;
    // An executing bytecode task is removed from the calendar vector. Read
    // its live record, including a new occurrence latched during its handler.
    // A synchronous observer may temporarily borrow the logical identity;
    // the live task pointer still identifies the dequeued producer.
    const ScheduledDesignTask *process =
        findExecutingDesignTask(context, logicalProcess);
    if (!process) {
      auto index = context->scheduledDesignTaskIndices.find(logicalProcess);
      if (index != context->scheduledDesignTaskIndices.end() &&
          index->second < context->scheduledDesignTasks.size())
        process = &context->scheduledDesignTasks[index->second];
    }
    if (!process || process->id != logicalProcess)
      return TALOS_RT_INVALID_HANDLE;
    if (!process->terminated)
      *outPending = pending(*process);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status
talos_rt_process_object_identity(talos_rt_context *context,
                                 uint64_t logicalProcess,
                                 uint64_t *outIdentity) noexcept {
  if (!outIdentity)
    return TALOS_RT_INVALID_ARGUMENT;
  *outIdentity = 0;
  if (!context || logicalProcess == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    talos_rt_process_state state{};
    talos_rt_status status =
        talos_rt_v1_process_status(context, logicalProcess, &state);
    if (status != TALOS_RT_OK)
      return status;
    auto [entry, inserted] =
        context->processObjectIdentities.try_emplace(logicalProcess, 0);
    if (inserted) {
      status = talos_rt_managed_identity_reserve(context, &entry->second);
      if (status != TALOS_RT_OK) {
        context->processObjectIdentities.erase(entry);
        return status;
      }
    }
    *outIdentity = entry->second;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_monitor_register(talos_rt_context *context, uint64_t processToken,
                             uint32_t designProcess) {
  if (!context || processToken == 0 || designProcess > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint64_t replacement =
        designProcess ? processToken
                      : TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | processToken;
    uint64_t previous = context->monitorLogicalProcessToken;
    // IEEE 1800-2023 21.2.3: a new display list leaves the monitor flag alone.
    // While $monitoroff holds it off, the list waits for $monitoron.
    context->monitorLogicalProcessToken = replacement;
    if (previous != replacement)
      wakeMonitorProcessUnlocked(context, previous);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_monitor_register_logical(talos_rt_context *context,
                                     uint64_t logicalProcess) {
  if (logicalProcess == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  bool native = (logicalProcess & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0;
  uint64_t token = native
                       ? logicalProcess & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG
                       : logicalProcess;
  return talos_rt_v1_monitor_register(context, token, native ? 0 : 1);
}

extern "C" talos_rt_status
talos_rt_v1_file_monitor_register_logical(talos_rt_context *context,
                                          uint64_t logicalProcess,
                                          uint32_t descriptor, uint64_t epoch) {
  if (!context || logicalProcess == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    context->fileMonitors[logicalProcess] = {descriptor, epoch};
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

void talos_rt_cancel_file_monitors_unlocked(talos_rt_context *context) {
  for (auto monitor = context->fileMonitors.begin();
       monitor != context->fileMonitors.end();) {
    if (talos_rt_bound_channels_unlocked(context, monitor->second.descriptor,
                                         monitor->second.epoch) != 0) {
      ++monitor;
      continue;
    }
    uint64_t token = monitor->first;
    monitor = context->fileMonitors.erase(monitor);
    wakeMonitorProcessUnlocked(context, token);
  }
}

extern "C" uint32_t talos_rt_v1_monitor_current(talos_rt_context *context) {
  if (!context)
    return 0;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint64_t active = context->activeLogicalProcessToken;
    return active != 0 && (active == context->monitorLogicalProcessToken ||
                           context->fileMonitors.count(active) != 0)
               ? 1
               : 0;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" uint32_t talos_rt_v1_monitor_enabled(talos_rt_context *context) {
  if (!context)
    return 1;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    return context->monitorEnabled || context->activeLogicalProcessToken !=
                                          context->monitorLogicalProcessToken;
  }
  TALOS_RT_CATCH_ALL { return 1; }
}

extern "C" void talos_rt_v1_scheduler_fail(talos_rt_context *context,
                                           talos_rt_status status) {
  if (!context || status == TALOS_RT_OK)
    return;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->schedulerStatus == TALOS_RT_OK)
      context->schedulerStatus = status;
  }
  TALOS_RT_CATCH_ALL {}
}

extern "C" talos_rt_status
talos_rt_v1_native_state_register_static(talos_rt_context *context, uint32_t id,
                                         uint64_t bitOffset,
                                         uint64_t bitWidth) {
  if (!context || id == 0 || id > TALOS_RT_STABLE_HANDLE_MAX_STATIC_ID ||
      bitWidth == 0 || bitOffset > UINT64_MAX - bitWidth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    NativeStaticState state{bitOffset, bitWidth};
    auto [entry, inserted] = context->nativeStaticStates.emplace(id, state);
    if (!inserted && (entry->second.bitOffset != bitOffset ||
                      entry->second.bitWidth != bitWidth)) {
      context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
      return TALOS_RT_INVALID_ARGUMENT;
    }
    if (inserted) {
      context->nativeStaticStateRangesValid = false;
      context->nativeStaticStatesWithinPlanes = false;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status
talos_rt_v1_native_state_bind_shared(talos_rt_context *context, uint8_t *value,
                                     uint8_t *unknown, uint64_t bitCount) {
  if (!context || !value || (!unknown && !context->twoState()) ||
      value == unknown ||
      (reinterpret_cast<uintptr_t>(value) % alignof(uint64_t)) ||
      (reinterpret_cast<uintptr_t>(unknown) % alignof(uint64_t)))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  ContextMutexLock lock(context);
  if (!context->execution || context->execution->observer_count ||
      context->vpiObservationDemand ||
      context->nativeStateSharingRevokedByVPI ||
      (context->execution->flags & TALOS_RT_EXECUTION_COVERAGE_SCHEMA) ||
      context->nativeStateValue || context->nativeSchedulePlan ||
      !context->nativeStaticStates.empty() ||
      !context->scheduledProcesses.empty())
    return TALOS_RT_INVALID_LIFECYCLE;
  if (!validNativeStatePlanesUnlocked(context, value, unknown, bitCount))
    return TALOS_RT_LAYOUT_MISMATCH;
#if (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(_WIN32)
  context->stateValue.bind(value, (bitCount + 63) / 64);
  context->stateUnknown.bind(unknown, (bitCount + 63) / 64);
  context->nativeStateSharingAllowed = true;
  if (bitCount % 64) {
    uint64_t mask = (uint64_t{1} << (bitCount % 64)) - 1;
    context->stateValue.back() &= mask;
    context->stateUnknown.back() &= mask;
  }
  context->nativeStateValue = value;
  context->nativeStateUnknown = unknown;
  context->nativeStateBitCount = bitCount;
  return TALOS_RT_OK;
#else
  return TALOS_RT_TIER_UNAVAILABLE;
#endif
}

extern "C" talos_rt_status
talos_rt_v1_native_state_sync(talos_rt_context *context, uint8_t *value,
                              uint8_t *unknown, uint64_t bitCount) {
  if (!context || !value || (!unknown && !context->twoState()))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->execution || context->execution->state_bit_count > bitCount ||
        (context->execution->state_bit_count + 7) / 8 != (bitCount + 7) / 8 ||
        !validNativeStatePlanesUnlocked(context, value, unknown,
                                        context->execution->state_bit_count))
      return TALOS_RT_LAYOUT_MISMATCH;
    // Checkpoint callbacks sync on every entry and exit. Bound-check the
    // immutable layout once instead of rescanning every static root.
    if (!context->nativeStaticStatesWithinPlanes) {
      for (const auto &[id, state] : context->nativeStaticStates)
        if (state.bitOffset > context->execution->state_bit_count ||
            state.bitWidth >
                context->execution->state_bit_count - state.bitOffset)
          return TALOS_RT_LAYOUT_MISMATCH;
      // The native generic scheduler also repeatedly decodes static handles.
      // Populate its dense compiler-ID index before spawning any process;
      // irregular or later registrations continue to use the immutable map.
      if (!context->nativeSchedulePlan && context->nativeScheduleStaticStateIndex.empty() &&
          context->scheduledProcesses.empty() && context->scheduledDesignTasks.empty() &&
          !context->activeNativeProcess && !context->nativeStaticStates.empty()) {
        const auto count = context->nativeStaticStates.size();
        if (std::all_of(context->nativeStaticStates.begin(), context->nativeStaticStates.end(),
                        [count](const auto &entry) { return entry.first <= count; })) {
          std::vector<NativeStaticState> index(count + 1);
          for (const auto &[id, state] : context->nativeStaticStates)
            index[id] = state;
          context->nativeScheduleStaticStateIndex = std::move(index);
        }
      }
      context->nativeStaticStatesWithinPlanes = true;
    }
    if (!importNativeStatePlanesUnlocked(context, value, unknown,
                                         context->execution->state_bit_count))
      return TALOS_RT_LAYOUT_MISMATCH;
    context->nativeStateValue = value;
    context->nativeStateUnknown = unknown;
    context->nativeStateBitCount = bitCount;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_native_state_bind_specialization(talos_rt_context *context,
                                             uint32_t *fast) {
  if (!context || !fast)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  if (context->nativeSchedulePlan || !context->nativeStateValue ||
      (!context->nativeStateUnknown && !context->twoState()) ||
      !context->nativeStateBitCount ||
      (context->nativeStateSpecializationFast &&
       context->nativeStateSpecializationFast != fast))
    return TALOS_RT_INVALID_LIFECYCLE;
  *fast = 0;
  context->nativeStateSpecializationFast = fast;
  refreshNativeStaticSpecializationFastUnlocked(context);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_native_state_bind_continuous(talos_rt_context *context,
                                         uint8_t **value, uint8_t **unknown,
                                         uint8_t **mask) {
  if (!context || !value || !unknown || !mask)
    return TALOS_RT_INVALID_ARGUMENT;
  *value = *unknown = *mask = nullptr;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->nativeStateValue ||
        (!context->nativeStateUnknown && !context->twoState()) ||
        !context->nativeStateBitCount)
      return TALOS_RT_INVALID_LIFECYCLE;
    size_t limbs = context->stateValue.size();
    if (context->continuousValue.empty())
      context->continuousValue.assign(limbs, 0);
    if (context->continuousUnknown.empty()) {
      if (context->twoState())
        context->continuousUnknown.assignZero(limbs);
      else
        context->continuousUnknown.assign(limbs, 0);
    }
    if (context->continuousMask.size() != limbs) {
      CanonicalPlane mask;
      mask.assign(limbs, 0);
      size_t retained = std::min(limbs, context->continuousMask.size());
      if (retained)
        std::copy_n(context->continuousMask.data(), retained, mask.data());
      context->continuousMask.swap(mask);
    }
    *value = reinterpret_cast<uint8_t *>(context->continuousValue.data());
    *unknown = reinterpret_cast<uint8_t *>(context->continuousUnknown.data());
    *mask = reinterpret_cast<uint8_t *>(context->continuousMask.data());
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" void talos_rt_v1_scheduler_notify(talos_rt_context *context) {
  if (!context)
    return;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
  }
  TALOS_RT_CATCH_ALL {}
}

void latchSchedulerErrorUnlocked(talos_rt_context *context) noexcept {
  context->schedulerFinishStatus = TALOS_RT_FATAL;
}

/// The status of a scheduler step that returns before the simulation ends.
/// An error latched by $error (IEEE 1800-2023 20.10) is only the final exit
/// status and does not stop the simulation, so a step reports it once a
/// finish has been requested and is otherwise OK.
static talos_rt_status
midSimulationStatusUnlocked(const talos_rt_context *context) noexcept {
  return context->schedulerFinishRequested.load(std::memory_order_relaxed)
             ? context->schedulerFinishStatus
             : TALOS_RT_OK;
}

/// An attempt of a concurrent assertion is disabled if its disable condition
/// is true at any time up to its end, inclusive (IEEE 1800-2023 16.12), and one
/// that is still pending ends with the simulation. A canceller that the time
/// step of $finish woke thus still runs, before the attempts are reported as
/// unfinished. It is the only process of the normal phase that does.
static void
carryCancellersToFinalsUnlocked(talos_rt_context *context) noexcept {
  if (!context->prioritySignalPending)
    return;
  for (ScheduledProcess &process : context->scheduledProcesses) {
    if (!process.instance || !process.prioritySignal ||
        !process.signalTriggered || process.phase != 0)
      continue;
    talos_rt_computed_wait_record_v1 *wait = computedWait(process);
    if (!wait || !computedWaitCancelsAttempts(*wait))
      continue;
    TALOS_RT_TRY { context->dormantNativeFinals.insert(process.token); }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
      return;
    }
    process.phase = 1;
    process.urgent = true;
  }
  talos_rt_carry_cancellers_to_finals_unlocked(context);
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
}

void enterFinalPhaseUnlocked(talos_rt_context *context) noexcept {
  if (context->vpiState)
    talos_rt_vpi_termination_reached(context);
  // Exhaustion latches schedulerStatus, which the scheduler returns next.
  if (context->schedulerCohortEnabled && !context->schedulerRunningFinals &&
      nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_ACTIVE) !=
          TALOS_RT_OK)
    return;
  if (!context->schedulerRunningFinals) {
    carryCancellersToFinalsUnlocked(context);
    // No other normal-phase activation may run after this point. All final
    // starts were indexed at registration.
    std::swap(context->nativePollCandidates, context->dormantNativeFinals);
    context->dormantNativeFinals.clear();
    if (context->nativeReadyPublicationBatch)
      context->nativeReadyPublicationBatch->valid = false;
  }
  context->schedulerRunningFinals = true;
  uint32_t pending = 1;
  context->schedulerFinishRequested.compare_exchange_strong(
      pending, kSchedulerFinishConsumedByFinals, std::memory_order_relaxed);
}

// Whether the running process is a final procedure, or is not known.
static bool runsFinalProcedureUnlocked(talos_rt_context *context) {
  uint64_t active = context->activeLogicalProcessToken;
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if ((TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token) == active)
      return process.finalProcedure;
  // A running bytecode process is not in the list of scheduled ones.
  if (const ScheduledDesignTask *task = context->activeDesignTask)
    return task->finalProcedure;
  return true;
}

static void requestExplicitFinishUnlocked(talos_rt_context *context,
                                          uint32_t verbosity,
                                          talos_rt_status status) {
  // Only a finish from within a final procedure ends the simulation at once
  // (IEEE 1800-2023 9.2.3). The action of an assertion still unfinished at the
  // end runs before the final procedures and does not stop them.
  if (context->schedulerRunningFinals && runsFinalProcedureUnlocked(context))
    context->schedulerFinalsAborted = true;
  context->schedulerFinishRequested.store(1, std::memory_order_relaxed);
  context->nativePeriodicTerminationRequested = 1;
  context->schedulerFinishVerbosity = verbosity;
  if (status != TALOS_RT_OK)
    context->schedulerFinishStatus = status;
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_finish(talos_rt_context *context, uint32_t verbosity) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    requestExplicitFinishUnlocked(context, verbosity, TALOS_RT_OK);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" uint32_t
talos_rt_v1_scheduler_program_owned(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint64_t owner = context->activeProgramOwner;
    uint64_t current = context->activeLogicalProcessToken;
    if (!owner || !current)
      return 0;
    auto found = context->programProcesses.find(owner);
    return found != context->programProcesses.end() &&
           found->second.count(current) != 0;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_program_exit(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint64_t owner = 0;
    uint64_t current = 0;
    std::vector<uint64_t> members;
    {
      ContextMutexLock lock(context);
      owner = context->activeProgramOwner;
      current = context->activeLogicalProcessToken;
      if (!owner || !current) {
        setLastErrorUnlocked(
            context,
            "$exit is only valid in a thread owned by a program instance");
        return TALOS_RT_INVALID_LIFECYCLE;
      }
      auto found = context->programProcesses.find(owner);
      if (found == context->programProcesses.end() ||
          found->second.count(current) == 0)
        return TALOS_RT_INVALID_LIFECYCLE;
      members.reserve(found->second.size());
      for (uint64_t member : found->second)
        if (member != current)
          members.push_back(member);
      members.push_back(current);
    }
    // The kill of the current thread (or of an ancestor that takes it along)
    // ends it at once; its caller unwinds as after a kill of itself (9.7).
    bool killedCurrent = false;
    for (uint64_t member : members) {
      talos_rt_process_control_disposition disposition =
          TALOS_RT_PROCESS_CONTROL_CONTINUE;
      talos_rt_status status = talos_rt_v1_process_control(
          context, member, TALOS_RT_PROCESS_CONTROL_KILL, &disposition);
      if (status != TALOS_RT_OK)
        return status;
      killedCurrent |= disposition == TALOS_RT_PROCESS_CONTROL_KILL_CURRENT;
    }
    return killedCurrent ? TALOS_RT_PROCESS_KILLED_CURRENT : TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_stop(talos_rt_context *context,
                                                      uint32_t verbosity) {
  // IEEE 1800-2023 38.36.3: $stop enters and at once leaves the interactive
  // mode a batch simulation does not have; VPI delivers cbEnterInteractive and
  // cbExitInteractive once the stopping process returns to the scheduler.
  if (context && context->vpiState)
    talos_rt_vpi_stop_requested(context);
  // Standalone executables have no interactive command loop in which a
  // stopped design can remain suspended. Keep the request distinct at the ABI
  // boundary, but use the documented batch-mode termination policy.
  return talos_rt_v1_scheduler_finish(context, verbosity);
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_fatal(talos_rt_context *context, uint32_t verbosity) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (context->vpiState)
    talos_rt_vpi_run_time_error(context, "run-time fatal error");
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    requestExplicitFinishUnlocked(context, verbosity, TALOS_RT_FATAL);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_error(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (context->vpiState)
    talos_rt_vpi_run_time_error(context, "run-time error");
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    latchSchedulerErrorUnlocked(context);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

// Generated publication fences load the same word as the runtime query.
// Link the offset from the target runtime so generated code need not know
// the C++ context layout or the layout selected by the compiler host.
static_assert(std::atomic<uint32_t>::is_always_lock_free);
static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t));
static_assert(alignof(std::atomic<uint32_t>) >= alignof(uint32_t));
static_assert(sizeof(talos_rt_context) <= INT32_MAX);
// Clang and GCC support offsetof for this non-standard-layout context.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
extern "C" const uint32_t talos_rt_v1_scheduler_finish_offset =
    offsetof(talos_rt_context, schedulerFinishRequested);
#pragma GCC diagnostic pop

extern "C" uint32_t
talos_rt_v1_scheduler_termination_requested(talos_rt_context *context) {
  // IEEE 1800-2023 20.2/20.10/24.7: observe the finish/stop/fatal/program
  // completion latch without changing when callers test it. This query does
  // not access finish status or any other mutex-protected context state.
  // Final procedures run after the latch was consumed and observe only a
  // request they make themselves (9.2.3).
  if (!context)
    return 0;
  return context->schedulerFinishRequested.load(std::memory_order_relaxed) & 1;
}

extern "C" uint32_t *
talos_rt_v1_scheduler_termination_word(talos_rt_context *context) {
  // IEEE 1800-2023 20.2/20.10/24.7: every finish/stop/fatal request
  // (requestExplicitFinishUnlocked), also the one a program's end makes at
  // the end of its time slot, sets this word; the periodic loop
  // receives the same address in its control block (termination_requested).
  return context ? &context->nativePeriodicTerminationRequested : nullptr;
}

extern "C" uint64_t talos_rt_v1_scheduler_time(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    return context->schedulerTime;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" uint64_t talos_rt_v1_scheduler_cohort(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    // Lazy observational bookkeeping keeps unrelated simulations out of the
    // protocol. An unused query can be eliminated: no observable identity
    // exists before the first query whose result is retained by its caller.
    if (!context->schedulerCohortEnabled) {
      if (context->activeExecRegion <= TALOS_RT_REGION_POSTPONED)
        context->schedulerCohortRegion =
            schedulerCohortRegion(context->activeExecRegion);
      context->schedulerCohortEnabled = true;
    }
    return context->schedulerCohort;
  }
  TALOS_RT_CATCH_ALL { return 0; }
}

extern "C" void talos_rt_v1_scheduler_track_cohorts(talos_rt_context *context) {
  if (context)
    context->schedulerCohortEnabled = true;
}

__attribute__((noinline, cold)) talos_rt_status
nextSchedulerCohortUnlocked(talos_rt_context *context, uint32_t region) {
  if (context->schedulerCohort == UINT64_MAX) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return context->schedulerStatus;
  }
  ++context->schedulerCohort;
  context->schedulerCohortRegion = region;
  return TALOS_RT_OK;
}

__attribute__((noinline, cold)) talos_rt_status admitSchedulerRegionUnlocked(
    talos_rt_context *context, uint32_t region, bool &retry) {
  if (isInactiveSchedulerRegion(region)) {
    retry = true;
    return promoteInactiveResumptionsUnlocked(context, region);
  }
  if (!context->schedulerCohortEnabled)
    return TALOS_RT_OK;
  // A barrier's updates begin a new evaluation cycle in their region set.
  if (region == TALOS_RT_REGION_NBA)
    return nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_ACTIVE);
  if (region == TALOS_RT_REGION_RE_NBA)
    return nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_REACTIVE);
  if (context->schedulerCohortRegion == region)
    return TALOS_RT_OK;
  return nextSchedulerCohortUnlocked(context, region);
}

// Capture the canonical sampled plane before any executable region, then
// publish one private event to sampled computed observers. The event is
// enabled lazily by observer registration, so designs without asynchronous
// sampled conditions pay no per-slot observer-scan cost.
talos_rt_status runPreponedHooks(talos_rt_context *context,
                                 talos_rt_sampled_plane_copy copy) {
  // IEEE 1800-2023 10.3, 15.5.3: the triggered state of a named event ends
  // when simulation time advances. Wake only direct managed waiters
  // (continuous assignments and port connections), not event controls or wait
  // statements, and run them urgently at the start of the new time slot.
  if (context->preponedSlotHooks & kTriggeredSlotHook) {
    context->preponedSlotHooks &= ~kTriggeredSlotHook;
    std::vector<uint64_t> expired;
    expired.swap(context->activeTriggeredEvents);
    for (uint64_t stableID : expired) {
      if (auto found = context->events.find(stableID);
          found != context->events.end())
        found->second.expirationPending = false;
      auto watched = context->eventWatchTokens.find(stableID);
      if (watched != context->eventWatchTokens.end() &&
          !talos_rt_notify_managed_waiters_unlocked(context, watched->second,
                                                    /*urgent=*/true))
        return context->schedulerStatus;
    }
  }
  if (context->preponedSlotHooks & kPreponedSnapshotSlotHook) {
    talos_rt_status status = talos_rt_capture_preponed_unlocked(context, copy);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (context->preponedSlotHooks & kVPISignalSlotHook)
    talos_rt_vpi_signal_poll_unlocked(context);
  if (context->preponedSlotHooks & kVPINextTimeSlotHook)
    if (auto status = talos_rt_vpi_enter_time_slot_unlocked(context);
        status != TALOS_RT_OK)
      return status;
  if (!(context->preponedSlotHooks & kPreponedObserverSlotHook))
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    EventState &event = context->events[TALOS_RT_STABLE_HANDLE_PREPONED_EVENT];
    if (++event.generation == 0)
      event.generation = 1;
    event.lastTriggeredTime = context->schedulerTime;
    if (!talos_rt_notify_event_order_waiters_unlocked(
            context, TALOS_RT_STABLE_HANDLE_PREPONED_EVENT))
      return context->schedulerStatus;
    if (!talos_rt_notify_observer_event_unlocked(
            context, TALOS_RT_STABLE_HANDLE_PREPONED_EVENT))
      return context->schedulerStatus;
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status publishTimeStepUnlocked(talos_rt_context *context) {
  if (context->timeStepPublished == context->schedulerTime)
    return TALOS_RT_OK;
  context->timeStepPublished = context->schedulerTime;
  const uint64_t bit = context->timeStepBit;
  const uint64_t old = loadPackedBits(context->stateValue, bit, 1);
  const uint8_t oldValue = static_cast<uint8_t>(old);
  const uint8_t newValue = oldValue ^ 1, zero = 0, one = 1;
  if (!storeNativeScheduleStateUnlocked(context, bit, 1, newValue, 0,
                                        uint64_t{0}))
    return TALOS_RT_LAYOUT_MISMATCH;
  storePackedBits(context->stateValue, bit, 1, uint64_t{newValue});
  if (!publishCommittedSignalTransitionUnlocked(
          context, context->timeStepHandle, 1, &one, &newValue, &oldValue,
          &oldValue, &zero, &newValue, &zero))
    return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                   : context->schedulerStatus;
  return TALOS_RT_OK;
}

talos_rt_status
enterSchedulerTimeSlotUnlocked(talos_rt_context *context,
                               talos_rt_sampled_plane_copy copy) {
  if (context->schedulerPreponedTime == context->schedulerTime)
    return TALOS_RT_OK;
  if (!context->suspendedObservedWaiters.empty()) [[unlikely]]
    talos_rt_drop_suspended_observed_wakes_unlocked(context);
  if (context->schedulerCohortEnabled) {
    talos_rt_status cohort =
        nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_ACTIVE);
    if (cohort != TALOS_RT_OK)
      return cohort;
  }
  // IEEE 1800-2023 4.4-4.5, 16.5.1: sample before executable regions and
  // retain that sample through all Active/NBA iterations and tier changes.
  if (context->preponedSlotHooks) {
    talos_rt_status status = runPreponedHooks(context, copy);
    if (status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return status;
    }
  }
  context->schedulerPreponedTime = context->schedulerTime;
  context->schedulerSlotProgress = 0;
  context->schedulerSlotWatch = context->schedulerSlotWatchStart;
  // A time step without an NBA region leaves its order behind.
  if (context->nbaOrderUsed) [[unlikely]] {
    endOrderedNBAsUnlocked(context);
    clearOrderedNBAsUnlocked(context);
  }
  talos_rt_status status = admitDueProcessDelaysUnlocked(context);
  if (status != TALOS_RT_OK)
    return status;
  if (context->staticNBASlowRootsPresent) {
    std::fill(context->staticNBASlowRoots.begin(),
              context->staticNBASlowRoots.end(), uint8_t{0});
    context->staticNBASlowRootsPresent = false;
  }
  if (context->preponedSlotHooks & kCoverageSlotHook &&
      context->coverageStep != context->schedulerTime) [[unlikely]] {
    context->preponedSlotHooks &= ~kCoverageSlotHook;
    context->coverageStep = UINT64_MAX;
    if (talos_rt_status published =
            talos_rt_publish_coverage(context, TALOS_RT_OK);
        published != TALOS_RT_OK)
      return context->schedulerStatus = published;
  }
  // The step is entered: its first event can wake processes.
  if (context->preponedSlotHooks & (kTimeStepSlotHook | kNextStepSlotHook) &&
      context->timeStepPublished != context->schedulerTime) [[unlikely]] {
    if (context->preponedSlotHooks & kNextStepSlotHook) {
      context->preponedSlotHooks &= ~kNextStepSlotHook;
      refreshHandoffHook(context);
    }
    if (talos_rt_status published = publishTimeStepUnlocked(context);
        published != TALOS_RT_OK)
      return context->schedulerStatus = published;
  }
  refreshNativeStaticSpecializationFastUnlocked(context);
  return TALOS_RT_OK;
}

template <bool MayHold>
static uint32_t findDueNBABarrierRegionUnlocked(const talos_rt_context *context,
                                                bool includeGenerated) {
  // Staging of the coordinator precedes an update of the NBA region.
  if constexpr (MayHold)
    if (context->vpiNBACapture & kVPINBACaptureHolding) [[unlikely]] {
      uint32_t region =
          findDueNBABarrierRegionUnlocked<false>(context, includeGenerated);
      return region == TALOS_RT_REGION_NBA ? UINT32_MAX : region;
    }
  uint32_t barrierRegion = UINT32_MAX;
  auto considerBarrier = [&](const auto &entries) {
    for (const auto &entry : entries) {
      if constexpr (std::is_same_v<std::decay_t<decltype(entry)>,
                                   ScheduledDesignNBA>)
        if (!entry.sequence)
          continue;
      if (entry.dueTime <= context->schedulerTime &&
          schedulerRegionEligible(context, entry.execRegion))
        barrierRegion = std::min(barrierRegion, entry.execRegion);
    }
  };
  // Region eligibility is invariant during this query. Keep its reactive
  // predicate outside the ordinary queue scan (IEEE 1800-2023 4.5).
  // Reaching the queue's conservative region bound proves the minimum even
  // with future or cancelled entries. Otherwise inspect the complete queue.
  if (context->schedulerDrainingReactive) {
    for (const ScheduledNBA &entry : context->scheduledNBAs) {
      if (!entry.cancelled && entry.dueTime <= context->schedulerTime &&
          schedulerRegionEligible(context, entry.execRegion))
        barrierRegion = std::min(barrierRegion, entry.execRegion);
      if (barrierRegion != UINT32_MAX &&
          barrierRegion == context->scheduledNBARegionLowerBound)
        break;
    }
  } else {
    for (const ScheduledNBA &entry : context->scheduledNBAs) {
      if (!entry.cancelled && entry.dueTime <= context->schedulerTime)
        barrierRegion = std::min(barrierRegion, entry.execRegion);
      if (barrierRegion != UINT32_MAX &&
          barrierRegion == context->scheduledNBARegionLowerBound)
        break;
    }
  }
  if (const auto &calendar = context->scheduledInertialPathNBAs;
      !calendar.empty()) {
    for (uint32_t region : {TALOS_RT_REGION_ACTIVE, TALOS_RT_REGION_REACTIVE}) {
      if (region >= barrierRegion || !schedulerRegionEligible(context, region))
        continue;
      auto it = firstInRegion(calendar, region);
      if (it != calendar.end() && it->first.time <= context->schedulerTime)
        barrierRegion = region;
    }
  }
  for (uint32_t region : {TALOS_RT_REGION_NBA, TALOS_RT_REGION_RE_NBA})
    if (const ScheduledManagedNBA *entry =
            context->scheduledManagedNBAs.front(region);
        entry && entry->dueTime <= context->schedulerTime &&
        schedulerRegionEligible(context, region))
      barrierRegion = std::min(barrierRegion, region);
  considerBarrier(context->scheduledDesignNBAs);
  considerBarrier(context->scheduledDesignEvents);
  if (const ReplaceableEventFeatureState *replaceable =
          talos_rt_replaceable_events(context);
      replaceable && !replaceable->calendar.empty()) {
    // An ineligible Active event at the front must not hide a due Re-NBA
    // event later in the calendar (IEEE 1800-2023 4.5).
    for (const auto &event : replaceable->calendar) {
      if (event.first.first > context->schedulerTime)
        break;
      if (schedulerRegionEligible(context, event.second.execRegion))
        barrierRegion = std::min(barrierRegion, event.second.execRegion);
    }
  }
  if (!context->schedulerDrainingReactive &&
      !context->scheduledPassSwitchEvents.empty() &&
      context->scheduledPassSwitchEvents.begin()->first.first <=
          context->schedulerTime)
    barrierRegion =
        std::min(barrierRegion, static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE));
  // IEEE 1800-2023 4.4.2.4, 4.4.2.8, 4.5: generated/static NBA roots
  // cannot precede an already selected NBA (or eligible Re-NBA) barrier.
  // Checkpoints within a large Active batch must not rescan every staged
  // root just to rediscover the same synchronization boundary.
  uint32_t earliestNative = nativeNBABarrierLowerBound(context);
  if (barrierRegion > earliestNative)
    barrierRegion = std::min(
        barrierRegion,
        nextDueNativeNBABarrierRegionUnlocked(context, includeGenerated));
  return barrierRegion;
}

uint32_t nextDueNBABarrierRegionUnlocked(const talos_rt_context *context,
                                         bool includeGenerated) {
  return findDueNBABarrierRegionUnlocked<true>(context, includeGenerated);
}

uint32_t nativeAOTContinuationRank(const ScheduledProcess &scheduled,
                                   uint32_t continuation) {
  return lookupNativeContinuation(scheduled.continuationRanks, continuation,
                                  scheduled.scheduleRank);
}

void updateNativeAOTContinuationRank(ScheduledProcess &scheduled,
                                     uint32_t continuation) {
  // Nested task continuations are not IDs in the suspended caller's rank
  // table. They retain their logical process's ordering until that caller
  // returns to its own generated continuation.
  if (scheduled.suspendedAOTActorSlot != UINT32_MAX)
    return;
  scheduled.scheduleRank = nativeAOTContinuationRank(scheduled, continuation);
}

talos_rt_status
suspendNativeAOTTaskCallerUnlocked(talos_rt_context *context,
                                   ScheduledProcess &scheduled) {
  uint32_t slot = scheduled.aotActorSlot;
  if (slot == UINT32_MAX)
    return TALOS_RT_OK;
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || slot >= context->nativeScheduleActors.size() ||
      context->nativeScheduleActors[slot] != scheduled.instance ||
      scheduled.suspendedAOTActorSlot != UINT32_MAX)
    return TALOS_RT_INVALID_LIFECYCLE;
  auto status = plan->bind(plan->mutable_state, context, slot, nullptr);
  if (status != TALOS_RT_OK)
    return status;
  // IEEE 1800-2023 13.3: the caller resumes after its task completes. Keep
  // its generated frame layout and continuation inventory out of the task's
  // descriptor execution, including during a disturbed-schedule handoff.
  scheduled.suspendedAOTActorSlot = slot;
  scheduled.aotActorSlot = UINT32_MAX;
  context->nativeScheduleActors[slot] = nullptr;
  // The token reserves this identity while the binding is parked. Remove
  // the caller's old waits; the task registers its own waits in the same loop.
  context->nativeScheduleActorTokens[slot] = scheduled.token;
  if (slot < context->nativeScheduleActorNodes.size())
    for (auto [continuation, node] : context->nativeScheduleActorNodes[slot]) {
      (void)continuation;
      clearNativeAOTNodeReadyUnlocked(context, node);
    }
  removeNativeAOTDeadlineUnlocked(context, slot);
  return TALOS_RT_OK;
}

void releaseSignalWaitForDelay(talos_rt_context *context,
                               ScheduledProcess &scheduled) {
  // A source event control waits only while its process is suspended at it
  // and stays disarmed while the process runs (IEEE 1800-2023 9.4.2). Parked
  // through a delay, its subscriptions are disarmed and out of the static
  // watched index, which publications treat as after a removal. A loop that
  // alternates the event control with a delay, `@(posedge clk); #d;`, then
  // re-arms them (unparkSignalWait) instead of rebuilding them each
  // iteration, and any other wait replaces them. Park only plain
  // subscriptions whose removal releases nothing else: no computed,
  // conditional or postponed observer wait, no per-token clock-occurrence or
  // no-change-check records (feature state that removal would erase), and no
  // subscription counted outside the static fanout (its counter and the
  // specialization guard it reset are restored only by a removal).
  bool parkable =
      scheduled.signalLatch && scheduled.signalLatch->disarmWhileRunning &&
      !scheduled.computedObserverWaitRegistered &&
      !scheduled.postponedObserverWait && !context->clockOccurrences &&
      !context->noChangeChecks &&
      std::all_of(scheduled.signalSubscriptions.begin(),
                  scheduled.signalSubscriptions.end(), [](const auto &owned) {
                    return !owned ||
                           (!owned->conditional() &&
                            owned->target ==
                                SignalSubscription::NativeDirectWait &&
                            !owned->outsideStaticFanout);
                  });
  if (parkable) {
    scheduled.signalLatch->armed = false;
    scheduled.signalLatch->triggered = false;
    scheduled.signalLatch->affected = false;
    scheduled.signalLatch->parked = true;
    talos_rt_park_signal_wait_unlocked(context, scheduled.signalSubscriptions);
    return;
  }
  if (!scheduled.signalSubscriptions.empty() ||
      scheduled.computedObserverWaitRegistered)
    talos_rt_unregister_signal_wait_unlocked(
        context, scheduled.signalSubscriptions, scheduled.token, false);
}

void unparkSignalWait(talos_rt_context *context, ScheduledProcess &scheduled) {
  if (!scheduled.signalLatch || !scheduled.signalLatch->parked)
    return;
  talos_rt_unpark_signal_wait_unlocked(context, scheduled.signalSubscriptions);
  scheduled.signalLatch->parked = false;
}

template <typename Scheduled>
static void forgetSignalWake(Scheduled &scheduled) {
  scheduled.signalTriggered = false;
  if (scheduled.signalLatch)
    scheduled.signalLatch->triggered = false;
}

template <typename Scheduled>
static void suspendWait(talos_rt_context *context, Scheduled &scheduled,
                        uint64_t logical,
                        talos_rt_computed_wait_record_v1 *computed) {
  // The clocking block event has occurred with its iff condition true, and the
  // process resumes after the Observed region (9.4.2.3). It waits again.
  if (scheduled.started && scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY &&
      scheduled.observedResumption != ObservedResumption::Ordinary) {
    scheduled.waitOrderFailed = true;
    return;
  }
  if (!scheduled.started ||
      (!computed && scheduled.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       scheduled.suspendKind != TALOS_RT_SUSPEND_EDGE))
    return;
  bool namesBlock = computed && computedWaitNamesBlock(*computed);
  if (scheduled.observedResumption == ObservedResumption::Promoted) {
    forgetSignalWake(scheduled);
    if (namesBlock) {
      forgetPendingBlockEvents(*computed);
      resumeBeforeBlockEvent(scheduled);
      context->postObservedMayRepeat = true;
    } else {
      scheduled.queuedRegion = TALOS_RT_REGION_OBSERVED;
      scheduled.observedResumption = ObservedResumption::Post;
      context->postObservedResumptions.push_back(logical);
    }
  }
  if (!namesBlock && (scheduled.postObserved() ||
                      scheduled.observedResumption == ObservedResumption::End))
    context->suspendedObservedWaiters.insert(logical);
}

void talos_rt_note_suspended_process_unlocked(talos_rt_context *context,
                                              ScheduledProcess &process) {
  suspendWait(context, process, kNativeLogicalProcessTag | process.token,
              process.suspendKind == TALOS_RT_SUSPEND_OBSERVER
                  ? computedWait(process)
                  : nullptr);
}

void talos_rt_note_suspended_design_task_unlocked(talos_rt_context *context,
                                                  ScheduledDesignTask &task) {
  suspendWait(context, task, task.id,
              task.suspendKind == TALOS_RT_SUSPEND_OBSERVER
                  ? currentComputedWait(task)
                  : nullptr);
}

void talos_rt_drop_suspended_observed_wakes_unlocked(
    talos_rt_context *context) {
  auto drop = [](auto *scheduled) {
    if (!scheduled || !scheduled->explicitlySuspended)
      return true;
    forgetSignalWake(*scheduled);
    return false;
  };
  talos::runtime::FlatU64Set &waiters = context->suspendedObservedWaiters;
  // Erasing moves the last entry, which has been visited, to the free place.
  for (size_t index = waiters.size(); index-- != 0;) {
    uint64_t logical = *(waiters.begin() + index);
    if ((logical & kNativeLogicalProcessTag) != 0
            ? drop(findScheduledProcess(context,
                                        logical & ~kNativeLogicalProcessTag))
            : drop(findDesignTask(context, logical)))
      waiters.erase(logical);
  }
}

template <typename Scheduled>
static void resensitizeWait(talos_rt_context *context, Scheduled &scheduled,
                            const talos_rt_wait_record_v1 *wait) {
  if (!scheduled.started || !wait)
    return;
  const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
  switch (scheduled.suspendKind) {
  case TALOS_RT_SUSPEND_CHANGE:
  case TALOS_RT_SUSPEND_EDGE:
    // It tests the condition of its wait statement when it runs (9.4.3, 9.7).
    if ((wait->flags & TALOS_RT_WAIT_CONDITION) != 0) {
      scheduled.signalTriggered = true;
      return;
    }
    // The clocking event of a clocking block has occurred, but the event of
    // the block that the process waits for has not (14.10): it would have
    // dropped the wake.
    if ((scheduled.postObserved() ||
         scheduled.observedResumption == ObservedResumption::End) &&
        signalWaitTriggered(scheduled))
      return;
    forgetSignalWake(scheduled);
    return;
  case TALOS_RT_SUSPEND_EVENT:
    if ((wait->flags & TALOS_RT_WAIT_CONDITION) != 0)
      return;
    scheduled.waitGenerations.clear();
    for (uint32_t index = 0; index != wait->count; ++index) {
      auto event = context->events.find(entries[index].stable_id);
      scheduled.waitGenerations.push_back(
          event == context->events.end() ? 0 : event->second.generation);
    }
    return;
  default:
    return;
  }
}

void talos_rt_resensitize_process_unlocked(talos_rt_context *context,
                                           ScheduledProcess &process) {
  resensitizeWait(context, process, currentWait(process));
  // The wait begins again: what changed meanwhile does not count (9.7).
  if (context->wakeupCheck) [[unlikely]]
    talos_rt_note_sleep_unlocked(context,
                                 kNativeLogicalProcessTag | process.token,
                                 process.suspendKind, currentWait(process));
}

void talos_rt_resensitize_design_task_unlocked(talos_rt_context *context,
                                               ScheduledDesignTask &task) {
  resensitizeWait(context, task, designTaskWait(task));
  if (context->wakeupCheck) [[unlikely]]
    talos_rt_note_sleep_unlocked(context, task.id, task.suspendKind,
                                 designTaskWait(task));
}

void talos_rt_prune_finished_process_parents_unlocked(
    talos_rt_context *context) {
  auto &links = context->finishedProcessParents;
  if (links.empty())
    return;
  std::unordered_set<uint64_t> live;
  auto keepChain = [&](uint64_t parent) {
    for (auto link = links.find(parent);
         link != links.end() && live.insert(parent).second;
         link = links.find(parent))
      parent = link->second;
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance)
      keepChain(process.parent);
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated)
      keepChain(task.parent);
  // An executing design task, and a calling thread left on the host stack by
  // an import call running an exported task, are outside the vectors.
  keepChain(context->activeLogicalProcessParent);
  for (auto *caller = context->resumingProcess; caller; caller = caller->outer)
    keepChain(caller->parent);
  for (const auto &host : context->dpiHostActivations)
    keepChain(host.parent);
  for (auto link = links.begin(); link != links.end();)
    link = live.count(link->first) ? std::next(link) : links.erase(link);
}

std::unordered_set<uint64_t>
talos_rt_collect_process_tree_unlocked(talos_rt_context *context, uint64_t root,
                                       bool &rootLive) {
  const auto &links = context->finishedProcessParents;
  const auto &parentMarks = context->logicalProcessParentsWithChildren;
  uint64_t active = context->activeLogicalProcessToken;
  // A process is marked when it spawns its first child and keeps the mark, or
  // a finished link, while any descendant lives. Without either, the tree of
  // a native process is the process alone.
  if ((root & kNativeLogicalProcessTag) && !parentMarks.count(root) &&
      !links.count(root)) {
    rootLive =
        root == active ||
        findLiveScheduledProcess(context, root & ~kNativeLogicalProcessTag) ||
        std::any_of(context->dpiHostActivations.begin(),
                    context->dpiHostActivations.end(),
                    [&](const auto &host) { return host.logical == root; });
    return {root};
  }
  // Only a live process marked as having spawned a child, or a finished one
  // with a link, can be an ancestor. Remember the parents of the former.
  std::unordered_map<uint64_t, uint64_t> liveParents;
  rootLive = false;
  bool activeScheduled = false;
  auto noteLive = [&](uint64_t token, uint64_t parent) {
    rootLive |= token == root;
    activeScheduled |= token == active;
    if (parentMarks.count(token))
      liveParents.emplace(token, parent);
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance)
      noteLive(kNativeLogicalProcessTag | process.token, process.parent);
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated)
      noteLive(task.id, task.parent);
  // Only an executing design task leaves the scheduler vectors; it carries
  // its parent in the active state. Every other active identity, such as a
  // native process or an observer's waiter, is scheduled with its own parent.
  // A design task parked under an import call (dpiHostActivations) is noted
  // below.
  bool activeDequeued = active != 0 && !activeScheduled;
  if (activeDequeued)
    noteLive(active, context->activeLogicalProcessParent);
  // A bytecode caller of resume() is also dequeued while the waiter is
  // active. Its children still belong to its process tree (9.7).
  for (auto *caller = context->resumingProcess; caller; caller = caller->outer)
    noteLive(caller->logical, caller->parent);
  // So does a design task whose import call is running an exported task.
  for (const auto &host : context->dpiHostActivations)
    noteLive(host.logical, host.parent);

  // Whether `node` is root or one of its descendants, memoized for every
  // ancestor a walk passes so each is resolved once. Scheduler vector order
  // is arbitrary (design tasks are swap-removed), so walking up the parent
  // chain avoids repeated downward sweeps. Chains are acyclic because a
  // parent exists before its child; the bound only stops a walk over
  // corrupted links.
  std::unordered_map<uint64_t, bool> descends{{root, true}};
  std::vector<uint64_t> path;
  size_t maxDepth = liveParents.size() + links.size() + 1;
  auto inTree = [&](uint64_t node) {
    path.clear();
    bool result = false;
    while (node != 0 && path.size() <= maxDepth) {
      if (auto known = descends.find(node); known != descends.end()) {
        result = known->second;
        break;
      }
      path.push_back(node);
      if (auto live = liveParents.find(node); live != liveParents.end())
        node = live->second;
      else if (auto link = links.find(node); link != links.end())
        node = link->second;
      else
        break;
    }
    for (uint64_t walked : path)
      descends.emplace(walked, result);
    return result;
  };

  std::unordered_set<uint64_t> tree{root};
  auto visit = [&](uint64_t token, uint64_t parent) {
    if (parent != 0 && inTree(parent))
      tree.insert(token);
  };
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance)
      visit(kNativeLogicalProcessTag | process.token, process.parent);
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated)
      visit(task.id, task.parent);
  for (const auto &[finished, parent] : links)
    visit(finished, parent);
  if (activeDequeued)
    visit(active, context->activeLogicalProcessParent);
  for (auto *caller = context->resumingProcess; caller; caller = caller->outer)
    visit(caller->logical, caller->parent);
  for (const auto &host : context->dpiHostActivations)
    visit(host.logical, host.parent);
  return tree;
}

bool hasLiveChildUnlocked(const talos_rt_context *context,
                          uint64_t logicalProcess) {
  // An exported task runs as the thread that called it (35.5.1.5).
  uint64_t thread = talos_rt_dpi_thread_of(context, logicalProcess);
  for (const ScheduledProcess &child : context->scheduledProcesses)
    if (child.instance &&
        talos_rt_thread_child(context, kNativeLogicalProcessTag | child.token,
                              child.parent, thread))
      return true;
  for (const ScheduledDesignTask &child : context->scheduledDesignTasks)
    if (!child.terminated &&
        talos_rt_thread_child(context, child.id, child.parent, thread))
      return true;
  // A child parked in an import call runs on in an exported task; a bytecode
  // one is outside the scheduler vectors meanwhile.
  for (const auto &host : context->dpiHostActivations)
    if (talos_rt_thread_child(context, host.logical, host.parent, thread))
      return true;
  return false;
}

talos_rt_status
adoptScheduledSuspendUnlocked(talos_rt_context *context,
                              ScheduledProcess &scheduled,
                              const talos_rt_fragment_action_v1 &action) {
  scheduled.suspendKind = action.suspend_kind;
  scheduled.waitOffset = action.payload;
  scheduled.waitSize = action.auxiliary;
  scheduled.terminationParkSerial = 0;
  if (action.suspend_kind == TALOS_RT_SUSPEND_SEMAPHORE ||
      action.suspend_kind == TALOS_RT_SUSPEND_MAILBOX) {
    if (context->nextWaitSequence == 0)
      return TALOS_RT_OUT_OF_RESOURCES;
    scheduled.waitSequence = context->nextWaitSequence++;
  } else {
    scheduled.waitSequence = 0;
  }
  updateNativeAOTContinuationRank(scheduled, action.continuation);
  scheduled.observedEpoch = context->schedulerEpoch;
  scheduled.waitGenerations.clear();
  scheduled.waitOrderIndex = 0;
  scheduled.waitOrderReady = false;
  scheduled.waitOrderFailed = false;
  scheduled.signalTriggered = false;
  scheduled.startupProcess = false;
  scheduled.urgent = false;
  const talos_rt_wait_record_v1 *wait = currentWait(scheduled);
  if (!wait && action.suspend_kind != TALOS_RT_SUSPEND_OBSERVER)
    return TALOS_RT_INVALID_FRAME;
  if (context->wakeupCheck) [[unlikely]]
    talos_rt_note_sleep_unlocked(context,
                                 kNativeLogicalProcessTag | scheduled.token,
                                 action.suspend_kind, wait);
  if (action.suspend_kind == TALOS_RT_SUSPEND_MAILBOX) {
    talos_rt_status status = talos_rt_mailbox_wait_enqueue(
        context,
        {talos_rt_object_from_managed_word(waitEntries(wait)[0].stable_id),
         scheduled.waitSequence, scheduled.token, wait->flags, true});
    if (status != TALOS_RT_OK)
      return status;
  }
  if (action.suspend_kind == TALOS_RT_SUSPEND_EDGE)
    noteNativeSlotFinalWait(context, wait);
  bool directSignalSuspend = action.suspend_kind == TALOS_RT_SUSPEND_CHANGE ||
                             action.suspend_kind == TALOS_RT_SUSPEND_EDGE;
  const bool fanoutOwnsWait =
      directSignalSuspend &&
      talos_rt_static_fanout_owns_wait_unlocked(context, scheduled);
  if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY)
    releaseSignalWaitForDelay(context, scheduled);
  else if (scheduled.computedObserverWaitRegistered ||
           ((!directSignalSuspend || fanoutOwnsWait) &&
            !scheduled.signalSubscriptions.empty()))
    talos_rt_unregister_signal_wait_unlocked(
        context, scheduled.signalSubscriptions, scheduled.token, false);
  uint64_t delayPayload =
      action.suspend_kind == TALOS_RT_SUSPEND_DELAY ? wait->payload : 1;
  if (!talos_rt_next_queued_region(
          scheduled.homeRegion, action.suspend_kind, delayPayload, action.flags,
          scheduled.queuedRegion, scheduled.observedResumption))
    return TALOS_RT_INVALID_ARGUMENT;
  scheduled.activeHandoff = talos_rt_is_active_handoff(
      scheduled.homeRegion, action.suspend_kind, delayPayload, action.flags);
  if (scheduled.activeHandoff)
    talos_rt_record_active_handoff(context,
                                   kNativeLogicalProcessTag | scheduled.token);
  if (scheduled.postObserved())
    context->postObservedResumptions.push_back(kNativeLogicalProcessTag |
                                               scheduled.token);
  if (action.suspend_kind == TALOS_RT_SUSPEND_EVENT) {
    const talos_rt_wait_entry_v1 *entries = waitEntries(wait);
    scheduled.waitGenerations.reserve(wait->count);
    for (uint32_t index = 0; index != wait->count; ++index) {
      auto event = context->events.find(entries[index].stable_id);
      scheduled.waitGenerations.push_back(
          event == context->events.end() ? 0 : event->second.generation);
    }
  }
  if (action.suspend_kind == TALOS_RT_SUSPEND_EVENT_ORDER &&
      !talos_rt_initialize_event_order_wait_unlocked(
          context, wait, scheduled.waitOrderIndex, scheduled.waitOrderReady,
          scheduled.waitOrderFailed))
    return TALOS_RT_INVALID_FRAME;
  if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY)
    scheduled.wakeTime = wait->payload > UINT64_MAX - context->schedulerTime
                             ? UINT64_MAX
                             : context->schedulerTime + wait->payload;
  if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY)
    indexScheduledProcessDelayUnlocked(context, scheduled);
  if (action.suspend_kind == TALOS_RT_SUSPEND_OBSERVER &&
      !talos_rt_register_computed_signal_wait_unlocked(
          context, computedWait(scheduled), scheduled.token, false,
          scheduled.signalSubscriptions, scheduled.signalLatch,
          scheduled.computedExtraReads))
    return context->schedulerStatus;
  if (action.suspend_kind == TALOS_RT_SUSPEND_OBSERVER)
    awaitBlockEventFromBegin(context, scheduled, *computedWait(scheduled));
  bool sameSignalWait =
      wait && talos_rt_is_clock_occurrence_wait_flags(wait->flags)
          ? talos_rt_same_clock_occurrence_wait_unlocked(context, wait,
                                                         scheduled.token, false)
          // Events that a loop has reported belong to this new wait alone.
          : !context->armingManaged && hasSameDirectSignalWait(scheduled, wait);
  // Also when the plan has been given up since the change.
  if (directSignalSuspend)
    scheduled.signalTriggered =
        scheduled.selfWokenContinuation == scheduled.instance->continuation;
  if (directSignalSuspend && fanoutOwnsWait)
    recordSelfWakeUnlocked(context, scheduled);
  if (fanoutOwnsWait) {
    scheduled.signalLatch.reset();
  } else if (directSignalSuspend) {
    if (sameSignalWait) {
      unparkSignalWait(context, scheduled);
      talos_rt_signal_wait_begins_unlocked(context, wait);
    } else if (!talos_rt_register_signal_wait_unlocked(
                   context, wait, scheduled.signalSubscriptions,
                   scheduled.signalLatch, scheduled.token, false))
      return context->schedulerStatus;
    if (scheduled.signalLatch)
      scheduled.signalLatch->armed = true;
  }
  scheduled.selfWokenContinuation = UINT32_MAX;
  if (terminationWait(scheduled.suspendKind))
    talos_rt_park_termination_wait_unlocked(context, scheduled);
  // IEEE 1800-2023 9.6.1, 16.4.2: without a live child, a wait fork does not
  // suspend the process, so it is no flush point of its deferred reports.
  if (action.suspend_kind == TALOS_RT_SUSPEND_CHILDREN &&
      !hasLiveChildUnlocked(context,
                            kNativeLogicalProcessTag | scheduled.token))
    scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
  return TALOS_RT_OK;
}

namespace {
/// Calls the plan's coordinator from the runtime scheduler loop with yield
/// word `word` (talos_rt_native_schedule_plan.runtime_yield). A coordinator
/// that stopped at a cut for runtime work is owed a call once the runtime has
/// nothing left below that cut's region, or earlier for new ingress.
static talos_rt_status
callNativeCoordinatorUnlocked(talos_rt_context *context,
                              const talos_rt_native_schedule_plan *plan,
                              uint32_t word, bool importPlanes) {
  if (countsSlotRuns(context))
    if (talos_rt_status status =
            talos_rt_count_coordinator_run_unlocked(context);
        status != TALOS_RT_OK)
      return status;
  uint32_t *yield = plan->runtime_yield;
  if (yield)
    *yield = word;
  talos_rt_status status;
  {
    NativeWriterScope writer(context, NativeWriter::Open);
    context->nativeScheduleCoordinatorRunning = true;
    status = plan->timeslot_coordinator(plan->mutable_state, context);
    context->nativeScheduleCoordinatorRunning = false;
  }
  // One that has reached its barrier has left no Active bit; one that stops
  // before it may have.
  if (status != TALOS_RT_OK ||
      (yield && *yield != TALOS_RT_RUNTIME_YIELD_COMMIT))
    deriveGeneratedIngress(context);
  // Outside the native-plan loop, which imports at its next step, the
  // runtime next reads (VPI, SAIF, finals) or exports its own planes.
  if (importPlanes && !importGeneratedPlanesUnlocked(context))
    return TALOS_RT_LAYOUT_MISMATCH;
  if (yield) {
    // A coordinator that did not yield ran its deferred owners and committed
    // its NBA staging.
    uint32_t result = *yield;
    context->nativeScheduleCoordinatorYielded =
        result == TALOS_RT_RUNTIME_YIELD_STAGED ||
        result == TALOS_RT_RUNTIME_YIELD_DEFERRED;
    context->nativeScheduleCoordinatorYieldRegion =
        result == TALOS_RT_RUNTIME_YIELD_DEFERRED ? TALOS_RT_REGION_INACTIVE
                                                  : TALOS_RT_REGION_OBSERVED;
    context->nativeScheduleCoordinatorYieldProgress =
        context->schedulerSlotProgress;
    *yield = TALOS_RT_RUNTIME_YIELD_COMMIT;
  }
  // A coordinator that did not yield holds no staging for an update to wait
  // behind.
  if (!context->nativeScheduleCoordinatorYielded) [[likely]]
    releaseNBAsHeldBehindGeneratedStagingUnlocked(context);
  return status;
}

/// The yield word of a coordinator call: COMMIT for a single step, which
/// passes every cut, FIRST_CUT for a call that passes its first cut, and
/// ALLOWED otherwise. While a publishing NBA commit is pending
/// (talos_rt_context::vpiNBACapture) or the order of the updates is visible,
/// the coordinator asks at every cut, and the runtime passes the cuts the word
/// would have passed there (armCaptureYieldWordUnlocked).
static uint32_t coordinatorYieldWordUnlocked(talos_rt_context *context,
                                             bool firstCut) {
  const uint32_t word = context->nativeScheduleSingleStep
                      ? TALOS_RT_RUNTIME_YIELD_COMMIT
                  : firstCut ? TALOS_RT_RUNTIME_YIELD_FIRST_CUT
                             : TALOS_RT_RUNTIME_YIELD_ALLOWED;
  if (!context->vpiNBACapture && !context->nbaOrderUsed) [[likely]]
    return word;
  dropPastNBAOrderUnlocked(context);
  // The flags describe the call that sets them.
  context->vpiNBACapture &=
      ~(kVPINBACaptureFirstCut | kVPINBACaptureNoYield);
  const bool pending = (context->vpiNBACapture & kVPINBACapturePending) &&
                       context->vpiNBACaptureTime == context->schedulerTime;
  if ((!pending && !context->nbaOrderUsed) ||
      word == TALOS_RT_RUNTIME_YIELD_ALLOWED)
    return word;
  if (context->vpiNBACaptureTime != context->schedulerTime) {
    clearVPINBACaptureUnlocked(context);
    context->vpiNBACaptureTime = context->schedulerTime;
  }
  context->vpiNBACapture |= word == TALOS_RT_RUNTIME_YIELD_FIRST_CUT
                                ? kVPINBACaptureFirstCut
                                : kVPINBACaptureNoYield;
  return TALOS_RT_RUNTIME_YIELD_ALLOWED;
}

/// Whether a yielded coordinator waits for runtime work below its cut: it
/// does until new ingress, Active work that precedes the Inactive region
/// (IEEE 1800-2023 4.4.2.3, 4.5), needs it.
static bool coordinatorAwaitsRuntime(const talos_rt_context *context) {
  return context->nativeScheduleCoordinatorYielded &&
         !context->nativeScheduleClockIngressPending;
}

/// Whether the current time slot holds runtime work or bookkeeping that the
/// loop in runScheduler must perform: every queue, latch and pending flag it
/// consults before it selects an activation, region or barrier. A new source
/// of runtime work must be listed here too.
/// Inline at the interleaving and barrier checks so the fixed event region
/// and the caller's already-tested queues simplify the admission test.
__attribute__((always_inline)) static inline bool
otherRuntimeSlotWorkPending(const talos_rt_context *context,
                            bool beforeNBA = false) {
  const ReplaceableEventFeatureState *replaceable =
      talos_rt_replaceable_events(context);
  // A pre-NBA drain only runs earlier regions. The generic queue can also
  // carry Active net updates, so use its maintained lower bound. Keep
  // power transactions and callback-capable calendars on full arbitration.
  bool quietVPI = beforeNBA && vpiQuietBeforeNBA(context);
  bool leaveNBA = quietVPI && !context->powerNBAs && !context->exactEvents &&
                  !context->clockOccurrences;
  return context->destroyPending || context->schedulerStatus != TALOS_RT_OK ||
         context->schedulerPreponedTime != context->schedulerTime ||
         context->schedulerRunningFinals ||
         context->schedulerDrainingReactive ||
         context->schedulerFinishRequested.load(std::memory_order_relaxed) ||
         (!quietVPI &&
          (context->vpiTimeCallbackActive || context->nextVPITimeCallback ||
           context->nextVPISyncCallback)) ||
         context->nativeScheduleForcedSlot != UINT32_MAX ||
         context->nativeScheduleProcessFilterActive ||
         context->nativeScheduleControlOnly ||
         context->nativeScheduleStopAtCleanBoundary ||
         !pollIndicesComplete(context) ||
         !context->designPollCandidates.empty() ||
         (context->designReadyCohort && context->designReadyCohort->valid) ||
         (!context->scheduledNBAs.empty() &&
          (!leaveNBA || context->scheduledNBARegionLowerBound == UINT32_MAX ||
           context->scheduledNBARegionLowerBound < TALOS_RT_REGION_NBA)) ||
         !context->scheduledDesignNBAs.empty() ||
         !context->scheduledDesignEvents.empty() ||
         !context->scheduledManagedNBAs.empty() ||
         !context->scheduledInertialPathNBAs.empty() ||
         !context->scheduledPassSwitchEvents.empty() ||
         (replaceable && !replaceable->calendar.empty()) ||
         (!leaveNBA && context->staticNBAAccumulatorsPending) ||
         context->staticNBASlowRootsPresent ||
         context->nativeScheduleExternalWritePending ||
         context->nativeScheduleCoordinatorYielded ||
         !context->nativeScheduleTransientDirtyRoots.empty() ||
         !context->nativeSchedulePersistentDirtyRoots.empty() ||
         talos_rt_covergroup_strobe_work_unlocked(context) ||
         talos_rt_generated_deferred_reports_pending(context);
}

// The same few processes wake and re-arm repeatedly at an Active cut. Keep
// only indices across activations; a token check resolves collisions, stale
// slots after compaction, and newly admitted processes through the token map.
static size_t rankedProcessIndex(talos_rt_context *context, uint64_t token) {
  auto &hints = context->nativeRankIndexHints;
  size_t &index = hints[token % hints.size()];
  const auto &processes = context->scheduledProcesses;
  if (index < processes.size() && processes[index].token == token)
    return index;
  auto found = context->scheduledProcessIndices.find(token);
  if (found == context->scheduledProcessIndices.end() ||
      found->second >= processes.size() ||
      processes[found->second].token != token)
    return SIZE_MAX;
  index = found->second;
  return index;
}

static bool signalWaitAfterCut(const ScheduledProcess &process, uint32_t cut) {
  return process.instance && process.started && !process.urgent &&
         process.queuedRegion >= cut &&
         (process.suspendKind == TALOS_RT_SUSPEND_EDGE ||
          process.suspendKind == TALOS_RT_SUSPEND_CHANGE);
}

// A signal wake at or beyond the coordinator's cut stays latched until
// its region runs. The cut is at NBA or Observed, so the cached proof
// below (only Observed waits) suffices for both. Urgent starts and waits
// with side effects still need ordinary selection (4.4.2, 4.5).
static bool nativeSignalWaitsAfterCut(talos_rt_context *context, uint32_t cut) {
  const auto &candidates = context->nativePollCandidates;
  // For small cohorts the live wait is cheaper to check than maintaining
  // an epoch-stamped snapshot. Large Observed cohorts retain the batch proof.
  if (candidates.size() <= context->nativeRankIndexHints.size()) {
    for (uint64_t token : candidates) {
      size_t index = rankedProcessIndex(context, token);
      if (index == SIZE_MAX ||
          !signalWaitAfterCut(context->scheduledProcesses[index], cut))
        return false;
    }
    return true;
  }
  auto &previous = context->observedWaitsAtNBACut;
  bool quiescent = !context->activeNativeProcess &&
                   !context->designTaskExecuting &&
                   !context->activeLogicalProcessToken;
  if (quiescent &&
      previous.generation == context->schedulerSelectionGeneration &&
      previous.time == context->schedulerTime &&
      previous.progress == context->schedulerSlotProgress &&
      previous.epoch == context->schedulerEpoch &&
      previous.sequence == context->nextSchedulerSequence &&
      previous.tokens.size() == candidates.size() &&
      std::equal(candidates.begin(), candidates.end(), previous.tokens.begin()))
    return true;
  previous.generation = 0;
  auto &processes = context->scheduledProcesses;
  bool observedOnly = quiescent;
  for (uint64_t token : candidates) {
    auto found = context->scheduledProcessIndices.find(token);
    if (found == context->scheduledProcessIndices.end() ||
        found->second >= processes.size() ||
        processes[found->second].token != token)
      return false;
    const auto &process = processes[found->second];
    if (!signalWaitAfterCut(process, cut))
      return false;
    observedOnly &= process.homeRegion == TALOS_RT_REGION_OBSERVED &&
                    process.queuedRegion == TALOS_RT_REGION_OBSERVED &&
                    !process.postObserved() && !process.prioritySignal &&
                    !process.phase;
  }
  if (observedOnly) {
    TALOS_RT_TRY {
      previous.tokens.assign(candidates.begin(), candidates.end());
    }
    TALOS_RT_CATCH_ALL { return true; }
    previous.time = context->schedulerTime;
    previous.progress = context->schedulerSlotProgress;
    previous.epoch = context->schedulerEpoch;
    previous.sequence = context->nextSchedulerSequence;
    previous.generation = context->schedulerSelectionGeneration;
  }
  return true;
}

// IEEE 1800-2023 4.5: execute_region runs a region only while it holds
// events. Generated code enters the shared loop at fixed points of every time
// slot: to drain it, before its NBA barrier and to complete that barrier. In
// steady state the runtime regions are usually all empty there, so return
// what the loop returns in that state without building its selection caches.
// An indexed runtime calendar keeps every runnable actor in the poll
// candidate set (see the index rebuild below), so an empty set proves that no
// process can be selected. Lazy erasure of stale unstarted actor entries is
// left to the next full pass. A monitor that is due counts as no work here
// (monitorHoldsSlot).
__attribute__((always_inline)) inline std::optional<talos_rt_status>
idleCurrentSlotResult(talos_rt_context *context,
                      const SchedulerRunOptions &options) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  bool complete = options.completeNBABarrier != UINT32_MAX;
  if (!options.nativePlan || !options.currentSlotOnly ||
      (complete && options.stopBeforeNBA) ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      context->nativeStaticEvalIslandCertified)
    return std::nullopt;
  ContextMutexLock lock(context);
  if ((!complete && !context->nativePollCandidates.empty() &&
       (!options.stopBeforeNBA ||
        !nativeSignalWaitsAfterCut(context, TALOS_RT_REGION_NBA))) ||
      otherRuntimeSlotWorkPending(
          context, options.stopBeforeNBA && !options.stopBeforeUnscopedActors))
    return std::nullopt;
  if (context->schedulerCompactionPending && !context->activeNativeProcess &&
      !context->designTaskExecuting) {
    size_t processes = context->scheduledProcesses.size();
    size_t threshold =
        std::max<size_t>(1, processes / 4 + (processes % 4 != 0));
    size_t dead = context->schedulerDeadProcessCount;
    if (context->schedulerDeadDesignTaskCount != 0 ||
        (dead != 0 && (dead == processes || dead >= threshold)))
      return std::nullopt;
    context->schedulerCompactionPending = false;
  }
  // Pending generated ingress makes a drain call the coordinator, and a due
  // generated NBA makes it commit the barrier.
  if (!complete && !options.stopBeforeNBA &&
      (context->nativeScheduleClockIngressPending ||
       nextDueNativeNBABarrierRegionUnlocked(context, true) != UINT32_MAX))
    return std::nullopt;
  if (complete && context->schedulerSlotProgress == UINT64_MAX)
    return std::nullopt;
  if (plan->state_bit_count != 0 &&
      !importNativeStatePlanesUnlocked(context, plan->state_value,
                                       plan->state_unknown,
                                       plan->state_bit_count))
    return std::nullopt;
  // Entering the full loop invalidates an enclosing publication batch.
  if (context->nativeReadyPublicationBatch)
    context->nativeReadyPublicationBatch->valid = false;
  if (context->signalDiagnosticsEnabled)
    ++context->signalDiagnostics.schedulerIterations;
  if (complete) {
    // The generated prefix completed the NBA barrier. As in
    // admitSchedulerRegionUnlocked, its wakes begin a new Active iteration
    // even when no queued update remains (4.4.2.2-4).
    if (context->schedulerCohortEnabled) [[unlikely]] {
      auto status = nextSchedulerCohortUnlocked(context, TALOS_RT_REGION_ACTIVE);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (options.generatedNBAChanged && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    ++context->schedulerSlotProgress;
    return TALOS_RT_OK;
  }
  // Before the barrier, the loop stops at the NBA cut once Active and
  // Inactive are empty, with any ingress or generated NBA still pending.
  if (options.stopBeforeNBA)
    return TALOS_RT_OK;
  refreshNativeStaticSpecializationFastUnlocked(context);
  return midSimulationStatusUnlocked(context);
}

// Whether the slot that a run with `options` ends still has to display a
// monitor (IEEE 1800-2023 4.4.2.9, 21.2.3).
__attribute__((always_inline)) inline bool
monitorHoldsSlot(talos_rt_context *context,
                 const SchedulerRunOptions &options) {
  if (context->postponedSlotHooks & kMonitorSlotHook) [[unlikely]]
    return options.completeNBABarrier == UINT32_MAX && !options.stopBeforeNBA &&
           talos_rt_monitor_due_unlocked(context);
  return false;
}
} // namespace

// A shared periodic plan has one generated ingress set. Its compiler
// certificate bounds both summaries to one word and excludes deferred owners
// and the ordered queue. A runtime row that owns a wait needs no subscription
// (IEEE 1800-2023 9.4.2), so it vetoes the grant independently.
static bool periodicQuiet(talos_rt_context *context) {
  // Plain tests come before those that search a set or a calendar.
  //
  // Queued updates, and waits: direct and computed signal waits, events,
  // semaphores and mailboxes of both tiers. Direct waits can leave the poll
  // sets (9.4.2-3).
  if (!context || context->liveSignalSubscriptions ||
      !context->scheduledNBAs.empty() ||
      !context->scheduledDesignEvents.empty() ||
      !context->nativePollCandidates.empty() ||
      !context->mailboxWaiters.empty() ||
      !context->managedWatchWaiters.empty() ||
      !context->suspendedObservedWaiters.empty() ||
      !context->pendingNativeComputedWaiters.empty() ||
      !context->pendingDesignComputedWaiters.empty() ||
      !context->nativePeriodicOwnedFanoutIndices.empty() ||
      context->activeComputedObserverWaiterCount || context->observerDepth ||
      context->observerForcesCanonicalPlane || context->clockOccurrences ||
      context->exactEvents || context->noChangeChecks)
    return 0;

  // Observers of the slot, such as a dump file (21.7.1), and overrides. The
  // end of a quiet slot looks at the monitors itself
  // (talos_rt_v1_periodic_quiet_end). One that subscribes counts as a computed
  // waiter above.
  if (context->wakeupCheck || context->vpiState || context->vpiNBACapture ||
      context->preponedSlotHooks ||
      (context->postponedSlotHooks & ~kMonitorSlotHook) ||
      context->postponedObserversPending ||
      !context->signalValueSnapshots.empty() || context->coverage ||
      context->saif || context->vcdState || context->evcdState ||
      context->overridesActive())
    return 0;

  // The deadline includes runtime frames, including bytecode tasks. A
  // nonempty update calendar stays shared even for a future update (4.5,
  // 4.9.4). Only immediate generated captures can appear inside the step.
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) ||
      activeNativeAOTContext != context || lockedNativeAOTContext != context ||
      context->nativePeriodicRuntimeDeadline <= context->schedulerTime ||
      context->schedulerDrainingNBAQueues || context->powerNBAs ||
      context->nbaOrderUsed ||
      (plan->nba_ordered_count && *plan->nba_ordered_count) ||
      (plan->nba_root_count &&
       (!plan->nba_dirty_roots || plan->nba_dirty_summary_word_count != 1 ||
        !plan->nba_dirty_summary || *plan->nba_dirty_summary)))
    return 0;

  // Work of the runtime that is under way or due.
  if (context->nativeScheduleDeoptimized || context->nativeScheduleSingleStep ||
      context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed) ||
      context->nativeScheduleCheckpointCallback ||
      context->nativeScheduleClockIngressPending ||
      !context->nativeScheduleStartedPending.empty() ||
      !context->unstartedActiveActors.empty() ||
      context->nativeScheduleActiveSets.size() > 1 ||
      context->prioritySignalPending || context->nativeReadyPublicationBatch ||
      context->publicationBatch.staticID || context->schedulerCohortEnabled ||
      context->activeLogicalProcessToken || context->activeNativeProcess ||
      context->designTaskExecuting ||
      otherRuntimeSlotWorkPending(context) ||
      talos_rt_owner_revocation_any_transferred(context) ||
      context->nativeScheduleReadyNodes.findFirst() != UINT32_MAX ||
      generatedActivePending(context) ||
      (plan->nba_root_count && !talos_rt_v1_static_nba_barrier_guard(
                                   context, plan, TALOS_RT_REGION_NBA)))
    return 0;

  return context->stateValue.shared() && context->stateUnknown.shared() &&
         reinterpret_cast<uint8_t *>(context->stateValue.data()) ==
             plan->state_value &&
         reinterpret_cast<uint8_t *>(context->stateUnknown.data()) ==
             plan->state_unknown &&
         nativePeriodicAOTEnvironmentClean(context);
}

extern "C" uint32_t talos_rt_v1_periodic_quiet(talos_rt_context *context) {
  // A refusal is always correct. Many have a reason that lasts, such as a
  // waiter or a dump file. After eight in a row the loop asks again only
  // after 1, 2, 4 and then 8 further edges. That bounds the cost whatever
  // the reason is, and finds the end of a short one soon.
  constexpr uint32_t patience = 8, longest = 3;
  if (!context)
    return 0;
  if (context->quietEdgesToSkip) {
    --context->quietEdgesToSkip;
    return 0;
  }
  if (periodicQuiet(context)) {
    context->quietRefusals = 0;
    return 1;
  }
  if (context->quietRefusals < patience + longest)
    ++context->quietRefusals;
  if (context->quietRefusals >= patience)
    context->quietEdgesToSkip = 1u << (context->quietRefusals - patience);
  return 0;
}

// Check the buckets independently of the live count. Ask the real slot
// drain's empty-slot path, which checks every calendar and the NBA barrier
// (4.5). Falling through to arbitration would mean a missed event.
static bool checkQuietEdge(talos_rt_context *context) {
  verifyNativeUnknownSummaryUnlocked(context);
  for (const auto &bucket : context->signalSubscriptionBuckets)
    for (const auto &entry : bucket.second)
      if (entry.subscription && !entry.subscription->parked)
        return false;
  const auto *plan = context->nativeSchedulePlan;
  for (uint32_t i = 0; i < plan->nba_dirty_word_count; ++i)
    if (plan->nba_dirty_roots[i])
      return false;
  if (!periodicQuiet(context) ||
      (!context->scheduledProcessDelayHeap.empty() &&
       context->scheduledProcessDelayHeap.front().first <=
           context->schedulerTime))
    return false;
  SchedulerRunOptions options;
  options.nativePlan = true;
  options.currentSlotOnly = true;
  return idleCurrentSlotResult(context, options) == TALOS_RT_OK &&
         !monitorHoldsSlot(context, options);
}

extern "C" uint32_t talos_rt_v1_periodic_quiet_end(talos_rt_context *context) {
  // No slot hooks, cohort, due delays or ordered updates (4.5). A batch
  // can notify the outer trampoline even though this dispatcher has already
  // consumed the corresponding ingress. Keep the notification on interruption.
  if (context->nativePeriodicTerminationRequested ||
      context->nativeScheduleDeoptRequested.load(std::memory_order_relaxed) ||
      context->schedulerStatus != TALOS_RT_OK)
    return 0;
  if (context->nativeScheduleClockIngressPending &&
      !generatedActivePending(context))
    context->nativeScheduleClockIngressPending = false;
  context->schedulerPreponedTime = context->schedulerTime;
  context->schedulerSlotProgress = 0;
  context->schedulerSlotWatch = context->schedulerSlotWatchStart;
  if (context->checkQuietEdges && !checkQuietEdge(context)) {
    std::fprintf(stderr, "talos: runtime work after quiet edge at %llu\n",
                 static_cast<unsigned long long>(context->schedulerTime));
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return 0;
  }
  if (context->nativeScheduleClockIngressPending ||
      talos_rt_v1_periodic_handoff_pending(context) ||
      ((context->postponedSlotHooks & kMonitorSlotHook) &&
       talos_rt_monitor_due_unlocked(context)))
    return 0;
  if (context->signalDiagnosticsEnabled)
    ++context->periodicQuietEdges;
  return 1;
}

// Test the captured value at its actual position in the NBA queue. Earlier
// updates, including a pulse that returns to this value, have already run
// (1800-2023 4.6(b), 9.4.2, 10.4.2). Detached mirrors, driver resolution,
// and power/inertial transactions still use the full commit.
static bool sharesPackedNBAImage(const talos_rt_context *context,
                                 const ScheduledNBA &update) {
  const auto *plan = context->nativeSchedulePlan;
  // A two-state destination in a mixed design captures a known scalar
  // without an unknown-plane argument. Commit still compares and updates
  // both canonical planes, including any previously unknown bits.
  if (!plan || update.driver || update.realWidth || update.managedValue ||
      update.commitGuard != NBACommitGuard::None ||
      update.inertialNetBit != UINT64_MAX ||
      update.clockingOutput != UINT64_MAX || !context->stateValue.shared() ||
      context->vpiObservationDemand || context->saif || context->coverage ||
      plan->state_bit_count != update.planeBitCount ||
      context->nativeStateBitCount != update.planeBitCount ||
      plan->state_value != update.valuePlane ||
      (plan->state_unknown != update.unknownPlane &&
       (!update.inlinePacked || update.unknownPlane || update.inlineUnknown)) ||
      context->nativeStateValue != update.valuePlane ||
      context->nativeStateUnknown != plan->state_unknown ||
      reinterpret_cast<const uint8_t *>(context->stateValue.data()) !=
          update.valuePlane ||
      reinterpret_cast<const uint8_t *>(context->stateUnknown.data()) !=
          plan->state_unknown)
    return false;
  return true;
}

/// The generated plane's X/Z bits [bit, bit + width) before an NBA commit
/// writes them, for the knownness publication in
/// storeNativeScheduleStateUnlocked. While the runtime keeps canonical planes
/// of its own (for example during a VPI observation lease), the update's own
/// unknown plane can be the generated one, and the commit writes it before
/// that call. Read afterwards, the old bits equal the new ones, no change is
/// published, and a reader keeps a two-state proof although its input became
/// X/Z (IEEE 1800-2023 6.3.1, 21.2.1.3). Empty when the commit does not write
/// the generated plane before the call, which then reads the plane itself.
static std::optional<uint64_t>
generatedOldUnknown(const talos_rt_context *context,
                    const uint8_t *previousPlane, uint64_t previousBits,
                    const uint8_t *updateUnknown, uint64_t bit,
                    uint64_t width) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan || !plan->state_unknown)
    return std::nullopt;
  if (plan->state_unknown == previousPlane)
    return previousBits;
  if (plan->state_unknown == updateUnknown ||
      plan->state_unknown ==
          reinterpret_cast<const uint8_t *>(context->stateUnknown.data()))
    return loadPackedBytes(plan->state_unknown, bit, width);
  return std::nullopt;
}

[[gnu::noinline]] static void publishRealChange(talos_rt_context *context,
                                                const ScheduledNBA &update,
                                                bool signOnly = false) {
  if (signOnly) {
    (void)talos_rt_publish_real_sign_change_unlocked(context, update.bitOffset,
                                                     update.bitWidth);
    return;
  }
  if (!talos_rt_publish_signal_occurrence_unlocked(
          context, update.bitOffset, update.bitWidth, TALOS_RT_SIGNAL_CHANGE))
    return;
  talos_rt_invalidate_signal_snapshots_unlocked(context, update.bitOffset,
                                                update.bitWidth);
  if (!talos_rt_notify_observer_signal_unlocked(context, update.bitOffset,
                                                update.bitWidth))
    return;
  if (++context->schedulerEpoch == 0)
    context->schedulerEpoch = 1;
}

// Capture the delivered contribution before the ordinary commit masks
// forced bits. A later release can then recover even a fully hidden update.
static void retainContinuousValue(talos_rt_context *context,
                                  ScheduledNBA &leaf) {
  if (leaf.driver)
    return;
  for (uint64_t bit = 0; bit < leaf.bitWidth; bit += 64) {
    uint64_t width = std::min<uint64_t>(64, leaf.bitWidth - bit);
    uint64_t at = leaf.packedPlaneBit + bit;
    storePackedBits(context->continuousValue, at, width,
                    leaf.inlinePacked
                        ? leaf.inlineValue
                        : loadPackedBytes(leaf.value.data(), bit, width));
    storePackedBits(context->continuousUnknown, at, width,
                    leaf.inlinePacked
                        ? leaf.inlineUnknown
                        : loadPackedBytes(leaf.unknown.data(), bit, width));
  }
}

// Delay observer evaluation until every leaf of this assignment is stored.
template <typename Apply>
static void commitContinuous(talos_rt_context *context,
                             InertialCalendar::iterator event, bool &changed,
                             Apply apply) {
  auto &assignment =
      context->continuousAssignments.at(event->second.inertialSite);
  assignment.event.reset();
  auto additional = std::move(assignment.additional);
  auto node = context->scheduledInertialPathNBAs.extract(event);
  auto &first = node.mapped();
  NativeNBAUpdateScope updateScope(*context);
  if (additional.empty()) {
    retainContinuousValue(context, first);
    apply(first);
    return;
  }
  SAIFExecutionScope activity(context, first.saifCause);
  std::vector<talos::designbytecode::DriverRange> drivers;
  std::vector<std::pair<ScheduledNBA *, bool>> reals;
  struct Change {
    ScheduledNBA *part;
    PackedSignalTransitionBuffer edges;
  };
  std::map<uint32_t, std::vector<Change>> groups;
  auto store = [&](ScheduledNBA &leaf) {
    if (context->schedulerStatus != TALOS_RT_OK)
      return;
    retainContinuousValue(context, leaf);
    apply(leaf, nullptr,
          [&](PackedSignalTransitionBuffer &edges, bool realSignOnly) {
            if (leaf.driver && !leaf.deferDriverResolution) {
              drivers.push_back(
                  {leaf.packedPlaneBit, leaf.packedPlaneBit + leaf.bitWidth});
            } else if (leaf.realWidth) {
              reals.emplace_back(&leaf, realSignOnly);
            } else {
              uint32_t id;
              int64_t offset;
              if (!decodeNativeStatic(leaf.bitOffset, id, offset)) {
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                return;
              }
              groups[id].push_back({&leaf, std::move(edges)});
            }
          });
  };
  store(first);
  for (auto &leaf : additional)
    store(leaf);
  if (context->schedulerStatus != TALOS_RT_OK)
    return;
  talos::designbytecode::SnapshotCollection snapshots(context);
  if (context->schedulerStatus != TALOS_RT_OK)
    return;
  if (!drivers.empty()) {
    bool resolved = false;
    if (!talos::designbytecode::resolveDrivenNets(
            context->designBytecodeImage, context, drivers.data(),
            drivers.size(), resolved, /*useNativeState=*/true)) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return;
    }
    changed |= resolved;
  }
  for (auto [leaf, signOnly] : reals) {
    publishRealChange(context, *leaf, signOnly);
    if (context->schedulerStatus != TALOS_RT_OK)
      return;
  }
  // Include holes in the published image, without writing through them.
  for (auto &[id, parts] : groups) {
    auto *base = parts.front().part;
    uint64_t end = 0;
    for (auto &[part, edges] : parts) {
      if (part->packedPlaneBit < base->packedPlaneBit)
        base = part;
      end = std::max(end, part->packedPlaneBit + part->bitWidth);
    }
    uint64_t start = base->packedPlaneBit, width = end - start;
    PackedSignalTransitionBuffer batch(width);
    for (auto &[part, edges] : parts) {
      uint64_t low = part->packedPlaneBit - start;
      for (uint64_t bit = 0; bit < part->bitWidth; bit += 64) {
        auto n = std::min<uint64_t>(64, part->bitWidth - bit);
        auto append = [&](uint8_t *to, const uint8_t *from) {
          storePackedBytes(to, low + bit, n, loadPackedBytes(from, bit, n));
        };
        append(batch.changed(), edges.changed());
        append(batch.posedge(), edges.posedge());
        append(batch.negedge(), edges.negedge());
        append(batch.bitsChanged(), edges.bitsChanged());
      }
    }
    std::vector<uint8_t> value((width + 7) / 8), unknown(value.size());
    for (uint64_t bit = 0; bit < width; bit += 64) {
      auto n = std::min<uint64_t>(64, width - bit);
      storePackedBytes(value.data(), bit, n,
                       loadPackedBits(context->stateValue, start + bit, n));
      storePackedBytes(unknown.data(), bit, n,
                       loadPackedBits(context->stateUnknown, start + bit, n));
    }
    if (!publishCommittedSignalTransitionUnlocked(
            context, base->bitOffset, width, batch.changed(), batch.posedge(),
            batch.negedge(), nullptr, nullptr, value.data(), unknown.data(),
            batch.bitsChanged()))
      return;
  }
  if (!snapshots.capture() && context->schedulerStatus == TALOS_RT_OK)
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
}

static bool commitPackedScalarNBA(talos_rt_context *context,
                                  const ScheduledNBA &update, bool &changed,
                                  bool *held) {
  if (update.packedPlaneBit == UINT64_MAX || !update.inlinePacked ||
      context->overridesActive() || context->powerNBAs ||
      context->clockOccurrences || context->exactEvents)
    return false;
  // Without a plan there are no generated fanout rows. Test subscriptions
  // at this record's FIFO position: a reader can arm another wait after
  // capture (IEEE 1800-2023 4.3, 4.6, 10.4.2). With no consumer, only the
  // state images and the barrier's change flag need the update.
  if (!context->nativeSchedulePlan) {
    if (update.continuousUpdate || !context->execution ||
        context->execution->state_bit_count != update.planeBitCount ||
        context->stateValue.size() < (update.planeBitCount + 63) / 64 ||
        context->stateUnknown.size() < (update.planeBitCount + 63) / 64 ||
        context->signalDiagnosticsEnabled || context->vpiState ||
        !talos_rt_transition_unconsumed_unlocked(context, update.bitOffset))
      return false;
    uint64_t bit = update.packedPlaneBit, width = update.bitWidth;
    uint64_t value = update.inlineValue, unknown = update.inlineUnknown;
    uint64_t oldValue = loadPackedBits(context->stateValue, bit, width);
    if (update.realWidth)
      changed |= !equalInertialBits(oldValue, value, update.realWidth);
    else
      changed |= oldValue != value ||
                 loadPackedBits(context->stateUnknown, bit, width) != unknown;
    storePackedBits(context->stateValue, bit, width, value);
    storePackedBits(context->stateUnknown, bit, width, unknown);
    if (update.valuePlane && update.valuePlane != context->nativeStateValue)
      storePackedBytes(update.valuePlane, bit, width, value);
    if (update.unknownPlane &&
        update.unknownPlane != context->nativeStateUnknown)
      storePackedBytes(update.unknownPlane, bit, width, unknown);
    if (!storeNativeScheduleStateUnlocked(context, bit, width, value, unknown))
      context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
    return true;
  }
  if (update.realWidth != 0 || update.realSpanCount != 0 ||
      !sharesPackedNBAImage(context, update))
    return false;
  // This is one ordinary FIFO record. Compare against CURRENT at its own
  // position in the queue, then deliver its edge before applying any later
  // record (1800-2023 4.6(b), 9.4.2, 10.4.2).
  uint64_t bit = update.packedPlaneBit, width = update.bitWidth;
  uint64_t oldValue = loadPackedBits(context->stateValue, bit, width);
  uint64_t oldUnknown = loadPackedBits(context->stateUnknown, bit, width);
  uint64_t value = update.inlineValue, unknown = update.inlineUnknown;
  uint64_t difference = (oldValue ^ value) | (oldUnknown ^ unknown);
  if (!difference) {
    if (held)
      *held = true;
    return true;
  }
  changed = true;
  storePackedBits(context->stateValue, bit, width, value);
  storePackedBits(context->stateUnknown, bit, width, unknown);
  if (unknown != oldUnknown) {
    publishNativeKnownnessChangeUnlocked(context->nativeSchedulePlan, bit,
                                         width, oldUnknown, unknown);
    markNativeUnknownBitsUnlocked(context, bit, width, unknown);
  }
  uint64_t mask = packedWidthMask(width);
  uint64_t oldZero = ~oldUnknown & ~oldValue & mask;
  uint64_t oldOne = ~oldUnknown & oldValue & mask;
  uint64_t newZero = ~unknown & ~value & mask;
  uint64_t newOne = ~unknown & value & mask;
  uint64_t posedge = (oldZero & ~newZero) | (oldUnknown & newOne);
  uint64_t negedge = (oldOne & ~newOne) | (oldUnknown & newZero);
  if (publishScalarNBAChangeUnlocked(context, update.bitOffset, width,
                                     difference, posedge, negedge))
    return true;
  auto bytes = [](const uint64_t &word) {
    return reinterpret_cast<const uint8_t *>(&word);
  };
  (void)publishCommittedSignalTransitionUnlocked(
      context, update.bitOffset, width, bytes(difference), bytes(posedge),
      bytes(negedge), bytes(oldValue), bytes(oldUnknown), bytes(value),
      bytes(unknown));
  return true;
}

// The first event was checked against CURRENT at its FIFO position and
// published nothing. No callback or actor executes between consecutive
// identical ordinary events in this drain (1800-2023 4.5, 4.6(b), 9.4.2).
// Keep the complete queue and all earlier pulses. A different capture,
// including X versus Z, is replayed by the ordinary commit path.
static size_t lastIdenticalHeldNBA(const std::vector<ScheduledNBA> &queue,
                                   size_t index) {
  const auto &first = queue[index];
  if (first.realWidth != 0 || first.realSpanCount != 0)
    return index;
  uint64_t sequence = first.sequence;
  while (index + 1 < queue.size()) {
    const auto &next = queue[index + 1];
    if (next.bitOffset != first.bitOffset || next.bitWidth != first.bitWidth ||
        next.realWidth != 0 || next.realSpanCount != 0 ||
        next.inlineValue != first.inlineValue ||
        next.inlineUnknown != first.inlineUnknown ||
        next.packedPlaneBit != first.packedPlaneBit || !next.inlinePacked ||
        next.cancelled || next.retainedAutomaticID ||
        next.execRegion != first.execRegion || next.dueTime != first.dueTime ||
        next.sequence != sequence + 1 || next.valuePlane != first.valuePlane ||
        next.unknownPlane != first.unknownPlane ||
        next.planeBitCount != first.planeBitCount)
      break;
    ++sequence;
    ++index;
  }
  return index;
}

static bool unchangedSharedPackedNBA(const talos_rt_context *context,
                                     const ScheduledNBA &update, uint64_t bit) {
  if (update.inlinePacked)
    return loadPackedBits(context->stateValue, bit, update.bitWidth) ==
               update.inlineValue &&
           loadPackedBits(context->stateUnknown, bit, update.bitWidth) ==
               update.inlineUnknown;
  if (bit % 8 == 0 && update.bitWidth % 8 == 0) {
    size_t bytes = update.bitWidth / 8;
    return std::memcmp(update.valuePlane + bit / 8, update.value.data(),
                       bytes) == 0 &&
           (!update.unknownPlane ||
            (!update.unknown.empty() &&
             std::memcmp(update.unknownPlane + bit / 8, update.unknown.data(),
                         bytes) == 0));
  }
  for (uint64_t source = 0; source < update.bitWidth; source += 64) {
    uint64_t width = std::min<uint64_t>(64, update.bitWidth - source);
    if (loadPackedBits(context->stateValue, bit + source, width) !=
            loadPackedBytes(update.value.data(), source, width) ||
        loadPackedBits(context->stateUnknown, bit + source, width) !=
            (update.unknown.empty()
                 ? 0
                 : loadPackedBytes(update.unknown.data(), source, width)))
      return false;
  }
  return true;
}

static uint64_t readUpdateRealBits(const ScheduledNBA &update,
                                   uint64_t bitOffset, uint32_t bitWidth) {
  return update.inlinePacked
             ? ((update.inlineValue >> bitOffset) & packedWidthMask(bitWidth))
             : loadPackedBytes(update.value.data(), bitOffset, bitWidth);
}

[[gnu::noinline]] static bool mayWakeUnchangedRealNBA(const ScheduledNBA &update) {
  if (update.realWidth != 0 &&
      realBitsAreNaN(readUpdateRealBits(update, 0, update.realWidth),
                     update.realWidth))
    return true;
  if (update.realSpanCount != 0)
    return realSpansHaveNaN(
        update.realSpans, update.realSpanCount,
        [&](uint64_t spanBit, uint32_t spanWidth) {
          return readUpdateRealBits(update, spanBit, spanWidth);
        });
  return false;
}

[[gnu::noinline]] static bool finishNativeRealSpanNBAUnlocked(
    talos_rt_context *context, const ScheduledNBA &update, bool canonicalPacked,
    bool powerSnapshot, PackedSignalTransitionBuffer &transitions,
    bool &changed, bool &publicationChanged, bool collectOnly) {
  std::vector<uint8_t> realStored;
  if (!canonicalPacked) {
    uint32_t automaticID = 0;
    uint32_t staticID = 0;
    int64_t baseOffset = 0;
    bool automatic =
        decodeNativeAutomatic(update.bitOffset, automaticID, baseOffset);
    const NativeAutomaticState *automaticState = nullptr;
    const NativeStaticState *staticState = nullptr;
    if (automatic) {
      auto found = context->nativeAutomaticStates.find(automaticID);
      if (found != context->nativeAutomaticStates.end())
        automaticState = &found->second;
    } else if (decodeNativeStatic(update.bitOffset, staticID, baseOffset)) {
      staticState = findNativeStaticState(context, staticID);
    } else {
      (void)decodeNativeGlobal(update.bitOffset, baseOffset);
    }
    bool canonical = !automatic && context->execution &&
                     context->execution->state_bit_count == update.planeBitCount;
    realStored.resize((update.bitWidth + 7) / 8, 0);
    for (uint64_t bit = 0; bit < update.bitWidth; ++bit) {
      int64_t coordinate = 0;
      if (!addHandleOffset(baseOffset, bit, coordinate) || coordinate < 0)
        continue;
      uint64_t localBit = static_cast<uint64_t>(coordinate);
      if (automatic) {
        if (!automaticState || localBit >= automaticState->bitWidth)
          continue;
      } else if (staticState) {
        if (localBit >= staticState->bitWidth)
          continue;
      } else if (localBit >= update.planeBitCount) {
        continue;
      }
      uint64_t planeBit =
          staticState ? staticState->bitOffset + localBit : localBit;
      uint64_t canonicalMask = uint64_t{1} << (planeBit % 64);
      bool forced = planeBit / 64 < context->forceMask.size() &&
                    (context->forceMask[planeBit / 64] & canonicalMask) != 0;
      bool assigned =
          planeBit / 64 < context->assignMask.size() &&
          (context->assignMask[planeBit / 64] & canonicalMask) != 0;
      if (canonical && (forced || assigned))
        continue;
      setByteBit(realStored.data(), bit, true);
    }
  }
  const uint8_t *stored = realStored.empty() ? nullptr : realStored.data();
  auto readNew = [&](uint64_t b, uint32_t w) {
    return readUpdateRealBits(update, b, w);
  };
  RealSpanAdjustment realAdj = reconcileRealTransitionSpans(
      update.realSpans, update.realSpanCount, readNew, stored,
      transitions.changed(), transitions.posedge(), transitions.negedge());
  if (realAdj.clearedSignZero)
    publicationChanged =
        anyPackedBits(transitions.changed(), 0, update.bitWidth);
  else
    publicationChanged |= realAdj.addedNaN;
  if (!update.driver)
    changed |= publicationChanged || realAdj.hasExtras();
  if (collectOnly)
    return true;
  if (update.driver && !update.publishDriverTransition)
    return true;
  if (update.inertialNetBit != UINT64_MAX || powerSnapshot)
    return !publicationChanged;
  if (publicationChanged) {
    uint64_t sequence = 0;
    const uint8_t *publishedValue =
        update.inlinePacked
            ? reinterpret_cast<const uint8_t *>(&update.inlineValue)
            : update.value.data();
    const uint8_t *publishedUnknown =
        update.inlinePacked
            ? reinterpret_cast<const uint8_t *>(&update.inlineUnknown)
        : update.unknown.empty() ? nullptr
                                 : update.unknown.data();
    if (!talos_rt_publish_signal_transition_batch_unlocked(
            context, update.bitOffset, update.bitWidth, transitions.changed(),
            transitions.posedge(), transitions.negedge(), 0, &sequence, nullptr,
            nullptr, publishedValue, publishedUnknown))
      return false;
    talos_rt_invalidate_signal_snapshots_unlocked(context, update.bitOffset,
                                                  update.bitWidth);
    if (talos_rt_keeps_signal_snapshots(context)) {
      for (uint64_t bit = 0; bit != update.bitWidth; ++bit) {
        if (!byteBit(transitions.changed(), bit) ||
            bit > static_cast<uint64_t>(INT64_MAX))
          continue;
        uint64_t eventHandle =
            nativeHandleOffset(update.bitOffset, static_cast<int64_t>(bit));
        if (eventHandle == UINT64_MAX)
          continue;
        bool finalValue =
            update.inlinePacked
                ? ((update.inlineValue >> bit) & uint64_t{1}) != 0
                : byteBit(update.value.data(), bit);
        bool finalUnknown =
            update.inlinePacked
                ? ((update.inlineUnknown >> bit) & uint64_t{1}) != 0
                : !update.unknown.empty() &&
                      byteBit(update.unknown.data(), bit);
        context->signalValueSnapshots[eventHandle] = {sequence, finalValue,
                                                      finalUnknown};
      }
    }
  }
  if (publicationChanged || realAdj.hasExtras()) {
    if (realAdj.hasExtras()) {
      if (!update.driver)
        changed = true;
      if (!publishRealSpanExtrasUnlocked(context, update.bitOffset,
                                         update.realSpans, update.realSpanCount,
                                         readNew, stored, transitions.changed(),
                                         realAdj))
        return false;
      if (!publicationChanged) {
        talos_rt_invalidate_signal_snapshots_unlocked(context, update.bitOffset,
                                                      update.bitWidth);
        if (++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
      }
    }
    if (!talos_rt_notify_observer_signal_unlocked(context, update.bitOffset,
                                                  update.bitWidth))
      return false;
  }
  return true;
}

[[gnu::noinline]] static bool finishDesignRealSpanNBAUnlocked(
    talos_rt_context *context, const ScheduledDesignNBA &update,
    uint64_t available, uint64_t publicationBegin, uint64_t publicationEnd,
    PackedSignalTransitionBuffer &transitions, bool &changed) {
  std::vector<uint8_t> designStoredMask((update.bitWidth + 7) / 8, 0);
  for (uint64_t bit = 0; bit != update.bitWidth; ++bit) {
    if (bit > uint64_t{INT64_MAX} ||
        update.start > INT64_MAX - static_cast<int64_t>(bit))
      continue;
    int64_t coordinate = update.start + static_cast<int64_t>(bit);
    if (coordinate < update.begin || coordinate >= update.end || coordinate < 0)
      continue;
    uint64_t destination = static_cast<uint64_t>(coordinate);
    if (destination >= available)
      continue;
    uint64_t mask = uint64_t{1} << (destination % 64);
    bool forced = destination / 64 < context->forceMask.size() &&
                  (context->forceMask[destination / 64] & mask) != 0;
    bool assigned = destination / 64 < context->assignMask.size() &&
                    (context->assignMask[destination / 64] & mask) != 0;
    if (forced || assigned)
      continue;
    setByteBit(designStoredMask.data(), bit, true);
  }
  auto planeBit = [](const auto &plane, uint64_t bit) {
    return bit / 64 < plane.size() &&
           ((plane[bit / 64] >> (bit % 64)) & 1) != 0;
  };
  auto readDesignNewBits = [&](uint64_t b, uint32_t w) {
    uint64_t bits = 0;
    for (uint32_t k = 0; k < w; ++k)
      if (planeBit(update.value, b + k))
        bits |= uint64_t{1} << k;
    return bits;
  };
  RealSpanAdjustment designAdj = reconcileRealTransitionSpans(
      update.realSpans, update.realSpanCount, readDesignNewBits,
      designStoredMask.data(), transitions.changed(), transitions.posedge(),
      transitions.negedge());
  bool publicationChanged =
      publicationBegin < publicationEnd &&
      anyPackedBits(transitions.changed(), 0, update.bitWidth);
  changed |= publicationChanged || designAdj.hasExtras();
  if (publicationChanged) {
    uint64_t publicationWidth = publicationEnd - publicationBegin;
    uint64_t edgeBitOffset = static_cast<uint64_t>(
        static_cast<__int128>(publicationBegin) - update.start);
    uint64_t sequence = 0;
    if (!talos_rt_publish_signal_transition_batch_unlocked(
            context, publicationBegin, publicationWidth, transitions.changed(),
            transitions.posedge(), transitions.negedge(), edgeBitOffset,
            &sequence))
      return false;
    talos_rt_invalidate_signal_snapshots_unlocked(context, publicationBegin,
                                                  publicationWidth);
    if (talos_rt_keeps_signal_snapshots(context)) {
      for (uint64_t bit = 0; bit != publicationWidth; ++bit) {
        uint64_t sourceBit = edgeBitOffset + bit;
        if (!byteBit(transitions.changed(), sourceBit))
          continue;
        uint64_t destination = publicationBegin + bit;
        uint64_t mask = uint64_t{1} << (destination % 64);
        context->signalValueSnapshots[destination] = {
            sequence, (context->stateValue[destination / 64] & mask) != 0,
            (context->stateUnknown[destination / 64] & mask) != 0};
      }
    }
  }
  if ((publicationChanged || designAdj.hasExtras()) &&
      publicationBegin < publicationEnd) {
    uint64_t publicationWidth = publicationEnd - publicationBegin;
    if (!publicationChanged && designAdj.hasExtras()) {
      changed = true;
      talos_rt_invalidate_signal_snapshots_unlocked(context, publicationBegin,
                                                    publicationWidth);
      if (++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
    }
    if (!designAdj.forEachSignZero([&](uint64_t b, uint32_t w) {
          if (b > uint64_t{INT64_MAX} ||
              update.start > INT64_MAX - static_cast<int64_t>(b))
            return true;
          int64_t coord = update.start + static_cast<int64_t>(b);
          if (coord < update.begin || coord >= update.end || coord < 0)
            return true;
          return talos_rt_publish_real_sign_occurrence_unlocked(
              context, static_cast<uint64_t>(coord), w);
        }))
      return false;
    if (designAdj.unionNaN) {
      bool queued = true;
      forEachRealSpan(
          update.realSpans, update.realSpanCount,
          [&](uint64_t b, uint32_t w, uint16_t flags) {
            if (!queued || !(flags & TALOS_RT_REAL_SPAN_UNION))
              return;
            uint64_t bits = readDesignNewBits(b, w);
            if (!realBitsAreNaN(bits, w))
              return;
            if (b <= uint64_t{INT64_MAX} &&
                update.start <= INT64_MAX - static_cast<int64_t>(b)) {
              int64_t coord = update.start + static_cast<int64_t>(b);
              if (coord >= update.begin && coord < update.end && coord >= 0)
                queued = talos_rt_queue_computed_waiters_unlocked(
                    context, static_cast<uint64_t>(coord), w);
            }
          });
      if (!queued)
        return false;
    }
    if (!talos_rt_notify_observer_signal_unlocked(context, publicationBegin,
                                                  publicationWidth))
      return false;
  }
  return true;
}

[[gnu::noinline]] static bool
tryCommitUnwatchedWideNBA(talos_rt_context *context, const ScheduledNBA &update,
                          const NativeStaticState *staticState,
                          uint32_t staticID, uint64_t packedPlaneBit,
                          bool sharedPacked, bool powerSnapshot,
                          bool &changed) {
  if (!context->execution || update.driver || update.continuousUpdate ||
      update.forceDriverResolution || update.inertialNetBit != UINT64_MAX ||
      powerSnapshot || context->signalDiagnosticsEnabled || context->vpiState ||
      (context->nativeSchedulePlan &&
       (!staticState || staticID >= context->nativeScheduleFanoutRanges.size() ||
        context->nativeScheduleFanoutRanges[staticID].first !=
            context->nativeScheduleFanoutRanges[staticID].second)) ||
      !talos_rt_transition_unconsumed_unlocked(context, update.bitOffset))
    return false;
  auto *canonicalValue =
      reinterpret_cast<uint8_t *>(context->stateValue.data());
  auto *canonicalUnknown =
      reinterpret_cast<uint8_t *>(context->stateUnknown.data());
  for (uint64_t source = 0; source < update.bitWidth;) {
    uint64_t width = std::min<uint64_t>(64, update.bitWidth - source);
    uint64_t destination = packedPlaneBit + source;
    uint64_t oldValue = loadPackedBytes(canonicalValue, destination, width);
    uint64_t oldUnknown = loadPackedBytes(canonicalUnknown, destination, width);
    uint64_t newValue = loadPackedBytes(update.value.data(), source, width);
    uint64_t newUnknown =
        update.unknown.empty()
            ? 0
            : loadPackedBytes(update.unknown.data(), source, width);
    if (oldValue != newValue || oldUnknown != newUnknown) {
      changed = true;
      std::optional<uint64_t> nativeOldUnknown =
          generatedOldUnknown(context, canonicalUnknown, oldUnknown,
                              update.unknownPlane, destination, width);
      if (!sharedPacked) {
        if (update.valuePlane && update.valuePlane != canonicalValue)
          storePackedBytes(update.valuePlane, destination, width, newValue);
        if (update.unknownPlane && update.unknownPlane != canonicalUnknown)
          storePackedBytes(update.unknownPlane, destination, width, newUnknown);
        storePackedBytes(canonicalValue, destination, width, newValue);
        storePackedBytes(canonicalUnknown, destination, width, newUnknown);
      }
      if (!storeNativeScheduleStateUnlocked(context, destination, width,
                                            newValue, newUnknown,
                                            nativeOldUnknown)) {
        context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
        return true;
      }
    }
    source += width;
  }
  return true;
}

constexpr size_t maxLinearNativeCandidates = 16;

static auto nativeRankAndSequence(const ScheduledProcess &process, bool signal) {
  // Select a waiting clock first at the Inactive boundary so it can run
  // immediately, leaving all #0 resumptions queued (IEEE 1800-2023 4.5).
  bool priority = signal && (process.prioritySignal ||
                             process.observedResumption ==
                                 ObservedResumption::DeferredClock);
  return std::pair{priority ? 0u : talos_rt_scheduler_rank(process),
                   priority ? uint64_t{0} : process.insertionSequence};
}

static auto nativeOrderingKey(const talos_rt_context &context,
                              const ScheduledProcess &candidate, bool signal) {
  auto [rank, sequence] = nativeRankAndSequence(candidate, signal);
  return std::tuple{schedulerOrderingRegion(context, candidate, signal),
                    rank, sequence};
}

// IEEE 1800-2023 4.4, 4.5, 9.4.2: an eval cut that must run foreign or
// Pre-NBA work returns the continuation to the plan entry. The plan stays
// installed: run_aot runs the work on the runtime side and re-enters it, so
// generated ready bits and staged NBAs are not lost to a snapshot deopt.
static talos_rt_status evalCutHandoffUnlocked(talos_rt_context *context) {
  context->nativeScheduleEvalCutHandoff = true;
  return TALOS_RT_TIER_UNAVAILABLE;
}

// A generated pre-NBA call drains only Active and Inactive (1800-2023
// 4.4.2, 4.5), a slot drain also Observed. If the earlier calendars are empty,
// a small set of simple waiters can be ordered directly. SIZE_MAX means that
// no waiter below the cut can run, nullopt asks the general arbiter to handle
// another region or a side-effectful wait.
template <bool BeforeNBA>
__attribute__((always_inline)) static inline bool
simpleWaitersAllowedUnlocked(talos_rt_context *context) {
  // The general loop runs a larger Observed cohort as one batch.
  constexpr size_t maxCandidates = BeforeNBA ? maxLinearNativeCandidates : 2;
  // Observed waits for all Active and NBA work, generated or not (4.5).
  if (!context->processStateWatches.empty() ||
      (!BeforeNBA && (context->nativeScheduleClockIngressPending ||
                      context->nativePollCandidates.empty())))
    return false;
  if (context->nativeScheduleDeoptimized ||
      context->nativeStaticEvalIslandCertified ||
      context->schedulerCompactionPending || context->saifReferenceModel ||
      !vpiQuietBeforeNBA(context) || context->saif || context->coverage ||
      context->exactEvents || context->clockOccurrences || context->powerNBAs ||
      context->schedulerCohortEnabled || context->nativeScheduleSingleStep ||
      context->activeLogicalProcessToken || context->activeNativeProcess ||
      context->designTaskExecuting ||
      context->nativePollCandidates.size() > maxCandidates ||
      !context->stateValue.shared() ||
      otherRuntimeSlotWorkPending(context, BeforeNBA) ||
      (!context->unstartedActiveActors.empty() &&
       talos_rt_unstarted_actor_region(context, 0) != UINT32_MAX))
    return false;
  const auto *plan = context->nativeSchedulePlan;
  if (plan->state_bit_count && !validNativeStatePlanesUnlocked(
                                   context, plan->state_value,
                                   plan->state_unknown, plan->state_bit_count))
    return false;
  // otherRuntimeSlotWorkPending excluded all runtime updates. Only
  // generated captures can still precede an Observed waiter (4.5).
  return BeforeNBA ||
         nextDueNativeNBABarrierRegionUnlocked(context, true) == UINT32_MAX;
}

namespace {
/// The Active waiters of one selection in their order. While nothing else
/// becomes ready, the next one runs without a new look at all candidates
/// (IEEE 1800-2023 4.4, 4.5).
class SimpleWaiterBatch {
  struct Entry {
    uint32_t rank;
    uint64_t sequence;
    uint64_t token;
    size_t index;
    auto key() const { return std::pair{rank, sequence}; }
  };
  std::array<Entry, maxLinearNativeCandidates> entries;
  size_t next = 0, count = 0;
  // Set with the entries.
  uint64_t generation, time;
  size_t processes, dead, polled;

public:
  bool empty() const { return next == count; }
  void clear() { next = count = 0; }
  /// Adds a waiter behind those with the same key.
  void add(std::pair<uint32_t, uint64_t> key, uint64_t token, size_t index) {
    size_t at = count++;
    for (; at != 0 && key < entries[at - 1].key(); --at)
      entries[at] = entries[at - 1];
    entries[at] = {key.first, key.second, token, index};
  }
  /// Leaves out the first waiter, which the caller runs.
  void start(const talos_rt_context *context) {
    next = 1;
    generation = context->schedulerSelectionGeneration;
    time = context->schedulerTime;
    processes = context->scheduledProcesses.size();
    dead = context->schedulerDeadProcessCount;
    polled = context->nativePollCandidates.size();
  }
  /// The next waiter, if the last one has only left the candidates.
  __attribute__((noinline)) std::optional<size_t>
  take(talos_rt_context *context) {
    const Entry &entry = entries[next++];
    if (context->nativePollCandidates.size() != --polled ||
        context->schedulerSelectionGeneration != generation ||
        context->schedulerTime != time ||
        context->scheduledProcesses.size() != processes ||
        context->schedulerDeadProcessCount != dead)
      return std::nullopt;
    const auto &process = context->scheduledProcesses[entry.index];
    if (process.token != entry.token || !process.instance || process.urgent ||
        process.explicitlySuspended || process.postObserved() ||
        process.suspendedAOTActorSlot != UINT32_MAX ||
        !nativeProcessReadyImpl<false>(*context, process))
      return std::nullopt;
    bool signal = signalWaitTriggered(process);
    if (schedulerOrderingRegion(*context, process, signal) !=
            TALOS_RT_REGION_ACTIVE ||
        nativeRankAndSequence(process, signal) != entry.key())
      return std::nullopt;
    return entry.index;
  }
};
} // namespace

template <bool BeforeNBA>
static std::optional<size_t>
selectSimpleWaiterUnlocked(talos_rt_context *context, RuntimeDrain *drained,
                           SimpleWaiterBatch &batch) {
  constexpr uint32_t cut =
      BeforeNBA ? TALOS_RT_REGION_NBA : TALOS_RT_REGION_OBSERVED + 1;
  if (!simpleWaitersAllowedUnlocked<BeforeNBA>(context))
    return std::nullopt;
  if (!batch.empty()) {
    if (auto index = batch.take(context))
      return index;
    batch.clear();
  }
  size_t selected = SIZE_MAX, urgent = SIZE_MAX;
  uint32_t bestRegion = cut;
  bool bestSignal = false;
  const auto &processes = context->scheduledProcesses;
  // A whole-slot drain admits at most two candidates here. Once the
  // winner leaves there is no order left to save.
  const bool batched = BeforeNBA && context->nativePollCandidates.size() > 1;
  if (context->signalDiagnosticsEnabled)
    context->signalDiagnostics.candidateScans +=
        context->nativePollCandidates.size();
  for (uint64_t token : context->nativePollCandidates) {
    size_t index = rankedProcessIndex(context, token);
    if (index == SIZE_MAX)
      return std::nullopt;
    const auto &process = processes[index];
    if (!process.instance || !process.started || process.phase ||
        process.postObserved() || process.explicitlySuspended ||
        (process.urgent && (urgent != SIZE_MAX ||
                            process.queuedRegion != TALOS_RT_REGION_ACTIVE)) ||
        (process.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
         process.suspendKind != TALOS_RT_SUSPEND_EDGE &&
         process.suspendKind != TALOS_RT_SUSPEND_EVENT &&
         process.suspendKind != TALOS_RT_SUSPEND_NONE &&
         process.suspendKind != TALOS_RT_SUSPEND_DELAY))
      return std::nullopt;
    // Only candidates below the cut participate in this selection. The
    // ordering adjustment for a timing-check waiter can only move it later.
    // Its latched edge remains available after the cut (4.5).
    if (process.queuedRegion >= cut ||
        !nativeProcessReadyImpl<false>(*context, process))
      continue;
    // One urgent Active continuation wins without a cursor tie break.
    if (process.urgent) {
      urgent = index;
      continue;
    }
    bool signal = signalWaitTriggered(process);
    // Rank and insertion sequence only break ties within the earliest
    // runnable region. Preserve the first member on equal keys (4.4, 4.5).
    uint32_t region = schedulerOrderingRegion(*context, process, signal);
    if (region == TALOS_RT_REGION_ACTIVE && batched)
      batch.add(nativeRankAndSequence(process, signal), token, index);
    if (region >= cut || region > bestRegion ||
        (region == bestRegion &&
         nativeRankAndSequence(process, signal) >=
             nativeRankAndSequence(processes[selected], bestSignal)))
      continue;
    bestRegion = region;
    bestSignal = signal;
    selected = index;
  }
  if (urgent != SIZE_MAX) {
    selected = urgent;
    bestRegion = TALOS_RT_REGION_ACTIVE;
  }
  if (selected == SIZE_MAX) {
    if (drained)
      *drained = RuntimeDrain::ActiveAndInactive;
    return selected;
  }
  // No runtime Active waiter remains. Leave the entire Inactive batch
  // queued while the coordinator runs generated Active work (4.5).
  auto &process = context->scheduledProcesses[selected];
  if (BeforeNBA && bestRegion == TALOS_RT_REGION_INACTIVE) {
    if (context->wakeupCheck)
      return std::nullopt;
    if (generatedActivePending(context)) {
      if (drained)
        *drained = RuntimeDrain::Active;
      return SIZE_MAX;
    }
    return selected;
  }
  // A resumption at the end of Observed moves its peers as well.
  if (process.suspendedAOTActorSlot != UINT32_MAX ||
      (bestRegion != TALOS_RT_REGION_ACTIVE &&
       (bestRegion != TALOS_RT_REGION_OBSERVED ||
        process.observedResumption != ObservedResumption::Ordinary)))
    return std::nullopt;
  if (!batch.empty()) {
    if (bestRegion == TALOS_RT_REGION_ACTIVE && urgent == SIZE_MAX)
      batch.start(context);
    else
      batch.clear();
  }
  return selected;
}

static bool consumeDescriptorWaitUnlocked(talos_rt_context *context,
                                          size_t selectedIndex) {
  auto &candidate = context->scheduledProcesses[selectedIndex];
  bool selectedResuming =
      candidate.started && candidate.suspendKind != TALOS_RT_SUSPEND_NONE;
  context->schedulerCursor =
      (selectedIndex + 1) % context->scheduledProcesses.size();
  if (candidate.aotActorSlot != UINT32_MAX) {
    uint32_t node = findNativeAOTNodeUnlocked(context, candidate.aotActorSlot,
                                              candidate.instance->continuation);
    if (node != UINT32_MAX)
      clearNativeAOTNodeReadyUnlocked(context, node);
  }
  // The previous event control is no longer waiting while its body
  // executes (9.4.2). Keep the index, but disarm delivery until the
  // process encounters its next event control.
  if (candidate.signalLatch) {
    candidate.signalLatch->triggered = false;
    candidate.signalLatch->affected = false;
    candidate.signalLatch->armed = !candidate.signalLatch->disarmWhileRunning;
  }
  candidate.signalTriggered = false;
  candidate.selfWokenContinuation = UINT32_MAX;
  context->nativePollCandidates.erase(candidate.token);
  if (!candidate.started)
    talos_rt_unregister_unstarted_actor(
        context, candidate.phase, kNativeLogicalProcessTag | candidate.token);
  candidate.started = true;
  candidate.observedEpoch = context->schedulerEpoch;
  return selectedResuming;
}

template <typename Readmit>
static talos_rt_status executeSelectedDescriptor(
    talos_rt_context *context, talos_rt_process_instance_v1 *selected,
    size_t selectedIndex, bool selectedResuming, bool wasCached,
    const Readmit &readmitNativeCandidate);

__attribute__((always_inline)) static inline talos_rt_status
recordSlotProgress(talos_rt_context *context) {
  ContextMutexLock lock(context);
  if (context->schedulerSlotProgress == UINT64_MAX)
    return context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
  ++context->schedulerSlotProgress;
  return TALOS_RT_OK;
}

/// A coordinator the runtime itself called stopped at an eval cut with
/// TIER_UNAVAILABLE (evalCutHandoffUnlocked): it needs foreign or Pre-NBA
/// work run first, and nothing above it exports a continuation. IEEE
/// 1800-2023 4.4.3.3: the Pre-NBA point precedes the NBA commit, so run it
/// now, then call the coordinator again (its staged state is generated
/// memory, as at a yield). Other work (a timed callback, a pending stop, an
/// unscoped actor) is selected by the next iteration of the loop. Any other
/// TIER_UNAVAILABLE stays an error.
static talos_rt_status
resumeAbortedCoordinatorUnlocked(talos_rt_context *context) {
  if (!context->nativeScheduleEvalCutHandoff)
    return TALOS_RT_TIER_UNAVAILABLE;
  context->nativeScheduleEvalCutHandoff = false;
  context->nativeScheduleClockIngressPending = true;
  if (!vpiPreNBASyncDueUnlocked(context))
    return TALOS_RT_OK;
  ContextMutexLock lock(context);
  talos_rt_status status = talos_rt_vpi_dispatch_sync_callbacks_unlocked(
      context, TALOS_RT_VPI_SYNC_PRE_NBA);
  return status == TALOS_RT_OK ? recordSlotProgress(context) : status;
}

static bool owesComputedWaitEvaluation(const talos_rt_context *context,
                                       size_t selectedIndex) {
  return context->waitersEvaluateObservers &&
         context->scheduledProcesses[selectedIndex].suspendKind ==
             TALOS_RT_SUSPEND_OBSERVER;
}

/// IEEE 1800-2023 4.5, 9.4.3: a waiter woken to evaluate the condition of its
/// wait statement, or an event expression that may control a process, evaluates
/// it now, as itself. It runs only if the condition is true or its event
/// control occurred; otherwise `waits` is set. `killed` reports that the
/// evaluation killed it.
template <typename Readmit>
static talos_rt_status evaluateSelectedWait(
    talos_rt_context *context, talos_rt_process_instance_v1 *&selected,
    size_t &selectedIndex, bool wasCached,
    const Readmit &readmitNativeCandidate, bool &waits, bool &killed) {
  {
    ContextMutexLock lock(context);
    if (context->activeNativeProcess)
      return TALOS_RT_INVALID_LIFECYCLE;
    uint64_t token = context->scheduledProcesses[selectedIndex].token;
    ComputedWaitRetest retest;
    if (talos_rt_status status = talos_rt_retest_native_computed_wait_unlocked(
            context, token, retest);
        status != TALOS_RT_OK)
      return context->schedulerStatus = status;
    // The evaluation may have started, ended or compacted processes.
    auto indexed = context->scheduledProcessIndices.find(token);
    ScheduledProcess *scheduled =
        indexed != context->scheduledProcessIndices.end() &&
                indexed->second < context->scheduledProcesses.size() &&
                context->scheduledProcesses[indexed->second].token == token
            ? &context->scheduledProcesses[indexed->second]
            : nullptr;
    if (retest == ComputedWaitRetest::Wait ||
        retest == ComputedWaitRetest::Moved) {
      // It waits on, or a disable moved or ended it (9.6.2): the scheduler
      // takes it from there.
      if (scheduled)
        readmitNativeCandidate(*scheduled, indexed->second, wasCached);
      waits = true;
    } else {
      killed = retest == ComputedWaitRetest::Killed;
      // A disable before the kill may have resumed it in a caller's instance
      // (9.6.2); that instance ends.
      if (!scheduled || !scheduled->instance ||
          (!killed && scheduled->instance != selected))
        return TALOS_RT_INVALID_LIFECYCLE;
      selectedIndex = indexed->second;
      selected = scheduled->instance;
    }
  }
  return waits ? recordSlotProgress(context) : TALOS_RT_OK;
}

/// The compiled schedule runs a selected process as one of its nodes, which it
/// creates when it is first entered. The runtime's loop can call the generated
/// coordinator before that, whose drain before the NBA commit then runs the
/// process from the runtime's queue, as that loop does (IEEE 1800-2023 4.5).
static bool runsAsNativeNode(const talos_rt_context &context,
                             const ScheduledProcess &process) {
  return process.aotActorSlot != UINT32_MAX &&
         !context.nativeScheduleNodes.empty();
}

template <typename Readmit>
static talos_rt_status
executeSelectedAOT(talos_rt_context *context, size_t selectedIndex,
                   bool wasCached, const Readmit &readmitNativeCandidate) {
  auto &candidate = context->scheduledProcesses[selectedIndex];
  uint32_t slot = candidate.aotActorSlot;
  uint64_t selectedToken = candidate.token;
  uint32_t node = findNativeAOTNodeUnlocked(context, slot,
                                            candidate.instance->continuation);
  if (node == UINT32_MAX)
    return TALOS_RT_INVALID_CONTINUATION;
  context->schedulerCursor =
      (selectedIndex + 1) % context->scheduledProcesses.size();
  clearNativeAOTNodeReadyUnlocked(context, node);
  context->nativeScheduleMinimumActivatedNode = UINT32_MAX;
  if (context->nativeScheduleForcedSlot != UINT32_MAX)
    context->nativeScheduleForcedExecuted = true;
  if (owesComputedWaitEvaluation(context, selectedIndex)) {
    bool waits = false, killed = false;
    talos_rt_process_instance_v1 *selected = candidate.instance;
    if (talos_rt_status status =
            evaluateSelectedWait(context, selected, selectedIndex, wasCached,
                                 readmitNativeCandidate, waits, killed);
        status != TALOS_RT_OK || waits)
      return status;
    // A process of the plan cannot be killed.
    if (killed)
      return TALOS_RT_INVALID_LIFECYCLE;
  }
  talos_rt_status status = executeNativeAOTNodeUnlocked(context, slot);
  if (status != TALOS_RT_OK)
    return status;
  // The actor may have retired or compacted the process table. Reuse the
  // selected slot while it still names this token, and reindex otherwise.
  if (selectedIndex >= context->scheduledProcesses.size() ||
      context->scheduledProcesses[selectedIndex].token != selectedToken) {
    selectedIndex = rankedProcessIndex(context, selectedToken);
    if (selectedIndex == SIZE_MAX)
      return TALOS_RT_OK;
  }
  const auto &resumed = context->scheduledProcesses[selectedIndex];
  if (resumed.instance && !indexedBlocked(*context, resumed))
    context->nativePollCandidates.insert(resumed.token);
  else
    context->nativePollCandidates.erase(resumed.token);
  readmitNativeCandidate(resumed, selectedIndex, wasCached);
  return TALOS_RT_OK;
}

// The generated clock coordinator holds the calendar lock. Run the simple
// waiters of its bounded Active prefix, or of a whole slot, on the canonical
// process instances before constructing the general scheduler's ready heap,
// publication batch, and callback state.
// Re-select after every action: a body can rearm a peer, post #0 work, call
// foreign code or terminate the simulation (1800-2023 4.4.2, 4.5, 9.4.2).
template <bool BeforeNBA>
static std::optional<talos_rt_status>
drainSimpleWaiters(talos_rt_context *context,
                   const SchedulerRunOptions &options,
                   RuntimeDrain *drained) {
  auto readmit = [](const ScheduledProcess &, size_t, bool) {};
  // A waiter can end the last program or begin to watch the status of a
  // process. The general loop then ends the slot (9.4.3, 24.3).
  // IEEE 1800-2023 4.4.2.9, 21.2.3: a slot without other work compares what
  // its monitors display. The general loop runs one that has a difference. An
  // argument can call a function, so look at the slot again after it.
  auto endSlot = [&]() -> std::optional<talos_rt_status> {
    for (bool evaluated = false;; evaluated = true) {
      if ((context->postponedSlotHooks & kVPIWriterSlotHook) ||
          context->programFinishPending ||
          !context->processStateWatches.empty())
        return std::nullopt;
      std::optional<talos_rt_status> idle =
          idleCurrentSlotResult(context, options);
      if (!idle || !monitorHoldsSlot(context, options))
        return idle;
      if (evaluated || *idle != TALOS_RT_OK)
        return std::nullopt;
      bool triggered = false;
      if (!talos_rt_evaluate_postponed_observers_unlocked(context, triggered))
        return context->schedulerStatus;
      if (triggered)
        return std::nullopt;
    }
  };
  SimpleWaiterBatch batch;
  while (auto index =
             selectSimpleWaiterUnlocked<BeforeNBA>(context, drained, batch)) {
    if (context->signalDiagnosticsEnabled)
      ++context->signalDiagnostics.schedulerIterations;
    verifyNativeUnknownSummaryUnlocked(context);
    if (*index == SIZE_MAX) {
      if constexpr (!BeforeNBA)
        return endSlot();
      return TALOS_RT_OK;
    }
    auto &process = context->scheduledProcesses[*index];
    if (BeforeNBA && process.queuedRegion == TALOS_RT_REGION_INACTIVE) {
      if (process.suspendedAOTActorSlot != UINT32_MAX)
        return std::nullopt;
      if (!tryResumeAtInactiveBoundary(context, process, TALOS_RT_REGION_NBA)) {
        // Promote the whole #0 batch and rank it again here (4.5).
        auto status =
            promoteInactiveResumptionsUnlocked(context, process.queuedRegion);
        if (status != TALOS_RT_OK)
          return status;
        continue;
      }
    }
    if (!BeforeNBA && process.queuedRegion == TALOS_RT_REGION_OBSERVED)
      talos_rt_observed_region_passed_unlocked(context);
    talos_rt_status status;
    if (runsAsNativeNode(*context, process)) {
      status = executeSelectedAOT(context, *index, false, readmit);
    } else {
      bool resumed = consumeDescriptorWaitUnlocked(context, *index);
      status = executeSelectedDescriptor(context, process.instance, *index,
                                         resumed, false, readmit);
    }
    if (status != TALOS_RT_OK || context->nativeScheduleSingleStep)
      return status;
    // The last waiter usually leaves the slot empty: skip a selection.
    if (!BeforeNBA && context->nativePollCandidates.empty())
      if (auto idle = endSlot())
        return idle;
  }
  return std::nullopt;
}

namespace {
struct RunSuspension {
  NativeRangeSync *sync;
  NativeRangeSync::Suspension previous;
};
/// The writer suspensions of this thread's scheduler runs, innermost last:
/// they nest as the runs do on the thread's stack. Kept here, so that a run's
/// hold stays as small as a run that suspends nothing needs.
std::vector<RunSuspension> &runSuspensions() {
  static thread_local std::vector<RunSuspension> suspensions;
  return suspensions;
}
} // namespace

__attribute__((noinline, cold)) bool
SchedulerRunHold::importSuspendingWriters(talos_rt_context *context) {
  NativeRangeSync *sync = context->nativeRangeSync.get();
  // A run suspends the writers beneath it once: those its own steps run have
  // ended before its next step.
  if ((duties & kSuspendsWriters) || !sync ||
      context->stateValue.shared() || !sync->runningUnsuspended())
    return false;
  const auto *plan = context->nativeSchedulePlan;
  // Recorded first, so that a failed allocation suspends nothing; unsuspended,
  // the import copies the running writers again.
  TALOS_RT_TRY { runSuspensions().push_back({sync, {}}); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    return importNativeStatePlanesUnlocked(context, plan->state_value,
                                           plan->state_unknown,
                                           plan->state_bit_count);
  }
  runSuspensions().back().previous = sync->suspend(true);
  duties |= kSuspendsWriters;
  return importNativeStatePlanesBeneathRunUnlocked(
      context, plan->state_value, plan->state_unknown, plan->state_bit_count);
}

__attribute__((noinline, cold)) void SchedulerRunHold::release() {
  if (duties & kSuspendsWriters) {
    RunSuspension &innermost = runSuspensions().back();
    innermost.sync->resume(innermost.previous);
    runSuspensions().pop_back();
  }
  if (duties & kArmed) {
    armedManagedRunHold() = nullptr;
    if (lane)
      talos_rt_managed_run_hold_release(this);
  }
  duties = 0;
}

talos_rt_status runScheduler(talos_rt_context *context,
                             SchedulerRunOptions options,
                             RuntimeDrain *drained) {
  if (drained)
    *drained = RuntimeDrain::None;
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (options.nativePlan &&
      (!context->nativeSchedulePlan || activeNativeAOTContext != context ||
       lockedNativeAOTContext != context))
    return TALOS_RT_INVALID_LIFECYCLE;
  if (std::optional<talos_rt_status> idle =
          idleCurrentSlotResult(context, options)) {
    if (!monitorHoldsSlot(context, options)) {
      if (drained && *idle == TALOS_RT_OK)
        *drained = RuntimeDrain::ActiveAndInactive;
      return *idle;
    }
  }
  // Keep this thread's managed lane entered from the run's first activation
  // to its end rather than entering it around every activation (two-tier B2
  // Q3). Collection points between activations still collect with the held
  // lane, and each activation's scope first serves a collector another
  // thread requested.
  SchedulerRunHold runHold(context);
  if (options.stopBeforeNBA && context->wakeupCheck) [[unlikely]]
    talos_rt_check_active_consumed_unlocked(context);
  if (options.nativePlan && options.currentSlotOnly &&
      !options.returnGeneratedIngress && !options.stopBeforeUnscopedActors &&
      options.completeNBABarrier == UINT32_MAX &&
      (context->nativeSchedulePlan->flags &
       TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
      !context->nativeReadyPublicationBatch)
    if (auto status = options.stopBeforeNBA
                          ? drainSimpleWaiters<true>(context, options, drained)
                          : drainSimpleWaiters<false>(context, options, drained))
      return *status;
  // Starts, latched wakes and expired delays stay ready until selected.
  // Order them once. Waits that need polling still compete at every step.
  struct CachedNativeReady {
    uint64_t token = 0;
    size_t index = SIZE_MAX;
    bool urgent = false;
    size_t urgentDistance = 0;
    uint32_t region = UINT32_MAX;
    uint32_t rank = UINT32_MAX;
    uint64_t insertionSequence = UINT64_MAX;
  };
  struct CachedNativeReadyLater {
    bool operator()(const CachedNativeReady &lhs,
                    const CachedNativeReady &rhs) const {
      if (lhs.urgent != rhs.urgent)
        return !lhs.urgent;
      if (lhs.urgent) {
        if (lhs.urgentDistance != rhs.urgentDistance)
          return lhs.urgentDistance > rhs.urgentDistance;
        return lhs.token > rhs.token;
      }
      return std::tuple{lhs.region, lhs.rank, lhs.insertionSequence,
                        lhs.token} >
             std::tuple{rhs.region, rhs.rank, rhs.insertionSequence, rhs.token};
    }
  };
  // A clock may yield to the scheduler on every edge. Reuse the buffers,
  // never a selection. A nested call gets its own buffers and invalidates
  // its caller's selection before it can publish a wake.
  struct ReadyStorage {
    std::vector<CachedNativeReady> ready;
    std::vector<uint64_t> tokens;
  };
  static thread_local ReadyStorage spare;
  struct PublicationBatchScope {
    talos_rt_context *context;
    NativeReadyPublicationBatch *previous;
    NativeReadyPublicationBatch batch;
    std::vector<CachedNativeReady> ready;
    explicit PublicationBatchScope(talos_rt_context *context)
        : context(context) {
      ready.swap(spare.ready);
      batch.tokens.swap(spare.tokens);
      ContextMutexLock lock(context);
      previous = context->nativeReadyPublicationBatch;
      if (previous)
        previous->valid = false;
      context->nativeReadyPublicationBatch = nullptr;
    }
    ~PublicationBatchScope() {
      ContextMutexLock lock(context);
      context->nativeReadyPublicationBatch = previous;
      ready.clear();
      batch.tokens.clear();
      ready.swap(spare.ready);
      batch.tokens.swap(spare.tokens);
    }
  } publicationScope(context);
  auto &publications = publicationScope.batch;
  auto &cachedNativeReady = publicationScope.ready;
  // Read an ordered batch in place. Heapify the others in linear time
  // since a publication can invalidate the order after a few selections.
  size_t firstReady = 0;
  bool cachedNativeReadyIsHeap = false;
  bool activeWaitsForStartup = false;
  std::vector<uint64_t> cachedNativeSlowCandidates;
  CachedNativeReadyLater cachedNativeReadyLater;
  auto pushCachedNativeReady = [&](const CachedNativeReady &ready) {
    ContextMutexLock lock(context);
    if (context->nativeReadyPublicationBatch == &publications) {
      if (ready.index >= context->scheduledProcesses.size() ||
          context->scheduledProcesses[ready.index].token != ready.token) {
        publications.valid = false;
      } else {
        auto &scheduled = context->scheduledProcesses[ready.index];
        if (ready.urgent || scheduled.readyBatchTicket == publications.ticket)
          publications.valid = false;
        scheduled.readyBatchTicket = publications.ticket;
      }
    }
    // A sorted suffix is already a heap. When a wake or a #0 joins it,
    // insert directly and keep popping from that suffix.
    if (ready.urgent || ready.region == TALOS_RT_REGION_ACTIVE)
      activeWaitsForStartup = false;
    cachedNativeReady.push_back(ready);
    std::push_heap(cachedNativeReady.begin() + firstReady,
                   cachedNativeReady.end(), cachedNativeReadyLater);
    cachedNativeReadyIsHeap = true;
  };
  auto pushCachedNativeSlowCandidate = [&](uint64_t token) {
    if (context->nativeReadyPublicationBatch == &publications)
      if (auto *scheduled = findScheduledProcess(context, token))
        scheduled->readyBatchTicket = publications.ticket;
    cachedNativeSlowCandidates.push_back(token);
  };
  auto cachedNativeReadyEmpty = [&] {
    return firstReady == cachedNativeReady.size();
  };
  auto popCachedNativeReady = [&](size_t index) {
    if (context->nativeReadyPublicationBatch == &publications &&
        index != SIZE_MAX)
      context->scheduledProcesses[index].readyBatchTicket = 0;
    if (!cachedNativeReadyIsHeap) {
      ++firstReady;
      return;
    }
    std::pop_heap(cachedNativeReady.begin() + firstReady,
                  cachedNativeReady.end(), cachedNativeReadyLater);
    cachedNativeReady.pop_back();
  };
  bool cachedNativeReadyValid = false;
  uint64_t cachedNativeReadyGeneration = 0;
  uint64_t cachedNativeReadyTime = 0;
  bool cachedNativeReadyFinals = false;
  uint32_t cachedUnstartedRegion = UINT32_MAX;
  size_t cachedNativeReadyProcessCount = 0;
  uint64_t cachedNativeReadyLastToken = 0;
  size_t cachedNativeUrgentCount = 0;
  auto clearCachedNativeReady = [&] {
    context->nativeReadyPublicationBatch = nullptr;
    publications.valid = false;
    publications.tokens.clear();
    publications.ticket = 0;
    firstReady = 0;
    cachedNativeReady.clear();
    cachedNativeSlowCandidates.clear();
    cachedNativeReadyValid = false;
    cachedNativeUrgentCount = 0;
  };
  auto selectionGenerationCompatible = [&] {
    if (context->nativeReadyPublicationBatch == &publications)
      return publications.valid &&
             publications.generation == context->schedulerSelectionGeneration;
    return cachedNativeReadyGeneration == context->schedulerSelectionGeneration;
  };
  // If the whole poll set is a batch of #0 delays, promotion changes
  // their region and preserves their relative order (4.4.2.3, 4.5). The
  // selected head has already been removed from the ready queue.
  auto promoteDelayBatch = [&](ScheduledProcess &head) {
    if (head.suspendKind != TALOS_RT_SUSPEND_DELAY ||
        head.queuedRegion != TALOS_RT_REGION_INACTIVE ||
        !cachedNativeReadyValid || !cachedNativeSlowCandidates.empty() ||
        !pollIndicesComplete(context) ||
        !context->designPollCandidates.empty() ||
        context->nativePollCandidates.size() !=
            cachedNativeReady.size() - firstReady + 1)
      return false;
    for (size_t i = firstReady; i < cachedNativeReady.size(); ++i) {
      const auto &entry = cachedNativeReady[i];
      const auto &peer = context->scheduledProcesses[entry.index];
      if (peer.token != entry.token || !peer.instance ||
          peer.explicitlySuspended ||
          peer.suspendKind != TALOS_RT_SUSPEND_DELAY ||
          peer.wakeTime > context->schedulerTime ||
          peer.queuedRegion != TALOS_RT_REGION_INACTIVE ||
          entry.region != TALOS_RT_REGION_INACTIVE || entry.urgent)
        return false;
    }
    head.queuedRegion = TALOS_RT_REGION_ACTIVE;
    for (size_t i = firstReady; i < cachedNativeReady.size(); ++i) {
      auto &entry = cachedNativeReady[i];
      entry.region = TALOS_RT_REGION_ACTIVE;
      context->scheduledProcesses[entry.index].queuedRegion =
          TALOS_RT_REGION_ACTIVE;
    }
    if (++context->schedulerSelectionGeneration == 0)
      context->schedulerSelectionGeneration = 1;
    publications.generation = cachedNativeReadyGeneration =
        context->schedulerSelectionGeneration;
    activeWaitsForStartup = false;
    return true;
  };
  auto readmitNativeCandidate = [&](const ScheduledProcess &scheduled,
                                    size_t selectedIndex, bool wasCached) {
    // A task call, return or suspension can requeue the selected token
    // without a publication. Admit it once if any of its peers remain.
    if (wasCached &&
        (context->nativePollCandidates.size() <= 1 ||
         (cachedNativeReadyEmpty() && cachedNativeSlowCandidates.empty()))) {
      clearCachedNativeReady();
      return;
    }
    if (wasCached && scheduled.instance &&
        context->nativePollCandidates.count(scheduled.token)) {
      bool exactProcessCount =
          context->scheduledProcesses.size() == cachedNativeReadyProcessCount;
      bool cacheShapeStable =
          cachedNativeReadyValid && selectionGenerationCompatible() &&
          cachedNativeReadyTime == context->schedulerTime &&
          cachedNativeReadyFinals == context->schedulerRunningFinals &&
          exactProcessCount &&
          (cachedNativeReadyProcessCount == 0 ||
           context->scheduledProcesses[cachedNativeReadyProcessCount - 1]
                   .token == cachedNativeReadyLastToken);
      if (!cacheShapeStable) {
        clearCachedNativeReady();
      } else if (!scheduled.explicitlySuspended &&
                 (scheduled.suspendKind == TALOS_RT_SUSPEND_NONE ||
                  (scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY &&
                   nativeProcessReady(*context, scheduled)))) {
        // A #0 stays ready until its region is promoted (4.4.2.3).
        // Urgent distances are relative to the cursor at cache creation.
        // A requeued urgent token uses the post-selection cursor, so it is
        // comparable only after every old-cursor urgent entry is gone.
        if (scheduled.urgent && cachedNativeUrgentCount != 0) {
          clearCachedNativeReady();
        } else {
          bool signalResume = signalWaitTriggered(scheduled);
          CachedNativeReady ready;
          ready.token = scheduled.token;
          ready.index = selectedIndex;
          ready.urgent = scheduled.urgent;
          if (ready.urgent) {
            size_t processCount = context->scheduledProcesses.size();
            ready.urgentDistance = (selectedIndex + processCount -
                                    context->schedulerCursor % processCount) %
                                   processCount;
          }
          std::tie(ready.region, ready.rank, ready.insertionSequence) =
              nativeOrderingKey(*context, scheduled, signalResume);
          pushCachedNativeReady(ready);
          cachedNativeUrgentCount += ready.urgent;
        }
      } else {
        pushCachedNativeSlowCandidate(scheduled.token);
      }
    }
  };
  const bool canBatchObserved =
      options.nativePlan && options.currentSlotOnly && !options.stopBeforeNBA &&
      !options.stopBeforeUnscopedActors &&
      options.completeNBABarrier == UINT32_MAX &&
      !context->nativeScheduleSingleStep && !context->schedulerCohortEnabled &&
      (context->nativeSchedulePlan->flags &
       TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC);
  std::vector<std::tuple<uint32_t, uint64_t, uint64_t, size_t>> observedBatch;
  // A batch only saves time: the general selection runs the same processes in
  // the same order. A process can end its batch, for example if it starts an
  // assertion attempt that waits. So the processes that ran in the batches of
  // this time slot must pay for collecting another one. Otherwise n processes
  // that each end their batch cost n * n.
  uint64_t observedBatchTime = UINT64_MAX;
  size_t observedBatchVisits = 0;
  auto observedBatchPays = [&] {
    if (observedBatchTime != context->schedulerTime) {
      observedBatchTime = context->schedulerTime;
      observedBatchVisits = 0;
    }
    // Short batches are common where few assertions act at an edge. The
    // constant lets a small number of processes always use batches.
    return observedBatchVisits <=
           512 + 4 * context->nativePollCandidates.size();
  };
  // Generated execution can leave the descriptor candidate index dormant.
  // Rebuild once at this real boundary, then maintain it on publications and
  // returned actions rather than rescanning every actor after every action.
  // An ordinary runtime calendar never detaches those actors: its generated
  // checkpoints return through the same indexed suspension/publication paths.
  // Rebuilding every checkpoint needlessly reallocates the entire actor map.
  // Periodic handoff restores detached clock deadlines in both calendars, so
  // a runtime-calendar plan retains this index across that boundary as well
  // (IEEE 1800-2023 4.4-4.5).
  bool indexedRuntimeCalendar =
      options.nativePlan &&
      (context->nativeSchedulePlan->flags &
       TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
      !context->nativeStaticEvalIslandCertified;
  // Process creation, rollback and compaction maintain the token maps, and
  // every wake-time change (actions and periodic restore) indexes the delay
  // heap, so neither needs an O(actors) rescan at each handoff. Delays that
  // expired since the last slot entry become poll candidates here
  // (IEEE 1800-2023 4.4-4.5).
  if (options.nativePlan && !indexedRuntimeCalendar) {
    if (context->scheduledProcessIndices.size() !=
        context->scheduledProcesses.size()) {
      rebuildNativeSchedulerIndexUnlocked(context);
    } else if (context->schedulerPreponedTime == context->schedulerTime) {
      talos_rt_status admitted = admitDueProcessDelaysUnlocked(context);
      if (admitted != TALOS_RT_OK)
        return admitted;
    }
  }
  for (;;) {
    bool deferredEvalIngress = false;
    if (context->saifReferenceModel && !context->saifReferenceBudget--)
      return context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    {
      ContextMutexLock lock(context);
      if (context->destroyPending)
        return TALOS_RT_OK;
      if (context->signalDiagnosticsEnabled)
        ++context->signalDiagnostics.schedulerIterations;
      verifyNativeUnknownSummaryUnlocked(context);
      // IEEE 1800-2023 9.4.3, 9.7: a wait reading the status of a process
      // the last step finished, killed, suspended, resumed, blocked or woke
      // is evaluated again before anything else is selected.
      if (!context->processStateWatches.empty() &&
          !talos_rt_publish_process_states_unlocked(context) &&
          context->schedulerStatus == TALOS_RT_OK)
        context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
      if (context->schedulerStatus != TALOS_RT_OK)
        return context->schedulerStatus;
      if (context->schedulerPreponedTime != context->schedulerTime) {
        talos_rt_status status = enterSchedulerTimeSlotUnlocked(context);
        if (status != TALOS_RT_OK)
          return status;
      }
      if (!context->schedulerRunningFinals &&
          !context->schedulerFinishRequested.load(std::memory_order_relaxed) &&
          !context->vpiTimeCallbackActive && context->nextVPITimeCallback &&
          *context->nextVPITimeCallback <= context->schedulerTime) {
        // LRM 38.36.2, 38.15/38.34: a timed callback can inspect or mutate
        // visible state. Return the private eval continuation so its wrapper
        // exports captured NBAs before invoking foreign code; never advance
        // the NBA or recapture its RHS here (4.9.4/10.4.2).
        if (options.stopBeforeNBA)
          return evalCutHandoffUnlocked(context);
        talos_rt_status status =
            talos_rt_vpi_dispatch_time_callbacks_unlocked(context);
        if (status != TALOS_RT_OK)
          return status;
        continue;
      }
      // No selected index survives across loop iterations. Reentrant scheduler
      // calls during an evaluator do have an outer selected index, so defer
      // compaction until both execution engines are quiescent.
      if (context->schedulerCompactionPending &&
          !context->activeNativeProcess && !context->designTaskExecuting) {
        auto &processes = context->scheduledProcesses;
        // Compact after roughly one quarter of the vector is dead. This keeps
        // scheduler scans bounded without turning sequential process churn
        // into one vector shift per termination.
        size_t processCompactionThreshold = std::max<size_t>(
            1, processes.size() / 4 + (processes.size() % 4 != 0));
        bool compactProcesses =
            context->schedulerDeadProcessCount != 0 &&
            (context->schedulerDeadProcessCount == processes.size() ||
             context->schedulerDeadProcessCount >= processCompactionThreshold);
        if (compactProcesses) {
          size_t cursor = processes.empty()
                              ? 0
                              : context->schedulerCursor % processes.size();
          size_t adjustedCursor = static_cast<size_t>(
              std::count_if(processes.begin(), processes.begin() + cursor,
                            [](const ScheduledProcess &process) {
                              return process.instance != nullptr;
                            }));
          processes.erase(std::remove_if(processes.begin(), processes.end(),
                                         [](const ScheduledProcess &process) {
                                           return !process.instance;
                                         }),
                          processes.end());
          context->schedulerCursor =
              processes.empty() ? 0 : adjustedCursor % processes.size();
          context->schedulerDeadProcessCount = 0;
          rebuildNativeSchedulerIndexUnlocked(context);
        }

        auto &tasks = context->scheduledDesignTasks;
        if (context->schedulerDeadDesignTaskCount != 0) {
          for (ScheduledDesignTask &task : tasks)
            if (task.terminated)
              context->designTaskFrames.release(std::move(task.frame));
          tasks.erase(std::remove_if(tasks.begin(), tasks.end(),
                                     [](const ScheduledDesignTask &task) {
                                       return task.terminated;
                                     }),
                      tasks.end());
          context->schedulerDeadDesignTaskCount = 0;
          context->scheduledDesignTaskIndices.clear();
          context->designPollCandidates.clear();
          context->scheduledDesignTaskIndices.reserve(tasks.size());
          context->designPollCandidates.reserve(tasks.size());
          for (size_t index = 0; index != tasks.size(); ++index) {
            const ScheduledDesignTask &task = tasks[index];
            context->scheduledDesignTaskIndices[task.id] = index;
            talos_rt_index_design_task_unlocked(context, task);
          }
        }
        // A prune scans every scheduled process. Compaction already paid for
        // one such scan after a quarter of the vector died. A later death
        // or a registration rollback requests a fresh threshold check.
        if (compactProcesses)
          talos_rt_prune_finished_process_parents_unlocked(context);
        context->schedulerCompactionPending = false;
      }
      if (context->schedulerFinishRequested.load(std::memory_order_relaxed)) {
        // VPI work due at the stop ($stop's interactive callbacks, a reset
        // vpi_control asked for) runs foreign code: as for timed callbacks,
        // the eval continuation exports its captured NBAs first.
        if (options.stopBeforeNBA && context->vpiState &&
            talos_rt_vpi_termination_pending(context))
          return evalCutHandoffUnlocked(context);
        enterFinalPhaseUnlocked(context);
        if (context->schedulerStatus != TALOS_RT_OK)
          return context->schedulerStatus;
        setSchedulerDrainingReactive(context, false);
        if (context->schedulerFinalsAborted)
          return context->schedulerFinishStatus;
      }
      if (const auto *plan = context->nativeSchedulePlan;
          plan && plan->state_bit_count != 0 &&
          !context->nativeScheduleDeoptimized) {
        // Generated bodies store in the plan's planes, whoever calls them: the
        // plan's own nodes, or, for a plan that cannot run its actors itself,
        // this loop through their descriptors. Bytecode and the runtime read
        // the canonical planes, so each step brings those up to date first
        // (IEEE 1800-2023 4.3, 4.5). Deoptimization revokes direct access to
        // the planes, after which the canonical ones are authoritative.
        // The first step that finds the planes apart suspends the writers
        // waiting beneath the run, then imports (SchedulerRunHold).
        if (!reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) ||
            (!importNativeStatePlanesBeneathRunUnlocked(
                 context, plan->state_value, plan->state_unknown,
                 plan->state_bit_count) &&
             !runHold.importSuspendingWriters(context)))
          return TALOS_RT_LAYOUT_MISMATCH;
      }
      if (context->wakeupCheck && !options.stopBeforeNBA &&
          options.completeNBABarrier == UINT32_MAX &&
          !context->schedulerRunningFinals) [[unlikely]] {
        ContextMutexLock lock(context);
        if (!talos_rt_check_ready_bits_unlocked(context))
          return context->schedulerStatus;
      }
      if ((context->nativeScheduleClockIngressPending ||
           context->nativeScheduleCoordinatorYielded ||
           options.stopBeforeNBA) &&
          options.completeNBABarrier == UINT32_MAX &&
          !context->vpiTimeCallbackActive && !context->schedulerRunningFinals &&
          !context->schedulerDrainingReactive) {
        const auto *plan = context->nativeSchedulePlan;
        if (!plan)
          return TALOS_RT_INVALID_LIFECYCLE;
        // Where the coordinator may not run, its ready bits become marks before
        // anything is selected. Only it can run the rest of a body at an Active
        // handoff, so that comes first.
        if (!options.stopBeforeNBA &&
            (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL)) {
          ContextMutexLock lock(context);
          if (!coordinatorMayRun(context)) {
            if (!generatedBodySuspended(context)) {
              if (talos_rt_status status = endReadyBitsUnlocked(context);
                  status != TALOS_RT_OK)
                return status;
              continue;
            }
            // The plan is given up only outside of such a body.
            if (context->nativeScheduleDeoptimized)
              return TALOS_RT_INVALID_CONTINUATION;
          }
        }
        // A checkpoint drain returns pending generated ingress to the plan
        // entry, whose preparation drain runs the coordinator before the
        // remaining runtime Active work (any Active order, IEEE 1800-2023
        // 4.7), as this loop does elsewhere.
        if (options.returnGeneratedIngress &&
            context->nativeScheduleClockIngressPending)
          return TALOS_RT_OK;
        // IEEE 1800-2023 4.7, 9.2.2.2, 9.4.2: generated fanout inside the
        // coordinator wakes owners without inspecting their coroutines, so
        // an owner whose first activation has not yet reached its wait could
        // run as if resumed. Let every never-started actor take that first
        // activation (a legal Active order) before the coordinator runs.
        // A coordinator that yielded at a cut waits for the runtime's work
        // below it (4.4.2.3-4.4.2.4, 4.5).
        deferredEvalIngress =
            options.stopBeforeNBA ||
            ((plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) &&
             !context->nativeStaticEvalIslandCertified) ||
            coordinatorAwaitsRuntime(context) ||
            talos_rt_unstarted_actor_pending(context, 0) ||
            // It would return at once for a priority signal, whose process is
            // selected first below (IEEE 1800-2023 16.12).
            talos_rt_v1_scheduler_priority_signal_pending(context);
        if (!deferredEvalIngress) {
          auto coordinator = plan->timeslot_coordinator;
          if (!coordinator)
            return TALOS_RT_INVALID_LIFECYCLE;
          context->nativeScheduleClockIngressPending = false;
          NativeAOTContextScope aotScope(context);
          NativeAOTMutexScope mutexScope(context);
          if (context->signalDiagnosticsEnabled)
            ++context->signalDiagnostics.evalDispatches;
          // Runtime work may still be pending: the coordinator asks at its
          // cuts (runtime_yield). A single-step caller resumes the generated
          // driver next, which takes no yield.
          talos_rt_status status = callNativeCoordinatorUnlocked(
              context, plan, coordinatorYieldWordUnlocked(context, false),
              !options.nativePlan);
          if (status == TALOS_RT_TIER_UNAVAILABLE)
            status = resumeAbortedCoordinatorUnlocked(context);
          if (status != TALOS_RT_OK)
            return status;
          continue;
        }
      }
    }
    uint32_t nativeRegion = UINT32_MAX;
    uint32_t nativeRank = UINT32_MAX;
    uint64_t nativeInsertionSequence = UINT64_MAX;
    size_t nativeCandidateIndex = SIZE_MAX;
    uint64_t nativeCandidateToken = 0;
    size_t nativeScanProcessCount = 0;
    uint64_t nativeScanEpoch = 0;
    uint64_t nativeScanSelectionGeneration = 0;
    uint64_t nativeScanInsertionSequence = 0;
    uint32_t barrierRegion = options.completeNBABarrier;
    bool covergroupStrobePending = false;
    bool vpiPreNBASyncPending = false;
    bool vpiPostNBASyncPending = false;
    bool vpiReadOnlySyncPending = false;
    std::optional<CachedNativeReady> cachedNativeSelection;
    talos_rt_process_instance_v1 *active = nullptr;
    bool resuming = false;
    // An explicit completion resumes an NBA barrier already in progress.
    // A process woken by the prefix can run only after the whole barrier.
    // Leave its readiness intact for the next selection (4.5, 10.4.2).
    if (options.completeNBABarrier == UINT32_MAX) {
      ContextMutexLock lock(context);
      if (context->scheduledProcessIndices.size() !=
          context->scheduledProcesses.size())
        rebuildNativeSchedulerIndexUnlocked(context);
      nativeScanProcessCount = context->scheduledProcesses.size();
      nativeScanEpoch = context->schedulerEpoch;
      nativeScanSelectionGeneration = context->schedulerSelectionGeneration;
      nativeScanInsertionSequence = context->nextProcessInsertionSequence;
      uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
      // No startup barrier to arbitrate once every actor has started.
      uint32_t unstartedActorRegion =
          talos_rt_unstarted_actors(context, activePhase).empty()
              ? UINT32_MAX
              : talos_rt_unstarted_actor_region(context, activePhase);
      // Once earlier regions and the NBA barrier are empty, a cohort made
      // entirely of ordinary Observed edge resumptions has one ordering key.
      // Arbitrate it once, before constructing the general candidate heap.
      if (canBatchObserved && unstartedActorRegion == UINT32_MAX &&
          context->nativePollCandidates.size() >= 3 &&
          !context->nativeScheduleClockIngressPending &&
          !context->prioritySignalPending && !context->clockOccurrences &&
          !context->exactEvents && !context->vpiObservationDemand &&
          !context->saif && !context->coverage &&
          !otherRuntimeSlotWorkPending(context) &&
          nextDueNativeNBABarrierRegionUnlocked(context, true) == UINT32_MAX &&
          observedBatchPays()) {
        observedBatch.clear();
        observedBatchVisits += context->nativePollCandidates.size();
        for (uint64_t token : context->nativePollCandidates) {
          size_t index = rankedProcessIndex(context, token);
          if (index == SIZE_MAX) {
            observedBatch.clear();
            break;
          }
          const auto &peer = context->scheduledProcesses[index];
          if (!peer.instance || peer.aotActorSlot == UINT32_MAX ||
              peer.suspendedAOTActorSlot != UINT32_MAX || !peer.started ||
              peer.phase != 0 || peer.urgent || peer.prioritySignal ||
              peer.explicitlySuspended || peer.postObserved() ||
              peer.homeRegion != TALOS_RT_REGION_OBSERVED ||
              peer.queuedRegion != TALOS_RT_REGION_OBSERVED ||
              (peer.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
               peer.suspendKind != TALOS_RT_SUSPEND_EDGE) ||
              !(peer.signalTriggered ||
                (peer.signalLatch && peer.signalLatch->triggered)) ||
              schedulerOrderingRegion(*context, peer, true) !=
                  TALOS_RT_REGION_OBSERVED) {
            observedBatch.clear();
            break;
          }
          observedBatch.emplace_back(talos_rt_scheduler_rank(peer),
                                     peer.insertionSequence, token, index);
        }
        std::sort(observedBatch.begin(), observedBatch.end());
        if (!observedBatch.empty()) {
          clearCachedNativeReady();
          uint64_t seq = context->nextSchedulerSequence;
          uint64_t generation = context->schedulerSelectionGeneration;
          size_t count = context->scheduledProcesses.size();
          size_t pollCount = context->nativePollCandidates.size();
          uint64_t time = context->schedulerTime;
          uint64_t epoch = context->schedulerEpoch;
          size_t done = 0;
          for (const auto &[rank, insertion, token, index] : observedBatch) {
            auto &peer = context->scheduledProcesses[index];
            if (peer.token != token || !peer.instance ||
                !context->nativePollCandidates.count(token) ||
                !nativeProcessReady(*context, peer) || peer.urgent ||
                peer.prioritySignal ||
                peer.queuedRegion != TALOS_RT_REGION_OBSERVED ||
                peer.postObserved() || talos_rt_scheduler_rank(peer) != rank ||
                peer.insertionSequence != insertion)
              break;
            auto status = executeSelectedAOT(context, index, false,
                                             readmitNativeCandidate);
            if (status != TALOS_RT_OK)
              return status;
            ++done;
            if (context->signalDiagnosticsEnabled)
              ++context->signalDiagnostics.observedBatchActivations;
            // A new publication, continuation or deadline returns the
            // entire remaining region to ordinary arbitration. The first
            // owner has already consumed its event (1800-2023 4.4-4.7).
            if (context->scheduledProcesses.size() != count ||
                context->nextSchedulerSequence != seq ||
                context->schedulerSelectionGeneration != generation ||
                context->nativePollCandidates.count(token) ||
                context->prioritySignalPending ||
                context->nativeScheduleClockIngressPending ||
                context->schedulerEpoch != epoch ||
                context->schedulerTime != time ||
                context->nativePollCandidates.size() != pollCount - done ||
                otherRuntimeSlotWorkPending(context) ||
                nextDueNativeNBABarrierRegionUnlocked(context, true) !=
                    UINT32_MAX)
              break;
          }
          observedBatchVisits -= std::min(observedBatchVisits, 4 * done);
          if (done)
            continue;
        }
      }
      size_t nativeUrgentDistance = SIZE_MAX;
      bool forcedNativeNode = context->nativeScheduleForcedSlot != UINT32_MAX;
      auto classifyNativeToken =
          [&](uint64_t token, bool &signalResume,
              size_t &index) -> std::optional<CachedNativeReady> {
        index = rankedProcessIndex(context, token);
        if (index == SIZE_MAX)
          return std::nullopt;
        const ScheduledProcess &candidate = context->scheduledProcesses[index];
        if (context->signalDiagnosticsEnabled && !forcedNativeNode)
          ++context->signalDiagnostics.candidateScans;
        if (!candidate.instance ||
            candidate.phase != (context->schedulerRunningFinals ? 1u : 0u))
          return std::nullopt;
        bool runnable = nativeProcessReady(*context, candidate);
        signalResume = signalWaitTriggered(candidate);
        if (runnable && candidate.queuedRegion >= unstartedActorRegion &&
            (signalResume || candidate.atActiveHandoff()) &&
            !candidate.urgent && !candidate.prioritySignal)
          runnable = false;
        if (!runnable)
          return std::nullopt;
        CachedNativeReady ready;
        ready.token = candidate.token;
        ready.index = index;
        ready.urgent = candidate.urgent;
        if (ready.urgent)
          ready.urgentDistance =
              (index + nativeScanProcessCount -
               context->schedulerCursor % nativeScanProcessCount) %
              nativeScanProcessCount;
        std::tie(ready.region, ready.rank, ready.insertionSequence) =
            nativeOrderingKey(*context, candidate, signalResume);
        return ready;
      };
      auto considerNativeReady = [&](const CachedNativeReady &ready,
                                     size_t index) {
        if (ready.urgent) {
          if (ready.urgentDistance < nativeUrgentDistance) {
            nativeUrgentDistance = ready.urgentDistance;
            nativeRegion = 0;
            nativeRank = 0;
            nativeInsertionSequence = 0;
            nativeCandidateIndex = index;
            nativeCandidateToken = ready.token;
          }
          return;
        }
        if (nativeUrgentDistance != SIZE_MAX)
          return;
        auto key =
            std::tuple{ready.region, ready.rank, ready.insertionSequence};
        if (key <
            std::tuple{nativeRegion, nativeRank, nativeInsertionSequence}) {
          nativeRegion = ready.region;
          nativeRank = ready.rank;
          nativeInsertionSequence = ready.insertionSequence;
          nativeCandidateIndex = index;
          nativeCandidateToken = ready.token;
        }
      };
      auto considerNativeToken = [&](uint64_t token) {
        bool signalResume = false;
        size_t index = SIZE_MAX;
        if (auto ready = classifyNativeToken(token, signalResume, index))
          considerNativeReady(*ready, index);
      };
      if (forcedNativeNode) {
        clearCachedNativeReady();
        uint32_t slot = context->nativeScheduleForcedSlot;
        if (slot >= context->nativeScheduleActorTokens.size() ||
            context->nativeScheduleActorTokens[slot] == 0)
          return TALOS_RT_INVALID_LIFECYCLE;
        considerNativeToken(context->nativeScheduleActorTokens[slot]);
      } else if (context->nativeScheduleProcessFilterActive) {
        clearCachedNativeReady();
        if (context->nativeScheduleForcedProcessToken != 0)
          considerNativeToken(context->nativeScheduleForcedProcessToken);
      } else if (context->nativeScheduleControlOnly) {
        clearCachedNativeReady();
        // A generated control-only step may return only after pending
        // slot-final Clause 31 work. Ordinary actors remain owned by the
        // generated node selected by the caller.
        for (uint64_t token : context->nativePollCandidates) {
          bool signalResume = false;
          size_t index = SIZE_MAX;
          auto ready = classifyNativeToken(token, signalResume, index);
          if (ready && signalResume &&
              isSlotFinalNativeWait(*context,
                                    context->scheduledProcesses[index]))
            considerNativeReady(*ready, index);
        }
      } else if ((options.stopBeforeNBA || deferredEvalIngress) &&
                 !context->schedulerRunningFinals &&
                 !context->schedulerDrainingReactive &&
                 nativeSignalWaitsAfterCut(context,
                                           options.stopBeforeNBA
                                               ? TALOS_RT_REGION_NBA
                                               : TALOS_RT_REGION_OBSERVED)) {
        // A pending coordinator runs no later than Observed. Leave
        // these wakes for the selection after it runs. Earlier design
        // tasks, updates and callbacks still compete below (4.5).
        clearCachedNativeReady();
      } else if (cachedNativeReadyValid ||
                 !context->nativePollCandidates.empty()) {
        // With only interpreter work there is no native ordering to
        // maintain. A live batch must still consume its publications.
        bool cacheShapeValid =
            cachedNativeReadyValid && selectionGenerationCompatible() &&
            cachedNativeReadyTime == context->schedulerTime &&
            cachedNativeReadyFinals == context->schedulerRunningFinals &&
            nativeScanProcessCount >= cachedNativeReadyProcessCount &&
            (cachedNativeReadyProcessCount == 0 ||
             context->scheduledProcesses[cachedNativeReadyProcessCount - 1]
                     .token == cachedNativeReadyLastToken);
        // A fork can insert one unstarted child ahead of every remaining
        // signal resumption. Hold their order over its first activation.
        // A new publication, pollable wait or competing Active process
        // requires ordinary selection.
        if (cacheShapeValid && cachedUnstartedRegion != unstartedActorRegion) {
          cacheShapeValid = false;
          if (!context->schedulerRunningFinals &&
              cachedUnstartedRegion == UINT32_MAX &&
              unstartedActorRegion == TALOS_RT_REGION_ACTIVE &&
              context->unstartedActiveActors.size() == 1 &&
              nativeScanProcessCount == cachedNativeReadyProcessCount + 1 &&
              activeWaitsForStartup && !cachedNativeUrgentCount &&
              cachedNativeSlowCandidates.empty() &&
              publications.tokens.empty()) {
            const auto &child = context->scheduledProcesses.back();
            if (!child.started &&
                child.queuedRegion == TALOS_RT_REGION_ACTIVE &&
                context->nativePollCandidates.count(child.token)) {
              bool signal = false;
              size_t index;
              if (auto ready =
                      classifyNativeToken(child.token, signal, index)) {
                considerNativeReady(*ready, index);
                cachedNativeSelection = *ready;
                cachedNativeReadyProcessCount = nativeScanProcessCount;
                cachedNativeReadyLastToken = child.token;
                cacheShapeValid = true;
              }
            }
          }
        }
        if (!cacheShapeValid)
          clearCachedNativeReady();

        // A signal, named event or child exit can add a waiter to the queue.
        // It competes with the remaining entries by the same key (4.5).
        // Rebuild if any publication could duplicate an activation.
        if (cachedNativeReadyValid && !publications.tokens.empty()) {
          for (uint64_t token : publications.tokens) {
            bool signalResume = false;
            size_t index = SIZE_MAX;
            auto ready = classifyNativeToken(token, signalResume, index);
            if (!ready || ready->urgent ||
                !latchedWake(context->scheduledProcesses[index],
                             signalResume) ||
                context->scheduledProcesses[index].readyBatchTicket ==
                    publications.ticket) {
              publications.valid = false;
              break;
            }
            pushCachedNativeReady(*ready);
          }
          if (!publications.valid) {
            clearCachedNativeReady();
          } else {
            publications.tokens.clear();
            cachedNativeReadyGeneration = context->schedulerSelectionGeneration;
          }
        }

        // A detached child is appended after its parent is selected. Admit
        // one urgent startup incrementally; retain any less common appended
        // shape in the small fallback list that is rescanned exactly.
        if (cachedNativeReadyValid &&
            nativeScanProcessCount > cachedNativeReadyProcessCount) {
          bool appendedOrdinaryActor = false;
          for (size_t index = cachedNativeReadyProcessCount;
               index != nativeScanProcessCount; ++index) {
            const ScheduledProcess &candidate =
                context->scheduledProcesses[index];
            if (!candidate.instance ||
                !context->nativePollCandidates.count(candidate.token))
              continue;
            bool signalResume = false;
            size_t classifiedIndex = SIZE_MAX;
            auto ready = classifyNativeToken(candidate.token, signalResume,
                                             classifiedIndex);
            if (ready && !candidate.started && !ready->urgent) {
              appendedOrdinaryActor = true;
              break;
            }
            if (ready && !candidate.started &&
                (!ready->urgent || cachedNativeUrgentCount == 0)) {
              pushCachedNativeReady(*ready);
              ++cachedNativeUrgentCount;
            } else {
              pushCachedNativeSlowCandidate(candidate.token);
            }
          }
          // An ordinary newly spawned actor must take its initial activation
          // ahead of existing same-region signal resumptions. Reclassify the
          // whole set instead of dropping those temporarily blocked resumes
          // from the cached heap.
          if (appendedOrdinaryActor)
            clearCachedNativeReady();
          if (cachedNativeReadyValid) {
            cachedNativeReadyProcessCount = nativeScanProcessCount;
            cachedNativeReadyLastToken =
                nativeScanProcessCount == 0
                    ? 0
                    : context->scheduledProcesses.back().token;
          }
        }

        const bool fresh = !cachedNativeReadyValid;
        if (fresh) {
          const auto &candidates = context->nativePollCandidates;
          if (candidates.size() == 1) {
            considerNativeToken(*candidates.begin());
          } else if (!context->schedulerRunningFinals &&
                     unstartedActorRegion == TALOS_RT_REGION_ACTIVE &&
                     context->unstartedActiveActors.size() == 1) {
            // The last startup changes the eligibility of all signal waiters.
            // No queue built with that barrier can survive its selection.
            for (uint64_t token : candidates)
              considerNativeToken(token);
          } else if (!candidates.empty()) {
            // Only the poll set can run. Classify it once, in its own order.
            // Keep the winner among waits that need polling, then compare
            // just the head of the ready queue with it (4.4, 4.5).
            auto &batch = cachedNativeReady;
            batch.reserve(candidates.size() + 1);
            bool ordered = true;
            activeWaitsForStartup = true;
            // Mark every member, including polled waits, on this same walk.
            // A publication must never queue an existing member twice. A
            // ticket for a batch we discard cannot match a later batch.
            if (++context->nextReadyBatchTicket == 0) {
              for (auto &process : context->scheduledProcesses)
                process.readyBatchTicket = 0;
              ++context->nextReadyBatchTicket;
            }
            publications.ticket = context->nextReadyBatchTicket;
            if (context->signalDiagnosticsEnabled)
              context->signalDiagnostics.candidateInventoryVisits +=
                  candidates.size();
            for (uint64_t token : candidates) {
              bool signal = false;
              size_t index = SIZE_MAX;
              auto ready = classifyNativeToken(token, signal, index);
              if (index != SIZE_MAX)
                context->scheduledProcesses[index].readyBatchTicket =
                    publications.ticket;
              if (ready) {
                // Starts, latched wakes and expired delays stay ready until
                // selected. A change by another process invalidates the
                // order or joins the publication journal.
                const auto &process = context->scheduledProcesses[index];
                if (!process.started ||
                    process.suspendKind == TALOS_RT_SUSPEND_DELAY ||
                    latchedWake(process, signal)) {
                  // An ordinary signal wake yields to a newly started
                  // actor in its region (see classifyNativeToken).
                  if (ready->urgent ||
                      (ready->region == TALOS_RT_REGION_ACTIVE &&
                       (!signal || process.prioritySignal)))
                    activeWaitsForStartup = false;
                  if (ordered && !batch.empty())
                    ordered = !cachedNativeReadyLater(batch.back(), *ready);
                  cachedNativeUrgentCount += ready->urgent;
                  batch.push_back(*ready);
                  continue;
                }
                considerNativeReady(*ready, index);
              }
              pushCachedNativeSlowCandidate(token);
            }
            if (batch.size() == 1) {
              considerNativeReady(batch.front(), batch.front().index);
            } else if (!batch.empty()) {
              if (!ordered)
                std::make_heap(batch.begin(), batch.end(),
                               cachedNativeReadyLater);
              cachedNativeReadyIsHeap = !ordered;
              cachedNativeReadyValid = true;
              cachedNativeReadyGeneration =
                  context->schedulerSelectionGeneration;
              cachedNativeReadyTime = context->schedulerTime;
              cachedNativeReadyFinals = context->schedulerRunningFinals;
              cachedUnstartedRegion = unstartedActorRegion;
              cachedNativeReadyProcessCount = nativeScanProcessCount;
              cachedNativeReadyLastToken =
                  context->scheduledProcesses.back().token;
              if (cachedNativeUrgentCount == 0 &&
                  unstartedActorRegion == UINT32_MAX) {
                publications.generation = context->schedulerSelectionGeneration;
                publications.valid = true;
                context->nativeReadyPublicationBatch = &publications;
              }
            }
          }
        }

        if (!fresh)
          for (uint64_t token : cachedNativeSlowCandidates)
            considerNativeToken(token);

        while (!cachedNativeSelection && cachedNativeReadyValid &&
               !cachedNativeReadyEmpty()) {
          auto ready = cachedNativeReady[firstReady];
          bool signalResume = false;
          size_t index = ready.index;
          auto current =
              fresh ? std::optional{ready}
                    : classifyNativeToken(ready.token, signalResume, index);
          bool live =
              fresh || (index < nativeScanProcessCount &&
                        context->nativePollCandidates.count(ready.token));
          bool same = live && current && current->urgent == ready.urgent &&
                      (ready.urgent ||
                       (current->region == ready.region &&
                        current->rank == ready.rank &&
                        current->insertionSequence == ready.insertionSequence));
          if (!same) {
            popCachedNativeReady(index);
            cachedNativeUrgentCount -= ready.urgent;
            // A reentrant operation may change the wait or its key.
            // Keep it in the poll set and let it compete immediately.
            if (live && context->scheduledProcesses[index].instance) {
              pushCachedNativeSlowCandidate(ready.token);
              if (current)
                considerNativeReady(*current, index);
            }
            continue;
          }
          considerNativeReady(*current, index);
          if (nativeCandidateToken != ready.token)
            break;
          popCachedNativeReady(index);
          cachedNativeUrgentCount -= ready.urgent;
          cachedNativeSelection = ready;
          break;
        }
      }
      // The final phase runs its own processes, including Reactive assertion
      // actions. Abandoned slot updates and strobes cannot arbitrate with them.
      if (!context->schedulerRunningFinals) {
        barrierRegion = nextDueNBABarrierRegionUnlocked(context);
        if (!context->schedulerDrainingReactive)
          barrierRegion =
              std::min(barrierRegion, options.localPendingNBARegion);
        // Active precedes every callback cut. Inactive can follow once
        // generated Active work has drained (4.5). If neither a design
        // task nor an update can compete, consume the winner under this
        // lock, while its readiness and key are still known.
        if ((nativeRegion == TALOS_RT_REGION_ACTIVE ||
             (nativeRegion == TALOS_RT_REGION_INACTIVE &&
              (!options.stopBeforeNBA || !generatedActivePending(context)) &&
              (!deferredEvalIngress || options.stopBeforeNBA))) &&
            barrierRegion > nativeRegion && !options.stopBeforeUnscopedActors &&
            !context->schedulerCohortEnabled &&
            !talos_rt_design_task_may_run(context)) {
          auto &process = context->scheduledProcesses[nativeCandidateIndex];
          if (process.suspendedAOTActorSlot == UINT32_MAX &&
              process.suspendKind != TALOS_RT_SUSPEND_MAILBOX &&
              process.suspendKind != TALOS_RT_SUSPEND_SEMAPHORE &&
              (process.queuedRegion == TALOS_RT_REGION_ACTIVE ||
               (nativeRegion == TALOS_RT_REGION_INACTIVE &&
                (tryResumeAtInactiveBoundary(context, process, barrierRegion) ||
                 (cachedNativeSelection && promoteDelayBatch(process)))))) {
            if (options.nativePlan && runsAsNativeNode(*context, process)) {
              auto status = executeSelectedAOT(
                  context, nativeCandidateIndex,
                  cachedNativeSelection.has_value(), readmitNativeCandidate);
              if (status != TALOS_RT_OK || context->nativeScheduleSingleStep)
                return status;
              continue;
            }
            active = process.instance;
            resuming =
                consumeDescriptorWaitUnlocked(context, nativeCandidateIndex);
          }
        }
        if (!active)
          covergroupStrobePending =
              talos_rt_covergroup_strobes_pending_unlocked(context);
      }
      if (context->nextVPISyncCallback &&
          *context->nextVPISyncCallback <= context->schedulerTime &&
          !context->vpiTimeCallbackActive && !context->schedulerRunningFinals) {
        // IEEE 1800-2023 4.5: once the reactive region set runs, "iteration
        // over the other regions does not resume until these five regions
        // are empty", so the Pre-NBA and Post-NBA points wait for it.
        if (!context->schedulerDrainingReactive) {
          vpiPreNBASyncPending = talos_rt_vpi_sync_due_unlocked(
              context, TALOS_RT_VPI_SYNC_PRE_NBA);
          vpiPostNBASyncPending = talos_rt_vpi_sync_due_unlocked(
              context, TALOS_RT_VPI_SYNC_POST_NBA);
        }
        vpiReadOnlySyncPending = talos_rt_vpi_sync_due_unlocked(
            context, TALOS_RT_VPI_SYNC_READ_ONLY);
      }
    }
    if (active) {
      auto status = executeSelectedDescriptor(
          context, active, nativeCandidateIndex, resuming,
          cachedNativeSelection.has_value(), readmitNativeCandidate);
      if (status != TALOS_RT_OK || context->nativeScheduleSingleStep)
        return status;
      continue;
    }
    bool cachedCandidateExpected =
        cachedNativeSelection &&
        (std::tuple{nativeRegion, nativeRank, nativeInsertionSequence} ==
             std::tuple{uint32_t{0}, uint32_t{0}, uint64_t{0}} ||
         std::tuple{nativeRegion, nativeRank, nativeInsertionSequence} <
             std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}});
    if (cachedNativeSelection && !cachedCandidateExpected &&
        cachedNativeReadyValid) {
      pushCachedNativeReady(*cachedNativeSelection);
      cachedNativeUrgentCount += cachedNativeSelection->urgent;
      cachedNativeSelection.reset();
      nativeCandidateIndex = SIZE_MAX;
      nativeCandidateToken = 0;
      nativeRegion = UINT32_MAX;
      nativeRank = UINT32_MAX;
      nativeInsertionSequence = UINT64_MAX;
    }
    uint32_t maximumRegion = nativeRegion;
    uint32_t maximumRank = nativeRank;
    uint64_t maximumInsertionSequence = nativeInsertionSequence;
    if (std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}} <
        std::tuple{maximumRegion, maximumRank, maximumInsertionSequence}) {
      maximumRegion = barrierRegion;
      maximumRank = 0;
      maximumInsertionSequence = 0;
    }
    const auto covergroupStrobeKey = std::tuple{
        uint32_t{TALOS_RT_REGION_POSTPONED}, uint32_t{0}, uint64_t{0}};
    // IEEE 1800-2023 4.10: Pre-NBA follows Active and Inactive and precedes
    // every NBA update; the read-only synchronization point is Postponed.
    const auto vpiPreNBASyncKey =
        std::tuple{uint32_t{TALOS_RT_REGION_NBA}, uint32_t{0}, uint64_t{0}};
    // 4.4.3.4, 4.5: Post-NBA follows the NBA updates and the Active and
    // Inactive work they cause ("first nonempty region in [Active ...
    // Post-Observed]"), and precedes Observed and the reactive region set.
    // Work below this key runs first: a design task only below it (strictly),
    // a process or NBA barrier at Observed or later only after it.
    const auto vpiPostNBASyncKey = std::tuple{
        uint32_t{TALOS_RT_REGION_OBSERVED}, uint32_t{0}, uint64_t{0}};
    auto limitToKey = [&](bool pending, auto key) {
      if (pending && key < std::tuple{maximumRegion, maximumRank,
                                      maximumInsertionSequence})
        std::tie(maximumRegion, maximumRank, maximumInsertionSequence) = key;
    };
    limitToKey(covergroupStrobePending, covergroupStrobeKey);
    limitToKey(vpiPreNBASyncPending, vpiPreNBASyncKey);
    limitToKey(vpiPostNBASyncPending, vpiPostNBASyncKey);
    limitToKey(vpiReadOnlySyncPending, covergroupStrobeKey);
    bool designProgress = false;
    // Pending generated Active work precedes runtime Inactive work; a
    // coordinator that yielded at a cut waits for runtime work below it.
    // A drain before an NBA commit has the coordinator beneath it: it returns
    // there for the Active work that its own steps made ready. The coordinator
    // runs each such activation before it calls again, so the drain and the
    // coordinator cannot wait for each other. It leaves `#0` activations
    // pending over the call, for which the drain does not return.
    const bool inactiveIsNext =
        std::min(nativeRegion, barrierRegion) >= TALOS_RT_REGION_INACTIVE &&
        (std::min(nativeRegion, barrierRegion) < TALOS_RT_REGION_NBA ||
         talos_rt_design_task_may_run(context) || vpiPreNBASyncPending);
    const bool generatedActiveIsNext =
        options.stopBeforeNBA && inactiveIsNext &&
        !context->schedulerRunningFinals &&
        !context->schedulerDrainingReactive && generatedActivePending(context);
    uint32_t evalCutRegion =
        generatedActiveIsNext   ? uint32_t{TALOS_RT_REGION_INACTIVE}
        : options.stopBeforeNBA ? uint32_t{TALOS_RT_REGION_NBA}
        : coordinatorAwaitsRuntime(context)
            ? context->nativeScheduleCoordinatorYieldRegion
            : uint32_t{TALOS_RT_REGION_INACTIVE};
    if (deferredEvalIngress &&
        std::tuple{maximumRegion, maximumRank, maximumInsertionSequence} >
            std::tuple{evalCutRegion, uint32_t{0}, uint64_t{0}}) {
      maximumRegion = evalCutRegion;
      maximumRank = 0;
      maximumInsertionSequence = 0;
    }
    if (options.stopBeforeNBA && !context->schedulerRunningFinals &&
        maximumRegion >= evalCutRegion) {
      maximumRegion = evalCutRegion;
      maximumRank = 0;
      maximumInsertionSequence = 0;
    }
    talos_rt_status designStatus = TALOS_RT_OK;
    // Without a candidate and a cached ready cohort to retire the poll cannot
    // make progress (two-tier B2 Q2).
    if (options.completeNBABarrier == UINT32_MAX &&
        talos_rt_design_task_may_run(context))
      designStatus = talos_rt_run_one_design_task(
          context, maximumRegion, maximumRank, maximumInsertionSequence,
          &designProgress,
          options.stopBeforeUnscopedActors &&
              options.localPendingNBARegion != UINT32_MAX);
    if (designStatus != TALOS_RT_OK)
      return designStatus;
    if (designProgress) {
      if (cachedNativeSelection && cachedNativeReadyValid) {
        pushCachedNativeReady(*cachedNativeSelection);
        cachedNativeUrgentCount += cachedNativeSelection->urgent;
      }
      talos_rt_status status = recordSlotProgress(context);
      if (status != TALOS_RT_OK)
        return status;
      if (context->nativeScheduleSingleStep)
        return TALOS_RT_OK;
      continue;
    }
    if (context->schedulerDrainingReactive && nativeRegion == UINT32_MAX &&
        barrierRegion == UINT32_MAX) {
      // IEEE 1800-2023 4.5: only an empty Reactive/Re-Inactive/Re-NBA
      // group allows Active (including generated eval ingress) to resume.
      ContextMutexLock lock(context);
      setSchedulerDrainingReactive(context, false);
      continue;
    }
    // A coordinator that yielded at its NBA commit cut (Observed) also waits
    // for a due VPI Pre-NBA point (talos_rt_v1_scheduler_runtime_work_pending).
    const bool vpiPreNBABelowCut =
        vpiPreNBASyncPending &&
        vpiPreNBASyncKey < std::tuple{evalCutRegion, uint32_t{0}, uint64_t{0}};
    if ((deferredEvalIngress ||
         (options.stopBeforeNBA && !context->schedulerRunningFinals)) &&
        nativeRegion >= evalCutRegion && barrierRegion >= evalCutRegion &&
        !vpiPreNBABelowCut) {
      // IEEE 1800-2023 4.4, 4.5, 10.4.2: a generated coordinator includes its
      // NBA drain. Finish current runtime Active work before invoking it, so
      // a clocked testbench still reads the pre-NBA state of that edge.
      if (cachedNativeSelection && cachedNativeReadyValid) {
        pushCachedNativeReady(*cachedNativeSelection);
        cachedNativeUrgentCount += cachedNativeSelection->urgent;
      }
      // A generated eval continuation on the stack, or a checkpoint drain's
      // plan entry, resumes the closure; do not cross the NBA barrier in
      // between (LRM 4.4-4.5, 10.4.2). A due VPI Pre-NBA point precedes the
      // continuation's captured NBA events (4.4.3.3) and runs foreign code:
      // as for a timed callback above, the continuation exports them, and
      // the runtime runs the work and re-enters the plan (run_aot).
      if (generatedActiveIsNext) {
        if (drained)
          *drained = RuntimeDrain::Active;
        if (context->wakeupCheck) [[unlikely]]
          talos_rt_note_return_for_active_unlocked(context);
        return TALOS_RT_OK;
      }
      if (options.stopBeforeNBA && vpiPreNBASyncPending)
        return evalCutHandoffUnlocked(context);
      if (options.returnGeneratedIngress || options.stopBeforeNBA)
        return TALOS_RT_OK;
      ContextMutexLock lock(context);
      const auto *plan = context->nativeSchedulePlan;
      context->nativeScheduleClockIngressPending = false;
      NativeAOTContextScope aotScope(context);
      NativeAOTMutexScope mutexScope(context);
      if (context->signalDiagnosticsEnabled)
        ++context->signalDiagnostics.evalDispatches;
      // The coordinator asks again at each cut. If it waited for the runtime
      // at a cut, this cut is that cut's region (nothing runnable below it),
      // and the runtime has run nothing since, its query over-reported (it
      // cannot see regions or runnability): let it pass that first cut.
      bool firstCut =
          context->nativeScheduleCoordinatorYielded &&
          evalCutRegion >= context->nativeScheduleCoordinatorYieldRegion &&
          context->nativeScheduleCoordinatorYieldProgress ==
              context->schedulerSlotProgress;
      talos_rt_status status = callNativeCoordinatorUnlocked(
          context, plan, coordinatorYieldWordUnlocked(context, firstCut),
          !options.nativePlan);
      if (status == TALOS_RT_TIER_UNAVAILABLE)
        status = resumeAbortedCoordinatorUnlocked(context);
      if (status != TALOS_RT_OK)
        return status;
      continue;
    }
    auto vpiSyncStageReady = [&](bool pending, auto key) {
      return pending &&
             key <= std::tuple{nativeRegion, nativeRank,
                               nativeInsertionSequence} &&
             key <= std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}};
    };
    std::optional<uint32_t> vpiSyncStage;
    if (vpiSyncStageReady(vpiPreNBASyncPending, vpiPreNBASyncKey))
      vpiSyncStage = TALOS_RT_VPI_SYNC_PRE_NBA;
    else if (vpiSyncStageReady(vpiPostNBASyncPending, vpiPostNBASyncKey))
      vpiSyncStage = TALOS_RT_VPI_SYNC_POST_NBA;
    else if (vpiSyncStageReady(vpiReadOnlySyncPending, covergroupStrobeKey))
      vpiSyncStage = TALOS_RT_VPI_SYNC_READ_ONLY;
    if (vpiSyncStage) {
      if (cachedNativeSelection && cachedNativeReadyValid) {
        pushCachedNativeReady(*cachedNativeSelection);
        cachedNativeUrgentCount += cachedNativeSelection->urgent;
      }
      {
        ContextMutexLock lock(context);
        talos_rt_status status = talos_rt_vpi_dispatch_sync_callbacks_unlocked(
            context, *vpiSyncStage);
        if (status != TALOS_RT_OK)
          return status;
      }
      talos_rt_status status = recordSlotProgress(context);
      if (status != TALOS_RT_OK)
        return status;
      if (context->nativeScheduleSingleStep)
        return TALOS_RT_OK;
      continue;
    }
    if (covergroupStrobePending &&
        covergroupStrobeKey <=
            std::tuple{nativeRegion, nativeRank, nativeInsertionSequence} &&
        covergroupStrobeKey <=
            std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}}) {
      if (cachedNativeSelection && cachedNativeReadyValid) {
        pushCachedNativeReady(*cachedNativeSelection);
        cachedNativeUrgentCount += cachedNativeSelection->urgent;
      }
      {
        ContextMutexLock lock(context);
        talos_rt_status status =
            talos_rt_drain_covergroup_strobes_unlocked(context);
        if (status != TALOS_RT_OK)
          return status;
      }
      talos_rt_status status = recordSlotProgress(context);
      if (status != TALOS_RT_OK)
        return status;
      if (context->nativeScheduleSingleStep)
        return TALOS_RT_OK;
      continue;
    }
    talos_rt_process_instance_v1 *selected = nullptr;
    size_t selectedIndex = 0;
    bool selectedResuming = false;
    {
      ContextMutexLock lock(context);
      const size_t processCount = context->scheduledProcesses.size();
      uint32_t selectedRank = UINT32_MAX;
      uint32_t selectedRegion = UINT32_MAX;
      uint64_t selectedInsertionSequence = UINT64_MAX;
      bool scanStateUnchanged =
          processCount == nativeScanProcessCount &&
          context->schedulerEpoch == nativeScanEpoch &&
          context->schedulerSelectionGeneration ==
              nativeScanSelectionGeneration &&
          context->nextProcessInsertionSequence == nativeScanInsertionSequence;
      bool nativeCandidateExpected =
          nativeCandidateIndex != SIZE_MAX &&
          (std::tuple{nativeRegion, nativeRank, nativeInsertionSequence} ==
               std::tuple{uint32_t{0}, uint32_t{0}, uint64_t{0}} ||
           std::tuple{nativeRegion, nativeRank, nativeInsertionSequence} <
               std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}});
      if (scanStateUnchanged && nativeCandidateExpected &&
          nativeCandidateIndex < processCount) {
        ScheduledProcess &candidate =
            context->scheduledProcesses[nativeCandidateIndex];
        bool runnable =
            candidate.instance && candidate.token == nativeCandidateToken &&
            candidate.phase == (context->schedulerRunningFinals ? 1u : 0u) &&
            nativeProcessReady(*context, candidate);
        bool signalResume =
            candidate.signalTriggered ||
            (candidate.signalLatch && candidate.signalLatch->triggered);
        auto key = nativeOrderingKey(*context, candidate, signalResume);
        if (runnable &&
            (candidate.urgent ||
             (key == std::tuple{nativeRegion, nativeRank,
                                nativeInsertionSequence} &&
              key < std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}}))) {
          selected = candidate.instance;
          selectedIndex = nativeCandidateIndex;
          selectedRank = candidate.urgent ? 0 : std::get<1>(key);
          selectedRegion = candidate.urgent ? 0 : std::get<0>(key);
          selectedInsertionSequence = candidate.urgent ? 0 : std::get<2>(key);
        }
      }
      if (!selected && options.completeNBABarrier == UINT32_MAX &&
          (!scanStateUnchanged || nativeCandidateExpected)) {
        if (context->signalDiagnosticsEnabled)
          ++context->signalDiagnostics.fallbackRescans;
        for (size_t step = 0; step < processCount; ++step) {
          size_t index = (context->schedulerCursor + step) % processCount;
          ScheduledProcess &candidate = context->scheduledProcesses[index];
          if (context->signalDiagnosticsEnabled)
            ++context->signalDiagnostics.candidateScans;
          if (!candidate.instance ||
              candidate.phase != (context->schedulerRunningFinals ? 1u : 0u))
            continue;
          bool runnable = nativeProcessReady(*context, candidate);
          if (!runnable)
            continue;
          if (candidate.urgent) {
            selected = candidate.instance;
            selectedIndex = index;
            selectedRank = 0;
            selectedRegion = 0;
            selectedInsertionSequence = 0;
            break;
          }
          bool signalResume =
              candidate.signalTriggered ||
              (candidate.signalLatch && candidate.signalLatch->triggered);
          auto key = nativeOrderingKey(*context, candidate, signalResume);
          if (!(key < std::tuple{barrierRegion, uint32_t{0}, uint64_t{0}}))
            continue;
          if (selected && !(key < std::tuple{selectedRegion, selectedRank,
                                             selectedInsertionSequence}))
            continue;
          selected = candidate.instance;
          selectedIndex = index;
          selectedRank = std::get<1>(key);
          selectedRegion = std::get<0>(key);
          selectedInsertionSequence = std::get<2>(key);
        }
      }
      if (selected) {
        ScheduledProcess &candidate =
            context->scheduledProcesses[selectedIndex];
        bool afterObserved = candidate.postObserved() &&
                             candidate.queuedRegion == TALOS_RT_REGION_OBSERVED;
        // Observed work, such as a clocking block's samples, comes with its
        // clocking block event (IEEE 1800-2023 14.10, 14.13), so a process it
        // wakes runs after that event.
        if (!candidate.urgent && !afterObserved &&
            candidate.queuedRegion == TALOS_RT_REGION_OBSERVED) {
          talos_rt_observed_region_passed_unlocked(context);
          if (candidate.observedResumption == ObservedResumption::End &&
              talos_rt_promote_observed_end_unlocked(
                  context, kNativeLogicalProcessTag | candidate.token))
            clearCachedNativeReady();
        }
        // A Reactive home follows what the same promotion returns to Active.
        if (afterObserved && candidate.homeRegion != TALOS_RT_REGION_ACTIVE) {
          talos_rt_promote_post_observed_resumptions_unlocked(context);
          clearCachedNativeReady();
          continue;
        }
        if ((isInactiveSchedulerRegion(candidate.queuedRegion) ||
             context->schedulerCohortEnabled) &&
            !afterObserved &&
            (options.stopBeforeUnscopedActors ||
             !tryResumeAtInactiveBoundary(context, candidate, barrierRegion))) {
          bool retry = false;
          talos_rt_status status = admitSchedulerRegionUnlocked(
              context, candidate.queuedRegion, retry);
          if (status != TALOS_RT_OK)
            return status;
          if (retry) {
            clearCachedNativeReady();
            continue;
          }
        }
        if (options.stopBeforeUnscopedActors &&
            options.localPendingNBARegion != UINT32_MAX) {
          const auto *scope = context->nativeScopedWrite.get();
          if (!scope || candidate.aotActorSlot == UINT32_MAX ||
              std::binary_search(scope->unscopedActors.begin(),
                                 scope->unscopedActors.end(),
                                 candidate.aotActorSlot))
            // LRM 38.34/4.9.4: export pending captures before unknown foreign
            // effects. Return before consuming a wait, ready bit or source
            // continuation, including the compiled-node execution below.
            return evalCutHandoffUnlocked(context);
        }
        if (candidate.suspendedAOTActorSlot != UINT32_MAX &&
            candidate.callers.empty()) {
          // Restore only the original caller, including after task disable
          // unwinds its stack. Never install a nested task in this slot.
          uint32_t slot = candidate.suspendedAOTActorSlot;
          const auto *plan = context->nativeSchedulePlan;
          if (!plan || slot >= context->nativeScheduleActors.size() ||
              context->nativeScheduleActors[slot] != nullptr ||
              context->nativeScheduleActorTokens[slot] != candidate.token)
            return TALOS_RT_INVALID_LIFECYCLE;
          if (options.nativePlan &&
              findNativeAOTNodeUnlocked(context, slot,
                                        candidate.instance->continuation) ==
                  UINT32_MAX)
            return TALOS_RT_INVALID_CONTINUATION;
          talos_rt_status status = plan->bind(plan->mutable_state, context,
                                              slot, candidate.instance);
          if (status != TALOS_RT_OK)
            return status;
          candidate.aotActorSlot = slot;
          candidate.suspendedAOTActorSlot = UINT32_MAX;
          context->nativeScheduleActors[slot] = candidate.instance;
          context->nativeScheduleActorTokens[slot] = candidate.token;
          context->nativeScheduleActorIndices[slot] = selectedIndex;
          updateNativeAOTContinuationRank(candidate,
                                          candidate.instance->continuation);
        }
        if (candidate.suspendKind == TALOS_RT_SUSPEND_MAILBOX)
          talos_rt_mailbox_wait_grant(context, currentWait(candidate),
                                      kNativeLogicalProcessTag |
                                          candidate.token,
                                      candidate.waitSequence);
        if (candidate.suspendKind == TALOS_RT_SUSPEND_SEMAPHORE) {
          bool acquired = false;
          talos_rt_status status =
              talos_rt_semaphore_wait_acquire(currentWait(candidate), acquired);
          if (status != TALOS_RT_OK) {
            context->schedulerStatus = status;
            return status;
          }
          if (!acquired)
            clearCachedNativeReady();
          if (!acquired)
            continue;
        }
        if (cachedNativeSelection &&
            candidate.token != cachedNativeSelection->token)
          clearCachedNativeReady();
        if (afterObserved) {
          talos_rt_promote_post_observed_resumptions_unlocked(context);
          clearCachedNativeReady();
        }
        if (!context->schedulerRunningFinals &&
            isReactiveSchedulerRegion(candidate.queuedRegion))
          setSchedulerDrainingReactive(context, true);
        if (options.nativePlan && runsAsNativeNode(*context, candidate)) {
          // The executor owns its frame/action ABI. Selection, updates, and
          // subsequent reactivation remain in this loop (1800-2023 4.5).
          talos_rt_status status = executeSelectedAOT(
              context, selectedIndex, cachedNativeSelection.has_value(),
              readmitNativeCandidate);
          if (status != TALOS_RT_OK)
            return status;
          if (context->nativeScheduleSingleStep)
            return TALOS_RT_OK;
          continue;
        }
        selectedResuming = consumeDescriptorWaitUnlocked(context, selectedIndex);
      }
      if (cachedNativeSelection && !selected)
        clearCachedNativeReady();
      if (!selected && !context->schedulerRunningFinals &&
          barrierRegion != UINT32_MAX) {
        if (isInactiveSchedulerRegion(barrierRegion) ||
            context->schedulerCohortEnabled) {
          bool retry = false;
          talos_rt_status status =
              admitSchedulerRegionUnlocked(context, barrierRegion, retry);
          if (status != TALOS_RT_OK)
            return status;
          if (retry) {
            clearCachedNativeReady();
            continue;
          }
        }
        if (isReactiveSchedulerRegion(barrierRegion))
          setSchedulerDrainingReactive(context, true);
        // What generated code has captured since belongs to this barrier too.
        if (barrierRegion == TALOS_RT_REGION_NBA &&
            options.completeNBABarrier == UINT32_MAX) {
          const talos_rt_status status =
              commitGeneratedInOrderUnlocked(context);
          if (status != TALOS_RT_OK)
            return status;
        }
        bool changed = options.generatedNBAChanged;
        bool eventTriggered = false;
        talos_rt_status clockingStatus =
            resolveClockingDriveConflictsUnlocked(context, barrierRegion);
        if (clockingStatus != TALOS_RT_OK)
          return clockingStatus;
        std::vector<talos::designbytecode::NetPublication>
            delayedNetPublications;
        uint64_t delayedNetGroup = UINT64_MAX;
        uint64_t delayedNetDueTime = UINT64_MAX;
        std::shared_ptr<const SAIFCause> delayedNetCause;
        uint64_t powerPublication = UINT64_MAX;
        bool publicationFlushed = false;
        const bool snapshotPublications =
            context->exactEvents && context->exactEvents->snapshotFlush;
        auto flushSnapshots = [&] {
          if (!snapshotPublications)
            return true;
          auto *feature = context->exactEvents.get();
          if (!feature || feature->snapshots.empty())
            return true;
          publicationFlushed = true;
          auto flush = feature->snapshotFlush;
          talos_rt_status status =
              flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
          if (status != TALOS_RT_OK)
            context->schedulerStatus = status;
          return status == TALOS_RT_OK;
        };
        auto flushDelayedNetPublications = [&] {
          SAIFExecutionScope activity(context, delayedNetCause);
          if (powerPublication != UINT64_MAX) {
            context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
            return false;
          }
          if (delayedNetPublications.empty()) {
            delayedNetGroup = UINT64_MAX;
            delayedNetDueTime = UINT64_MAX;
            return flushSnapshots();
          }
          // Detach this complete publication before callbacks can append or
          // cancel queued work. Both power-NBA roots and every delayed net
          // alias have already reached their final canonical values.
          // Cancellation must leave the draining FIFO's indices intact.
          NativeNBAUpdateScope updateScope(*context);
          auto publications = std::move(delayedNetPublications);
          publicationFlushed = true;
          delayedNetPublications.clear();
          delayedNetGroup = UINT64_MAX;
          delayedNetDueTime = UINT64_MAX;
          auto *cache = talos::designbytecode::getNetAliasCache(
              context->designBytecodeImage, context);
          if (!cache || !talos::designbytecode::publishNetBits(
                            context, *cache, publications, changed)) {
            if (context->schedulerStatus == TALOS_RT_OK)
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
            return false;
          }
          if (!cache->delayedSwitchRoots.empty()) {
            if (!flushSnapshots())
              return false;
            if (!talos::designbytecode::passOnDelayedNets(
                    *cache, context, publications, changed)) {
              if (context->schedulerStatus == TALOS_RT_OK)
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return false;
            }
          }
          return flushSnapshots();
        };
        auto prepareDelayedNetBatch = [&](const ScheduledNBA &update) {
          // A flush can append to scheduledNBAs. Do not retain a reference
          // into its storage across a callback-capable boundary.
          auto half = update.powerGuardHalf();
          uint64_t sequence = update.sequence;
          uint64_t netBit = update.inertialNetBit;
          uint64_t group = update.inertialNetGroup;
          uint64_t dueTime = update.dueTime;
          if (powerPublication != UINT64_MAX) {
            if (half == 2 && sequence == powerPublication + 1)
              return true;
            context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
            return false;
          }
          if (netBit == UINT64_MAX)
            return flushDelayedNetPublications();
          if (delayedNetGroup == group && delayedNetDueTime == dueTime &&
              delayedNetCause == update.saifCause)
            return true;
          auto cause = update.saifCause;
          if (delayedNetGroup != UINT64_MAX && !flushDelayedNetPublications())
            return false;
          delayedNetGroup = group;
          delayedNetDueTime = dueTime;
          delayedNetCause = std::move(cause);
          return true;
        };
        // Only disjoint slices supply a collector. Ordinary NBA commits
        // retain the scalar shortcut and publish their own transitions.
        auto applyNative = [&](ScheduledNBA &update, bool *held = nullptr,
                               auto... collect) {
          if constexpr (sizeof...(collect) == 0)
            if (commitPackedScalarNBA(context, update, changed, held))
              return;
          SAIFExecutionScope activity(context, update.saifCause);
          bool powerSnapshot = update.powerGuardHalf() &&
                               snapshotPublications && context->exactEvents &&
                               context->exactEvents->snapshotFlush;
          if (powerSnapshot) {
            if (update.powerGuardHalf() == 1 && context->powerNBAs &&
                context->powerNBAs->conditions.count(update.sequence))
              powerPublication = update.sequence;
            else if (update.powerGuardHalf() == 2)
              powerPublication = UINT64_MAX;
          }
          bool publicationChanged = false;
          bool realSignOnly = false;
          uint64_t oldRealBits = 0;
          uint64_t newRealBits = 0;
          bool anyRealStored = false;
          uint32_t automaticID = 0;
          uint32_t staticID = 0;
          int64_t baseOffset = 0;
          bool automatic =
              decodeNativeAutomatic(update.bitOffset, automaticID, baseOffset);
          NativeAutomaticState *automaticState = nullptr;
          const NativeStaticState *staticState = nullptr;
          if (automatic) {
            auto found = context->nativeAutomaticStates.find(automaticID);
            if (found == context->nativeAutomaticStates.end()) {
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return;
            }
            automaticState = &found->second;
          } else if (decodeNativeStatic(update.bitOffset, staticID,
                                        baseOffset)) {
            const NativeStaticState *state =
                findNativeStaticState(context, staticID);
            if (!state || state->bitOffset > update.planeBitCount ||
                state->bitWidth > update.planeBitCount - state->bitOffset) {
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return;
            }
            staticState = state;
          } else if (!decodeNativeGlobal(update.bitOffset, baseOffset)) {
            context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
            return;
          }
          bool canonical =
              !automatic && context->execution &&
              context->execution->state_bit_count == update.planeBitCount;
          if (update.driver &&
              (automatic || update.managedValue || update.stringValue ||
               ((!canonical || !staticState) &&
                !update.deferDriverResolution))) {
            context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
            return;
          }
          if (canonical &&
              (context->stateValue.size() < (update.planeBitCount + 63) / 64 ||
               context->stateUnknown.size() <
                   (update.planeBitCount + 63) / 64)) {
            context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
            return;
          }
          if (update.managedValue) {
            if (update.bitWidth != 64 || baseOffset < 0 ||
                (static_cast<uint64_t>(baseOffset) & 63) != 0 ||
                update.value.size() != sizeof(talos_rt_managed_word_v1) ||
                update.unknown.size() != 0 ||
                (update.rootedManaged &&
                 talos_rt_managed_object_context(update.rootedManaged) !=
                     context)) {
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return;
            }
            talos_rt_object_v1 *previous = nullptr;
            uint64_t byteOffset = static_cast<uint64_t>(baseOffset) / 8;
            if (automatic) {
              if (automaticState->managedRootRegistered) {
                if (baseOffset != 0) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                previous = automaticState->managedValue;
                automaticState->managedValue = update.rootedManaged;
              } else {
                if (byteOffset > automaticState->value.size() ||
                    sizeof(talos_rt_managed_word_v1) >
                        automaticState->value.size() - byteOffset ||
                    std::find(automaticState->managedRootByteOffsets.begin(),
                              automaticState->managedRootByteOffsets.end(),
                              byteOffset) ==
                        automaticState->managedRootByteOffsets.end()) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                talos_rt_managed_word_v1 previousWord = 0;
                std::memcpy(&previousWord,
                            automaticState->value.data() + byteOffset,
                            sizeof(previousWord));
                previous = talos_rt_object_from_managed_word(previousWord);
                talos_rt_managed_word_v1 replacementWord =
                    talos_rt_managed_word_from_object(update.rootedManaged);
                std::memcpy(automaticState->value.data() + byteOffset,
                            &replacementWord, sizeof(replacementWord));
              }
            } else {
              uint64_t planeBit = staticState
                                      ? staticState->bitOffset +
                                            static_cast<uint64_t>(baseOffset)
                                      : static_cast<uint64_t>(baseOffset);
              if ((planeBit & 63) != 0 || planeBit >= update.planeBitCount ||
                  update.planeBitCount - planeBit < 64) {
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                return;
              }
              talos_rt_managed_word_v1 replacementWord =
                  talos_rt_managed_word_from_object(update.rootedManaged);
              talos_rt_managed_word_v1 previousWord = 0;
              if (canonical) {
                if (planeBit / 64 >= context->stateValue.size()) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                // IEEE 1800-2023 10.6.1, 10.6.2: a procedural continuous
                // assignment or force holds the whole handle; this update
                // changes nothing until it is deassigned or released.
                if (nativeMaskIntersectsRange(context->forceMask, planeBit,
                                              64) ||
                    nativeMaskIntersectsRange(context->assignMask, planeBit,
                                              64))
                  return;
                previousWord = context->stateValue[planeBit / 64];
                context->stateValue[planeBit / 64] = replacementWord;
                // As for a packed update, an image the generated code reads
                // that is not the canonical plane (the generic scheduler's)
                // receives the commit too.
                if (update.valuePlane &&
                    update.valuePlane !=
                        reinterpret_cast<uint8_t *>(context->stateValue.data()))
                  std::memcpy(update.valuePlane + planeBit / 8,
                              &replacementWord, sizeof(replacementWord));
                if (!storeNativeScheduleStateUnlocked(context, planeBit, 64,
                                                      replacementWord, 0)) {
                  context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
                  return;
                }
              } else {
                if (!update.valuePlane) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                std::memcpy(&previousWord, update.valuePlane + planeBit / 8,
                            sizeof(previousWord));
                std::memcpy(update.valuePlane + planeBit / 8, &replacementWord,
                            sizeof(replacementWord));
              }
              previous = talos_rt_object_from_managed_word(previousWord);
            }
            if (previous != update.rootedManaged) {
              changed = true;
              publicationChanged = true;
              if (!talos_rt_publish_signal_occurrence_unlocked(
                      context, update.bitOffset, 64, TALOS_RT_SIGNAL_CHANGE))
                return;
              talos_rt_invalidate_signal_snapshots_unlocked(
                  context, update.bitOffset, 64);
              if (!talos_rt_notify_observer_signal_unlocked(
                      context, update.bitOffset, 64))
                return;
            }
            return;
          }
          bool equalStringContents = false;
          if (update.stringValue) {
            if (update.bitWidth != 64 || baseOffset < 0 ||
                (static_cast<uint64_t>(baseOffset) & 63) != 0 ||
                talos_rt_validate_string(context, update.rootedString) !=
                    TALOS_RT_OK) {
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return;
            }
            talos_rt_string_v1 previous = 0;
            uint64_t byteOffset = static_cast<uint64_t>(baseOffset) / 8;
            if (automatic) {
              if (automaticState->managedRootRegistered) {
                if (baseOffset != 0) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                previous = talos_rt_managed_word_from_object(
                    automaticState->managedValue);
              } else if (byteOffset > automaticState->value.size() ||
                         sizeof(previous) >
                             automaticState->value.size() - byteOffset) {
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                return;
              } else {
                std::memcpy(&previous,
                            automaticState->value.data() + byteOffset,
                            sizeof(previous));
              }
            } else {
              uint64_t planeBit = staticState
                                      ? staticState->bitOffset +
                                            static_cast<uint64_t>(baseOffset)
                                      : static_cast<uint64_t>(baseOffset);
              if ((planeBit & 63) != 0) {
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                return;
              }
              if (canonical) {
                if (planeBit / 64 >= context->stateValue.size()) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                previous = context->stateValue[planeBit / 64];
              } else {
                uint64_t globalByte = planeBit / 8;
                uint64_t globalBytes = (update.planeBitCount + 7) / 8;
                if (!update.valuePlane || globalByte > globalBytes ||
                    sizeof(previous) > globalBytes - globalByte) {
                  context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                  return;
                }
                std::memcpy(&previous, update.valuePlane + globalByte,
                            sizeof(previous));
              }
            }
            if (talos_rt_validate_string(context, previous) != TALOS_RT_OK) {
              context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
              return;
            }
            equalStringContents =
                talos_rt_v1_string_compare(previous, update.rootedString) == 0;
          }
          uint64_t packedPlaneBit = 0;
          bool canonicalPacked =
              canonical && !automatic && !update.stringValue &&
              baseOffset >= 0 &&
              (update.inlinePacked ||
               update.value.size() == (update.bitWidth + 7) / 8);
          if (canonicalPacked) {
            if (staticState)
              canonicalPacked =
                  static_cast<uint64_t>(baseOffset) <= staticState->bitWidth &&
                  update.bitWidth <=
                      staticState->bitWidth - static_cast<uint64_t>(baseOffset);
            packedPlaneBit = staticState ? staticState->bitOffset +
                                               static_cast<uint64_t>(baseOffset)
                                         : static_cast<uint64_t>(baseOffset);
            canonicalPacked &=
                packedPlaneBit <= update.planeBitCount &&
                update.bitWidth <= update.planeBitCount - packedPlaneBit;
          }
          canonicalPacked &=
              !nativeMaskIntersectsRange(context->forceMask, packedPlaneBit,
                                         update.bitWidth) &&
              !nativeMaskIntersectsRange(context->assignMask, packedPlaneBit,
                                         update.bitWidth);
          bool sharedPacked =
              canonicalPacked && sharesPackedNBAImage(context, update);
          if constexpr (sizeof...(collect) == 0) {
            // When nothing watches a wide storage, commit exact bits directly
            // without transition masks, real comparison, or observer calls.
            if (!update.inlinePacked && canonicalPacked) [[unlikely]] {
              if (tryCommitUnwatchedWideNBA(context, update, staticState,
                                            staticID, packedPlaneBit,
                                            sharedPacked, powerSnapshot,
                                            changed))
                return;
            }
          }
          if (sharedPacked &&
              unchangedSharedPackedNBA(context, update, packedPlaneBit)) {
            if ((update.realWidth == 0 && update.realSpanCount == 0) ||
                !mayWakeUnchangedRealNBA(update))
              return;
          }
          PackedSignalTransitionBuffer transitions(update.bitWidth);
          if (canonicalPacked) {
            auto *canonicalValue =
                reinterpret_cast<uint8_t *>(context->stateValue.data());
            auto *canonicalUnknown =
                reinterpret_cast<uint8_t *>(context->stateUnknown.data());
            // A native driver may have been initialized directly. Bytecode
            // NBAs with no issuing plane commit to the private image.
            const uint8_t *previousValue = update.driver && update.valuePlane
                                               ? update.valuePlane
                                               : canonicalValue;
            const uint8_t *previousUnknown =
                update.driver && update.valuePlane ? update.unknownPlane
                                                   : canonicalUnknown;
            bool valueChanged = false;
            // One NBA remains one ordered publication. Move its packed planes
            // in words, retaining old X/Z bits until knownness bookkeeping has
            // consumed them. No observer runs between the chunks (4.6, 10.4.2).
            for (uint64_t source = 0; source < update.bitWidth;) {
              uint64_t width = std::min<uint64_t>(64, update.bitWidth - source);
              uint64_t destination = packedPlaneBit + source;
              uint64_t oldValue =
                  loadPackedBytes(previousValue, destination, width);
              uint64_t oldUnknown =
                  loadPackedBytes(previousUnknown, destination, width);
              uint64_t newValue =
                  update.inlinePacked
                      ? update.inlineValue
                      : loadPackedBytes(update.value.data(), source, width);
              uint64_t newUnknown =
                  update.inlinePacked ? update.inlineUnknown
                  : update.unknown.empty()
                      ? 0
                      : loadPackedBytes(update.unknown.data(), source, width);
              uint64_t widthMask = packedWidthMask(width);
              uint64_t changedBits =
                  ((oldValue ^ newValue) | (oldUnknown ^ newUnknown)) &
                  widthMask;
              if (source == 0) {
                oldRealBits = oldValue;
                newRealBits = newValue;
              }
              if (sharedPacked && !changedBits) {
                // The transition masks start at zero. Every mirror already
                // contains this word, including both four-state planes.
                source += width;
                continue;
              }
              uint64_t oldZero = ~oldUnknown & ~oldValue & widthMask;
              uint64_t oldOne = ~oldUnknown & oldValue & widthMask;
              uint64_t newZero = ~newUnknown & ~newValue & widthMask;
              uint64_t newOne = ~newUnknown & newValue & widthMask;
              uint64_t posedge = (oldZero & ~newZero) | (oldUnknown & newOne);
              uint64_t negedge = (oldOne & ~newOne) | (oldUnknown & newZero);
              storePackedBytes(transitions.changed(), source, width,
                               changedBits);
              storePackedBytes(transitions.bitsChanged(), source, width,
                               oldOne ^ newOne);
              storePackedBytes(transitions.posedge(), source, width, posedge);
              storePackedBytes(transitions.negedge(), source, width, negedge);
              std::optional<uint64_t> nativeOldUnknown =
                  generatedOldUnknown(context, previousUnknown, oldUnknown,
                                      update.unknownPlane, destination, width);
              if (!sharedPacked) {
                if (update.valuePlane && update.valuePlane != canonicalValue)
                  storePackedBytes(update.valuePlane, destination, width,
                                   newValue);
                if (update.unknownPlane &&
                    update.unknownPlane != canonicalUnknown)
                  storePackedBytes(update.unknownPlane, destination, width,
                                   newUnknown);
                storePackedBytes(canonicalValue, destination, width, newValue);
                storePackedBytes(canonicalUnknown, destination, width,
                                 newUnknown);
              }
              if (!storeNativeScheduleStateUnlocked(context, destination, width,
                                                    newValue, newUnknown,
                                                    nativeOldUnknown)) {
                context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
                return;
              }
              valueChanged |= changedBits != 0;
              if (update.inertialNetBit != UINT64_MAX || powerSnapshot)
                while (changedBits) {
                  unsigned bit = __builtin_ctzll(changedBits);
                  uint64_t mask = uint64_t{1} << bit;
                  delayedNetPublications.push_back(
                      {destination + bit, (oldValue & mask) != 0,
                       (oldUnknown & mask) != 0, (newValue & mask) != 0,
                       (newUnknown & mask) != 0});
                  changedBits &= changedBits - 1;
                }
              source += width;
            }
            publicationChanged =
                update.realWidth != 0
                    ? !equalInertialBits(oldRealBits, newRealBits,
                                         update.realWidth)
                    : valueChanged;
            if (update.realWidth != 0 && publicationChanged)
              realSignOnly = oldRealBits != newRealBits &&
                             realBitsBothZero(oldRealBits, newRealBits,
                                              update.realWidth);
            if (!update.driver)
              changed |= publicationChanged;
          } else {
            for (uint64_t bit = 0; bit < update.bitWidth; ++bit) {
              uint64_t sourceByte = bit / 8;
              uint8_t sourceMask = static_cast<uint8_t>(1u << (bit % 8));
              if (!update.inlinePacked &&
                  (sourceByte >= update.value.size() ||
                   (!update.unknown.empty() &&
                    sourceByte >= update.unknown.size()))) {
                context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
                return;
              }
              int64_t coordinate = 0;
              if (!addHandleOffset(baseOffset, bit, coordinate) ||
                  coordinate < 0)
                continue;
              uint64_t localBit = static_cast<uint64_t>(coordinate);
              if (automatic) {
                if (localBit >= automaticState->bitWidth)
                  continue;
              } else if (staticState) {
                if (localBit >= staticState->bitWidth)
                  continue;
              } else if (localBit >= update.planeBitCount) {
                continue;
              }
              uint64_t planeBit =
                  staticState ? staticState->bitOffset + localBit : localBit;
              uint64_t canonicalMask = uint64_t{1} << (planeBit % 64);
              bool forced =
                  planeBit / 64 < context->forceMask.size() &&
                  (context->forceMask[planeBit / 64] & canonicalMask) != 0;
              bool assigned =
                  planeBit / 64 < context->assignMask.size() &&
                  (context->assignMask[planeBit / 64] & canonicalMask) != 0;
              if (canonical && (forced || assigned)) {
                // IEEE 1800-2023 10.6/10.4.2 and IEEE 1801-2018 6.50:
                // retain the actual held bits in this consumed entry's event
                // payload. Later conditions, samplers and FSM coverage need
                // its complete applied value even if a callback writes the
                // source again. Unmasked updates keep their original capture.
                bool heldValue =
                    (context->stateValue[planeBit / 64] & canonicalMask) != 0;
                bool heldUnknown =
                    (context->stateUnknown[planeBit / 64] & canonicalMask) != 0;
                if (update.inlinePacked) {
                  uint64_t mask = uint64_t{1} << bit;
                  update.inlineValue = heldValue ? update.inlineValue | mask
                                                 : update.inlineValue & ~mask;
                  update.inlineUnknown = heldUnknown
                                             ? update.inlineUnknown | mask
                                             : update.inlineUnknown & ~mask;
                } else {
                  setByteBit(update.value.data(), bit, heldValue);
                  if (heldUnknown && update.unknown.empty())
                    update.unknown.resize(update.value.size(), 0);
                  if (!update.unknown.empty())
                    setByteBit(update.unknown.data(), bit, heldUnknown);
                }
                continue;
              }
              uint64_t storageBit = automatic ? localBit : planeBit;
              uint64_t destinationByte = storageBit / 8;
              uint8_t destinationMask =
                  static_cast<uint8_t>(1u << (storageBit % 8));
              auto read = [&](uint8_t *globalPlane, bool unknown) {
                if (automatic) {
                  const std::vector<uint8_t> &plane =
                      unknown ? automaticState->unknown : automaticState->value;
                  return !plane.empty() &&
                         (plane[destinationByte] & destinationMask) != 0;
                }
                if (canonical && !(update.driver && update.valuePlane)) {
                  const auto &plane =
                      unknown ? context->stateUnknown : context->stateValue;
                  return ((plane[planeBit / 64] >> (planeBit % 64)) & 1) != 0;
                }
                return globalPlane &&
                       (globalPlane[destinationByte] & destinationMask) != 0;
              };
              bool oldValue = read(update.valuePlane, false);
              bool oldUnknown = read(update.unknownPlane, true);
              bool newValue =
                  update.inlinePacked
                      ? ((update.inlineValue >> bit) & uint64_t{1}) != 0
                      : (update.value[sourceByte] & sourceMask) != 0;
              bool newUnknown =
                  update.inlinePacked
                      ? ((update.inlineUnknown >> bit) & uint64_t{1}) != 0
                      : !update.unknown.empty() &&
                            (update.unknown[sourceByte] & sourceMask) != 0;
              if (update.realWidth != 0 && bit < 64) {
                oldRealBits |= static_cast<uint64_t>(oldValue) << bit;
                newRealBits |= static_cast<uint64_t>(newValue) << bit;
                anyRealStored = true;
              }
              auto apply = [&](uint8_t *globalPlane, bool unknown, bool value) {
                uint8_t *plane = globalPlane;
                if (automatic) {
                  std::vector<uint8_t> &storage =
                      unknown ? automaticState->unknown : automaticState->value;
                  if (storage.empty())
                    return;
                  plane = storage.data();
                }
                if (plane) {
                  uint8_t old = plane[destinationByte];
                  uint8_t next =
                      value ? old | destinationMask
                            : old & static_cast<uint8_t>(~destinationMask);
                  plane[destinationByte] = next;
                }
                if (canonical) {
                  auto &storage =
                      unknown ? context->stateUnknown : context->stateValue;
                  uint64_t mask = uint64_t{1} << (planeBit % 64);
                  auto limb = storage[planeBit / 64];
                  limb = value ? limb | mask : limb & ~mask;
                }
              };
              std::optional<uint64_t> nativeOldUnknown;
              if (canonical)
                nativeOldUnknown = generatedOldUnknown(
                    context,
                    update.driver && update.valuePlane
                        ? update.unknownPlane
                        : reinterpret_cast<const uint8_t *>(
                              context->stateUnknown.data()),
                    oldUnknown ? 1 : 0, update.unknownPlane, planeBit, 1);
              apply(update.valuePlane, false, newValue);
              apply(update.unknownPlane, true, newUnknown);
              if (!automatic && !canonical)
                markNativeUnknownBitsUnlocked(context, planeBit, 1,
                                              newUnknown ? 1 : 0);
              if (canonical && !storeNativeScheduleStateUnlocked(
                                   context, planeBit, 1, newValue ? 1 : 0,
                                   newUnknown ? 1 : 0, nativeOldUnknown)) {
                context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
                return;
              }
              uint32_t edges =
                  transitionEdges(oldValue, oldUnknown, newValue, newUnknown);
              if (edges != 0 && !equalStringContents) {
                if (!update.driver && update.realWidth == 0)
                  changed = true;
                publicationChanged = true;
                transitions.record(bit, edges,
                                   (oldValue && !oldUnknown) !=
                                       (newValue && !newUnknown));
                if (update.inertialNetBit != UINT64_MAX || powerSnapshot)
                  delayedNetPublications.push_back(
                      {planeBit, oldValue, oldUnknown, newValue, newUnknown});
              }
            }
            if (update.realWidth != 0) {
              publicationChanged =
                  anyRealStored &&
                  !equalInertialBits(oldRealBits, newRealBits,
                                     update.realWidth);
              if (publicationChanged)
                realSignOnly = oldRealBits != newRealBits &&
                               realBitsBothZero(oldRealBits, newRealBits,
                                                update.realWidth);
              if (!update.driver)
                changed |= publicationChanged;
            }
          }
          if constexpr (sizeof...(collect)) {
            if (update.realSpanCount != 0) [[unlikely]]
              (void)finishNativeRealSpanNBAUnlocked(
                  context, update, canonicalPacked, powerSnapshot, transitions,
                  changed, publicationChanged, /*collectOnly=*/true);
            if (publicationChanged &&
                (!update.driver || update.publishDriverTransition ||
                 !update.deferDriverResolution))
              (collect(transitions, realSignOnly), ...);
            return;
          }
          if (update.realSpanCount != 0) [[unlikely]] {
            if (!finishNativeRealSpanNBAUnlocked(
                    context, update, canonicalPacked, powerSnapshot,
                    transitions, changed, publicationChanged,
                    /*collectOnly=*/false))
              return;
          } else if (publicationChanged &&
                     (!update.driver || update.publishDriverTransition)) {
            // One collapsed simulated net can occupy several logical state
            // ranges. Commit all of its same-time inertial publications before
            // evaluating any observer so no callback can see a half-updated
            // alias set.
            if (update.inertialNetBit != UINT64_MAX || powerSnapshot)
              return;
            if (update.realWidth != 0) {
              publishRealChange(context, update, realSignOnly);
              return;
            }
            uint64_t sequence = 0;
            const uint8_t *publishedValue =
                update.inlinePacked
                    ? reinterpret_cast<const uint8_t *>(&update.inlineValue)
                    : update.value.data();
            const uint8_t *publishedUnknown =
                update.inlinePacked
                    ? reinterpret_cast<const uint8_t *>(&update.inlineUnknown)
                : update.unknown.empty() ? nullptr
                                         : update.unknown.data();
            if (!talos_rt_publish_signal_transition_batch_unlocked(
                    context, update.bitOffset, update.bitWidth,
                    transitions.changed(), transitions.posedge(),
                    transitions.negedge(), 0, &sequence, nullptr, nullptr,
                    publishedValue, publishedUnknown,
                    transitions.bitsChanged()))
              return;
            talos_rt_invalidate_signal_snapshots_unlocked(
                context, update.bitOffset, update.bitWidth);
            if (talos_rt_keeps_signal_snapshots(context)) {
              for (uint64_t bit = 0; bit != update.bitWidth; ++bit) {
                if (!byteBit(transitions.changed(), bit) ||
                    bit > static_cast<uint64_t>(INT64_MAX))
                  continue;
                uint64_t eventHandle = nativeHandleOffset(
                    update.bitOffset, static_cast<int64_t>(bit));
                if (eventHandle == UINT64_MAX)
                  continue;
                bool finalValue =
                    update.inlinePacked
                        ? ((update.inlineValue >> bit) & uint64_t{1}) != 0
                        : byteBit(update.value.data(), bit);
                bool finalUnknown =
                    update.inlinePacked
                        ? ((update.inlineUnknown >> bit) & uint64_t{1}) != 0
                        : !update.unknown.empty() &&
                              byteBit(update.unknown.data(), bit);
                context->signalValueSnapshots[eventHandle] = {
                    sequence, finalValue, finalUnknown};
              }
            }
            if (!talos_rt_notify_observer_signal_unlocked(
                    context, update.bitOffset, update.bitWidth))
              return;
          }
          if ((publicationChanged || update.forceDriverResolution) &&
              update.driver && !update.deferDriverResolution) {
            __int128 first = std::max<__int128>(baseOffset, 0);
            __int128 last = std::min<__int128>(
                static_cast<__int128>(baseOffset) + update.bitWidth,
                staticState->bitWidth);
            if (first < last) {
              uint64_t begin =
                  staticState->bitOffset + static_cast<uint64_t>(first);
              uint64_t end =
                  staticState->bitOffset + static_cast<uint64_t>(last);
              bool resolvedChanged = false;
              // Immediate native peers write the bound planes, regardless
              // of which kind of scheduled driver update matured.
              if (!talos::designbytecode::resolveDrivenNets(
                      context->designBytecodeImage, context,
                      static_cast<int64_t>(begin), static_cast<int64_t>(end),
                      resolvedChanged,
                      /*useNativeState=*/context->nativeStateValue !=
                          nullptr)) {
                context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
                return;
              }
              changed |= resolvedChanged;
            }
          }
        };
        auto completeInertial = [&](const ScheduledNBA &update) {
          if (update.inertialNetBit != UINT64_MAX) {
            auto pending =
                context->inertialNetPending.find(update.inertialNetBit);
            if (pending != context->inertialNetPending.end() &&
                pending->second.value == (update.inlineValue != 0) &&
                pending->second.unknown == (update.inlineUnknown != 0) &&
                pending->second.chargeDecay == update.inertialNetChargeDecay) {
              if (!pending->second.switchView.empty())
                context->switchNetViews[update.inertialNetGroup] =
                    std::move(pending->second.switchView);
              else if (pending->second.switchStrengths)
                context->heldSwitchStrengths[update.inertialNetGroup] =
                    pending->second.switchStrengths;
              context->inertialNetPending.erase(pending);
            }
          }
          if (update.inertialSite.codeUnit == UINT64_MAX)
            return;
          if (update.commitGuard == NBACommitGuard::InertialPath) {
            if (update.inertialPathStrengthPair) {
              auto pending = context->inertialStrengthPathPending.find(
                  update.inertialSite);
              if (pending != context->inertialStrengthPathPending.end() &&
                  update.inertialPathBit < pending->second.width) {
                size_t index = static_cast<size_t>(update.inertialPathBit);
                if (pending->second.pulseControlled) {
                  auto &live = pending->second.liveSequences[index];
                  live.erase(
                      std::remove(live.begin(), live.end(), update.sequence),
                      live.end());
                }
                if (update.inertialPathStrengthFinal &&
                    pending->second.highSequence[index] == update.sequence) {
                  pending->second.valid[index] = 0;
                  pending->second.scheduledDueTime[index] = 0;
                  pending->second.lowSequence[index] = 0;
                  pending->second.highSequence[index] = 0;
                }
              }
              return;
            }
            auto pending =
                context->inertialPathPending.find(update.inertialSite);
            if (pending != context->inertialPathPending.end() &&
                update.inertialPathBit < pending->second.width) {
              size_t index = static_cast<size_t>(update.inertialPathBit);
              if (index < pending->second.liveSequences.size() &&
                  !pending->second.liveSequences[index].empty()) {
                auto &live = pending->second.liveSequences[index];
                live.erase(
                    std::remove(live.begin(), live.end(), update.sequence),
                    live.end());
              }
              if (pending->second.scheduledSequence[index] == update.sequence) {
                pending->second.valid[index] = 0;
                pending->second.delayed[index] = 0;
                pending->second.scheduledDueTime[index] = 0;
                pending->second.scheduledSequence[index] = 0;
              }
            }
            return;
          }
          auto pending =
              context->inertialDriverPending.find(update.inertialSite);
          if (pending == context->inertialDriverPending.end())
            return;
          if (pending->second.remaining <= 1)
            context->inertialDriverPending.erase(pending);
          else
            --pending->second.remaining;
        };
        auto planeBit = [](const auto &plane, uint64_t bit) {
          return bit / 64 < plane.size() &&
                 ((plane[bit / 64] >> (bit % 64)) & 1) != 0;
        };
        auto applyDesign = [&](const ScheduledDesignNBA &update) {
          SAIFExecutionScope activity(context, update.saifCause);
          if (update.handleKind != TALOS_RT_DESCRIPTOR_STORAGE)
            return false;
          bool publicationChanged = false;
          uint64_t publicationBegin = UINT64_MAX;
          uint64_t publicationEnd = 0;
          uint64_t oldRealBits = 0;
          uint64_t newRealBits = 0;
          bool anyRealStored = false;
          const bool hasDesignRealSpans = update.realSpanCount != 0;
          uint64_t available =
              context->execution ? context->execution->state_bit_count : 0;
          PackedSignalTransitionBuffer transitions(update.bitWidth);
          bool equalStringContents = false;
          if (update.stringValue) {
            if (update.bitWidth != 64 || update.start < update.begin ||
                update.start < 0 || (update.start & 63) != 0 ||
                update.end < update.start || update.end - update.start < 64 ||
                static_cast<uint64_t>(update.start) > available ||
                64 > available - static_cast<uint64_t>(update.start) ||
                talos_rt_validate_string(context, update.rootedString) !=
                    TALOS_RT_OK)
              return false;
            talos_rt_string_v1 previous =
                context->stateValue[static_cast<uint64_t>(update.start) / 64];
            if (talos_rt_validate_string(context, previous) != TALOS_RT_OK)
              return false;
            equalStringContents =
                talos_rt_v1_string_compare(previous, update.rootedString) == 0;
          }
          for (uint64_t bit = 0; bit != update.bitWidth; ++bit) {
            if (bit > uint64_t{INT64_MAX} ||
                update.start > INT64_MAX - static_cast<int64_t>(bit))
              continue;
            int64_t coordinate = update.start + static_cast<int64_t>(bit);
            if (coordinate < update.begin || coordinate >= update.end ||
                coordinate < 0)
              continue;
            uint64_t destination = static_cast<uint64_t>(coordinate);
            if (destination >= available)
              return false;
            uint64_t limb = destination / 64;
            uint64_t mask = uint64_t{1} << (destination % 64);
            bool forced = destination / 64 < context->forceMask.size() &&
                          (context->forceMask[destination / 64] & mask) != 0;
            bool assigned = destination / 64 < context->assignMask.size() &&
                            (context->assignMask[destination / 64] & mask) != 0;
            if (forced || assigned)
              continue;
            bool oldValue = (context->stateValue[limb] & mask) != 0;
            bool oldUnknown = (context->stateUnknown[limb] & mask) != 0;
            bool newValue = planeBit(update.value, bit);
            bool newUnknown = planeBit(update.unknown, bit);
            if (update.realWidth != 0 && bit < 64) {
              oldRealBits |= static_cast<uint64_t>(oldValue) << bit;
              newRealBits |= static_cast<uint64_t>(newValue) << bit;
              anyRealStored = true;
            }
            if (update.realWidth == 0 && !hasDesignRealSpans)
              publicationChanged |=
                  !equalStringContents &&
                  (oldValue != newValue || oldUnknown != newUnknown);
            publicationBegin = std::min(publicationBegin, destination);
            publicationEnd = std::max(publicationEnd, destination + 1);
            auto apply = [&](auto &plane, bool value) {
              uint64_t old = plane[limb];
              uint64_t next = value ? old | mask : old & ~mask;
              if (update.realWidth == 0 && !hasDesignRealSpans)
                changed |= !equalStringContents && old != next;
              plane[limb] = next;
            };
            apply(context->stateValue, newValue);
            apply(context->stateUnknown, newUnknown);
            if (!storeNativeScheduleStateUnlocked(context, destination, 1,
                                                  newValue ? 1 : 0,
                                                  newUnknown ? 1 : 0))
              return false;
            uint32_t edges =
                transitionEdges(oldValue, oldUnknown, newValue, newUnknown);
            if (edges != 0 && !equalStringContents && update.realWidth == 0) {
              transitions.record(bit, edges,
                                 (oldValue && !oldUnknown) !=
                                     (newValue && !newUnknown));
            }
          }
          if (hasDesignRealSpans) [[unlikely]]
            return finishDesignRealSpanNBAUnlocked(
                context, update, available, publicationBegin, publicationEnd,
                transitions, changed);
          if (update.realWidth != 0) {
            publicationChanged =
                anyRealStored &&
                !equalInertialBits(oldRealBits, newRealBits, update.realWidth);
            changed |= publicationChanged;
          }
          if (publicationChanged) {
            uint64_t publicationWidth = publicationEnd - publicationBegin;
            if (update.realWidth != 0) {
              if (oldRealBits != newRealBits &&
                  realBitsBothZero(oldRealBits, newRealBits,
                                   update.realWidth))
                return talos_rt_publish_real_sign_change_unlocked(
                    context, publicationBegin, publicationWidth);
              if (!talos_rt_publish_signal_occurrence_unlocked(
                      context, publicationBegin, publicationWidth,
                      TALOS_RT_SIGNAL_CHANGE))
                return false;
              talos_rt_invalidate_signal_snapshots_unlocked(
                  context, publicationBegin, publicationWidth);
              if (!talos_rt_notify_observer_signal_unlocked(
                      context, publicationBegin, publicationWidth))
                return false;
              if (++context->schedulerEpoch == 0)
                context->schedulerEpoch = 1;
              return true;
            }
            uint64_t edgeBitOffset = static_cast<uint64_t>(
                static_cast<__int128>(publicationBegin) - update.start);
            uint64_t sequence = 0;
            if (!talos_rt_publish_signal_transition_batch_unlocked(
                    context, publicationBegin, publicationWidth,
                    transitions.changed(), transitions.posedge(),
                    transitions.negedge(), edgeBitOffset, &sequence, nullptr,
                    nullptr, nullptr, nullptr, transitions.bitsChanged()))
              return false;
            talos_rt_invalidate_signal_snapshots_unlocked(
                context, publicationBegin, publicationWidth);
            if (talos_rt_keeps_signal_snapshots(context)) {
              for (uint64_t bit = 0; bit != publicationWidth; ++bit) {
                uint64_t sourceBit = edgeBitOffset + bit;
                if (!byteBit(transitions.changed(), sourceBit))
                  continue;
                uint64_t destination = publicationBegin + bit;
                uint64_t mask = uint64_t{1} << (destination % 64);
                context->signalValueSnapshots[destination] = {
                    sequence,
                    (context->stateValue[destination / 64] & mask) != 0,
                    (context->stateUnknown[destination / 64] & mask) != 0};
              }
            }
            if (publicationBegin < publicationEnd &&
                !talos_rt_notify_observer_signal_unlocked(
                    context, publicationBegin, publicationWidth))
              return false;
          }
          return true;
        };
        // Native NBA entries are appended in global execution-sequence order.
        // Purely digital native designs therefore need neither the generic
        // four-queue merge nor one vector erase per committed assignment.
        // Compact future/other-region entries once after draining this
        // barrier; this changes the common case from quadratic to linear work.
        talos_rt_status staticNBAStatus = TALOS_RT_OK;
        if (options.completeNBABarrier == UINT32_MAX)
          staticNBAStatus = commitStaticNBAAccumulatorsUnlocked(
              context, barrierRegion, changed);
        if (staticNBAStatus != TALOS_RT_OK)
          return staticNBAStatus;
        if (context->scheduledManagedNBAs.empty() &&
            context->scheduledDesignNBAs.empty() &&
            context->scheduledDesignEvents.empty() &&
            (!talos_rt_replaceable_events(context) ||
             talos_rt_replaceable_events(context)->calendar.empty()) &&
            context->scheduledPassSwitchEvents.empty() &&
            context->scheduledInertialPathNBAs.empty() &&
            !snapshotPublications) {
          size_t retained = 0;
          size_t index = 0;
          if (options.completeNBABarrier != UINT32_MAX &&
              !context->scheduledNBAs.empty() &&
              !context->nativeScheduleNBARootCount) {
            while (index < context->scheduledNBAs.size()) {
              bool knownnessChange;
              index = replayPackedFIFOPrefixUnlocked(
                  context, barrierRegion, index, changed, knownnessChange);
              if (context->schedulerStatus != TALOS_RT_OK)
                return context->schedulerStatus;
              if (!knownnessChange)
                break;
              // This is a plain static record at its original FIFO position.
              // Let its normal commit invalidate or recover promotion and
              // deliver the exact four-state edges before checking the proof
              // for the next record (1800-2023 6.11.2, Table 9-2, 10.4.2).
              NativeNBAUpdateScope updateScope(*context);
              applyNative(context->scheduledNBAs[index++]);
              if (context->schedulerStatus != TALOS_RT_OK)
                return context->schedulerStatus;
            }
          }
          for (;; ++index) {
            if (index == context->scheduledNBAs.size()) {
              if (delayedNetPublications.empty())
                break;
              if (!flushDelayedNetPublications())
                return context->schedulerStatus;
              if (index == context->scheduledNBAs.size())
                break;
            }
            // Immediate callbacks run inside publication. Return to the
            // outer scheduler's finish/final handling before committing a
            // later update, retaining its captures for normal cleanup.
            if (context->vpiState && (context->schedulerFinishRequested.load(
                                          std::memory_order_relaxed) &
                                      1))
              break;
            ScheduledNBA &update = context->scheduledNBAs[index];
            bool due =
                update.cancelled || (update.dueTime <= context->schedulerTime &&
                                     update.execRegion == barrierRegion);
            if (!due) {
              if (retained != index)
                context->scheduledNBAs[retained] = std::move(update);
              ++retained;
              continue;
            }
            uint32_t retainedAutomaticID = update.retainedAutomaticID;
            if (!update.cancelled) {
              // This FIFO has no snapshot owners. Only delayed nets can
              // leave publications pending across entries.
              bool netBatch = delayedNetGroup != UINT64_MAX ||
                              update.inertialNetBit != UINT64_MAX;
              bool plainScalar =
                  update.packedPlaneBit != UINT64_MAX && !netBatch;
              bool apply = true;
              if (!plainScalar) {
                if (netBatch && !prepareDelayedNetBatch(update))
                  return context->schedulerStatus;
                if (context->vpiState &&
                    (context->schedulerFinishRequested.load(
                         std::memory_order_relaxed) &
                     1))
                  break;
                // The flush can append records, reallocating the vector.
                ScheduledNBA &current = context->scheduledNBAs[index];
                apply = currentNativeNBAUpdateUnlocked(context, current);
                if (apply)
                  completeInertial(current);
              }
              if (apply) {
                bool held = false;
                context->schedulerApplyingNativeUpdate = true;
                applyNative(context->scheduledNBAs[index], &held);
                context->schedulerApplyingNativeUpdate = false;
                if (plainScalar && held &&
                    !talos_rt_vpi_may_observe_updates_unlocked(context))
                  index = lastIdenticalHeldNBA(context->scheduledNBAs, index);
              }
              if (context->schedulerStatus != TALOS_RT_OK)
                return context->schedulerStatus;
            }
            if (retainedAutomaticID != 0) {
              auto found =
                  context->nativeAutomaticStates.find(retainedAutomaticID);
              if (found == context->nativeAutomaticStates.end() ||
                  found->second.referenceCount == 0)
                return TALOS_RT_INVALID_HANDLE;
              if (--found->second.referenceCount == 0) {
                talos_rt_erase_automatic_bookkeeping_unlocked(
                    context, retainedAutomaticID);
                context->nativeAutomaticStates.erase(found);
              }
            }
          }
          for (; index != context->scheduledNBAs.size(); ++index) {
            if (retained != index)
              context->scheduledNBAs[retained] =
                  std::move(context->scheduledNBAs[index]);
            ++retained;
          }
          context->scheduledNBAs.resize(retained);
        } else {
          MixedNBABarrierQueues queues(context);
          for (;;) {
            if (context->vpiState && (context->schedulerFinishRequested.load(
                                          std::memory_order_relaxed) &
                                      1))
              break;
            publicationFlushed = false;
            uint64_t nativeSequence = UINT64_MAX;
            size_t nativeIndex = 0;
            if (auto index =
                    queues.native.peek(context, context->scheduledNBAs,
                                       context->schedulerTime, barrierRegion)) {
              nativeIndex = *index;
              nativeSequence = context->scheduledNBAs[*index].sequence;
            }
            uint64_t eventSequence = UINT64_MAX;
            size_t eventIndex = 0;
            if (auto index =
                    queues.events.peek(context, context->scheduledDesignEvents,
                                       context->schedulerTime, barrierRegion)) {
              eventIndex = *index;
              eventSequence = context->scheduledDesignEvents[*index].sequence;
            }
            uint64_t replaceableSequence = UINT64_MAX;
            ReplaceableEventFeatureState *replaceable =
                talos_rt_replaceable_events(context);
            ReplaceableEventCalendar::iterator replaceableEvent;
            if (replaceable) {
              replaceableEvent = replaceable->calendar.end();
              for (auto event = replaceable->calendar.begin();
                   event != replaceable->calendar.end() &&
                   event->first.first <= context->schedulerTime;
                   ++event) {
                if (event->second.execRegion == barrierRegion &&
                    event->second.sequence < replaceableSequence) {
                  replaceableSequence = event->second.sequence;
                  replaceableEvent = event;
                }
              }
            }
            uint64_t passSequence = UINT64_MAX;
            if (barrierRegion == TALOS_RT_REGION_ACTIVE &&
                !context->scheduledPassSwitchEvents.empty()) {
              const auto &next = *context->scheduledPassSwitchEvents.begin();
              if (next.first.first <= context->schedulerTime)
                passSequence = next.first.second;
            }
            uint64_t designSequence = UINT64_MAX;
            size_t designIndex = 0;
            if (auto index =
                    queues.design.peek(context, context->scheduledDesignNBAs,
                                       context->schedulerTime, barrierRegion)) {
              designIndex = *index;
              designSequence = context->scheduledDesignNBAs[*index].sequence;
            }
            uint64_t managedSequence = UINT64_MAX;
            if (const ScheduledManagedNBA *update =
                    context->scheduledManagedNBAs.front(barrierRegion);
                update && update->dueTime <= context->schedulerTime)
              managedSequence = update->sequence;
            uint64_t pathSequence = UINT64_MAX;
            auto &calendar = context->scheduledInertialPathNBAs;
            auto pathUpdate = calendar.end();
            if (!calendar.empty() &&
                (barrierRegion == TALOS_RT_REGION_ACTIVE ||
                 barrierRegion == TALOS_RT_REGION_REACTIVE)) {
              pathUpdate = firstInRegion(calendar, barrierRegion);
              if (pathUpdate != calendar.end() &&
                  pathUpdate->first.time <= context->schedulerTime)
                pathSequence = pathUpdate->first.sequence;
            }
            uint64_t sequence = std::min(
                std::min(std::min(nativeSequence, managedSequence),
                         pathSequence),
                std::min(std::min(std::min(eventSequence, replaceableSequence),
                                  passSequence),
                         designSequence));
            if (sequence == UINT64_MAX) {
              bool hadDelayedPublications = !delayedNetPublications.empty();
              if (!flushDelayedNetPublications())
                return context->schedulerStatus;
              if (hadDelayedPublications)
                continue;
              break;
            }
            if (sequence == nativeSequence) {
              if (!prepareDelayedNetBatch(context->scheduledNBAs[nativeIndex]))
                return context->schedulerStatus;
            } else if (sequence == pathSequence) {
              if (!prepareDelayedNetBatch(pathUpdate->second))
                return context->schedulerStatus;
            } else if (!flushDelayedNetPublications()) {
              return context->schedulerStatus;
            }
            if (context->vpiState && (context->schedulerFinishRequested.load(
                                          std::memory_order_relaxed) &
                                      1))
              break;
            // Publication callbacks may cancel a calendar entry or replace
            // its owner. Re-select before using any previously found item.
            if (publicationFlushed)
              continue;
            if (sequence == nativeSequence) {
              uint32_t retainedAutomaticID =
                  context->scheduledNBAs[nativeIndex].retainedAutomaticID;
              bool pathCurrent = currentNativeNBAUpdateUnlocked(
                  context, context->scheduledNBAs[nativeIndex]);
              if (pathCurrent)
                completeInertial(context->scheduledNBAs[nativeIndex]);
              context->schedulerApplyingNativeUpdate = pathCurrent;
              if (snapshotPublications) {
                // Source callbacks may enqueue deferred work as well as
                // target notifications. Freeze the entry and its inline
                // payload before such callbacks can grow the queue.
                ScheduledNBA update =
                    std::move(context->scheduledNBAs[nativeIndex]);
                queues.native.consume();
                if (pathCurrent)
                  applyNative(update);
              } else {
                if (pathCurrent)
                  applyNative(context->scheduledNBAs[nativeIndex]);
                queues.native.consume();
              }
              context->schedulerApplyingNativeUpdate = false;
              if (context->schedulerStatus != TALOS_RT_OK)
                return context->schedulerStatus;
              if (retainedAutomaticID != 0) {
                auto found =
                    context->nativeAutomaticStates.find(retainedAutomaticID);
                if (found == context->nativeAutomaticStates.end() ||
                    found->second.referenceCount == 0)
                  return TALOS_RT_INVALID_HANDLE;
                if (--found->second.referenceCount == 0) {
                  talos_rt_erase_automatic_bookkeeping_unlocked(
                      context, retainedAutomaticID);
                  context->nativeAutomaticStates.erase(found);
                }
              }
            } else if (sequence == pathSequence) {
              if (pathUpdate->second.continuousUpdate) {
                commitContinuous(context, pathUpdate, changed, applyNative);
                if (context->schedulerStatus != TALOS_RT_OK ||
                    !flushSnapshots())
                  return context->schedulerStatus;
                continue;
              }
              ScheduledNBA update = std::move(pathUpdate->second);
              context->scheduledInertialPathNBAs.erase(pathUpdate);
              if (update.execRegion != TALOS_RT_REGION_ACTIVE) {
                context->enqueueNBA(std::move(update));
                continue;
              }
              bool pathCurrent =
                  currentNativeNBAUpdateUnlocked(context, update);
              if (pathCurrent)
                completeInertial(update);
              context->schedulerApplyingNativeUpdate = pathCurrent;
              if (pathCurrent)
                applyNative(update);
              context->schedulerApplyingNativeUpdate = false;
              if (context->schedulerStatus != TALOS_RT_OK)
                return context->schedulerStatus;
            } else if (sequence == managedSequence) {
              ScheduledManagedNBA update =
                  context->scheduledManagedNBAs.pop(barrierRegion);
              talos_rt_status status =
                  talos_rt_apply_managed_nba(context, update);
              if (status != TALOS_RT_OK)
                return status;
            } else if (sequence == passSequence) {
              auto scheduled = context->scheduledPassSwitchEvents.begin();
              ScheduledPassSwitchEvent event = scheduled->second;
              bool switchChanged = false;
              talos_rt_status status = TALOS_RT_INVALID_DESIGN;
              if (event.delayedMosEdge != UINT64_MAX) {
                auto pending =
                    context->delayedMosPending.find(event.delayedMosEdge);
                if (pending == context->delayedMosPending.end() ||
                    pending->second.event != scheduled ||
                    pending->second.strengths != event.strengths)
                  return TALOS_RT_INVALID_DESIGN;
                context->scheduledPassSwitchEvents.erase(scheduled);
                context->delayedMosPending.erase(pending);
                status = talos::designbytecode::applyDelayedMosEvent(
                    context, event.delayedMosEdge, event.strengths,
                    switchChanged);
              } else {
                auto pending =
                    context->delayedPassSwitchPending.find(event.passSwitchID);
                if (pending == context->delayedPassSwitchPending.end() ||
                    pending->second.event != scheduled ||
                    pending->second.state != event.state)
                  return TALOS_RT_INVALID_DESIGN;
                context->scheduledPassSwitchEvents.erase(scheduled);
                context->delayedPassSwitchPending.erase(pending);
                status = talos::designbytecode::applyPassSwitchControl(
                    context, event.passSwitchID, event.state, switchChanged);
              }
              if (status != TALOS_RT_OK)
                return status;
              changed |= switchChanged;
            } else if (sequence == eventSequence) {
              uint64_t stableID =
                  context->scheduledDesignEvents[eventIndex].stableID;
              uint32_t retainedAutomaticID =
                  context->scheduledDesignEvents[eventIndex]
                      .retainedAutomaticID;
              queues.events.consume();
              EventState &event = context->events[stableID];
              if (++event.generation == 0)
                event.generation = 1;
              event.lastTriggeredTime = context->schedulerTime;
              bool notified =
                  talos_rt_notify_event_order_waiters_unlocked(context,
                                                               stableID) &&
                  talos_rt_notify_observer_event_unlocked(context, stableID);
              if (retainedAutomaticID != 0) {
                auto found =
                    context->nativeAutomaticStates.find(retainedAutomaticID);
                if (found == context->nativeAutomaticStates.end() ||
                    found->second.referenceCount == 0)
                  return TALOS_RT_INVALID_HANDLE;
                if (--found->second.referenceCount == 0) {
                  talos_rt_erase_automatic_bookkeeping_unlocked(
                      context, retainedAutomaticID);
                  context->nativeAutomaticStates.erase(found);
                }
              }
              if (!notified)
                return context->schedulerStatus;
              eventTriggered = true;
            } else if (sequence == replaceableSequence) {
              if (!replaceable ||
                  replaceableEvent == replaceable->calendar.end())
                return TALOS_RT_INVALID_DESIGN;
              ScheduledDesignEvent scheduled = replaceableEvent->second;
              auto pending = replaceable->pending.find(scheduled.stableID);
              if (pending == replaceable->pending.end() ||
                  !pending->second.scheduled ||
                  pending->second.event != replaceableEvent)
                return TALOS_RT_INVALID_DESIGN;
              pending->second.scheduled = false;
              replaceable->calendar.erase(replaceableEvent);
              EventState &event = context->events[scheduled.stableID];
              if (++event.generation == 0)
                event.generation = 1;
              event.lastTriggeredTime = context->schedulerTime;
              if (!talos_rt_notify_event_order_waiters_unlocked(
                      context, scheduled.stableID) ||
                  !talos_rt_notify_observer_event_unlocked(context,
                                                           scheduled.stableID))
                return context->schedulerStatus;
              eventTriggered = true;
            } else {
              if (!applyDesign(context->scheduledDesignNBAs[designIndex]))
                return TALOS_RT_INVALID_HANDLE;
              queues.design.consume();
            }
            // All queue references/iterators above are finished. Snapshot
            // callbacks may append or cancel work; the mixed-queue guard
            // keeps positions stable and the next iteration rescans minima.
            if (powerPublication == UINT64_MAX &&
                delayedNetGroup == UINT64_MAX && !flushDelayedNetPublications())
              return context->schedulerStatus;
          }
        }
        // A generated equality check can read the membership bitmap before
        // the next enqueue. Remove the drained queue's bits at the barrier.
        if (context->scheduledNBAs.empty() &&
            context->scheduledNBARegionLowerBound != UINT32_MAX &&
            !context->genericPendingNBARoots.empty()) {
          std::fill(context->genericPendingNBARoots.begin(),
                    context->genericPendingNBARoots.end(), 0);
          context->scheduledNBARegionLowerBound = UINT32_MAX;
        }
        if (context->nbaOrderUsed && barrierRegion == TALOS_RT_REGION_NBA)
            [[unlikely]]
          clearOrderedNBAsUnlocked(context);
        if ((changed || eventTriggered) && ++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
        if (context->schedulerSlotProgress == UINT64_MAX) {
          context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
          return context->schedulerStatus;
        }
        ++context->schedulerSlotProgress;
        if (context->nativeScheduleSingleStep ||
            options.completeNBABarrier != UINT32_MAX)
          return TALOS_RT_OK;
        continue;
      }
      if (!selected && !context->schedulerRunningFinals) {
        // IEEE 1800-2023 4.4.2.9, 21.2.3: the slot has no other work left;
        // its Postponed region compares the $monitor's arguments and runs the
        // monitor here when one of them changed, before the slot is left.
        // An NBA cut or a single barrier completion is not the slot's end.
        if (context->postponedSlotHooks & kVPIWriterSlotHook)
          context->postponedSlotHooks &= ~kVPIWriterSlotHook;
        if ((context->postponedSlotHooks & kMonitorSlotHook) &&
            !options.stopBeforeNBA &&
            options.completeNBABarrier == UINT32_MAX) {
          bool triggered = false;
          if (!talos_rt_evaluate_postponed_observers_unlocked(context,
                                                              triggered))
            return context->schedulerStatus;
          if (triggered)
            continue;
        }
        if (context->programFinishPending && !options.stopBeforeNBA &&
            options.completeNBABarrier == UINT32_MAX) {
          context->programFinishPending = false;
          requestExplicitFinishUnlocked(context, 0, TALOS_RT_OK);
          continue;
        }
        if (context->staticNBASlowRootsPresent) {
          std::fill(context->staticNBASlowRoots.begin(),
                    context->staticNBASlowRoots.end(), uint8_t{0});
          context->staticNBASlowRootsPresent = false;
        }
        if (context->nativeScheduleExternalWritePending) {
          if (context->nativeSchedulePlan->state_bit_count != 0 &&
              !reconcileNativeDirtyRootsToPlanesUnlocked(
                  context, context->nativeSchedulePlan)) {
            context->schedulerStatus = TALOS_RT_LAYOUT_MISMATCH;
            return context->schedulerStatus;
          }
          context->nativeScheduleExternalWritePending = false;
          std::vector<uint32_t> released;
          if (context->nativeOwnerRevocation || context->nativeStateSlowRoots)
            released.assign(context->nativeScheduleTransientDirtyRoots.begin(),
                            context->nativeScheduleTransientDirtyRoots.end());
          std::fill(context->nativeScheduleTransientDirtyMask.begin(),
                    context->nativeScheduleTransientDirtyMask.end(),
                    uint64_t{0});
          std::fill(context->nativeScheduleTransientDirtySummary.begin(),
                    context->nativeScheduleTransientDirtySummary.end(),
                    uint64_t{0});
          context->nativeScheduleTransientDirtyRoots.clear();
          context->nativeScheduleDirtyRootsPresent =
              !context->nativeSchedulePersistentDirtyRoots.empty();
          // The slot's writes are reconciled: their owners rejoin native
          // execution at this quiescent boundary.
          talos_rt_owner_revocation_roots_cleared_unlocked(context, released,
                                                           "slot-end");
          for (uint32_t root : released)
            refreshStateSlowRootUnlocked(context, root);
        }
        refreshNativeStaticSpecializationFastUnlocked(context);
        // Runtime intervention only needs to reach a canonical, quiescent
        // boundary before returning control.  Whether that state is
        // two-state is a generated-kernel routing decision: persistent X/Z
        // must re-enter the four-state Tier-1 variant instead of trapping the
        // whole model in the fine scheduler. A step that a process asked for
        // is entered here first.
        if (context->nativeScheduleStopAtCleanBoundary &&
            !(context->preponedSlotHooks & kNextStepSlotHook) &&
            nativeAOTTransientBoundaryClean(context) &&
            context->activeTriggeredEvents.empty()) {
          context->nativeScheduleCleanBoundaryReached = true;
          return midSimulationStatusUnlocked(context);
        }
        // A control-only arbitration step is bounded by the generated node
        // selected by its caller. If no earlier design task or NBA exists,
        // return without consuming the next calendar entry so that caller
        // can execute that node directly.
        if (context->nativeScheduleControlOnly || options.currentSlotOnly)
          return midSimulationStatusUnlocked(context);
        // Snapshot epochs already retire before notifications. This fallback
        // also handles direct epoch changes, once before time advancement;
        // it must not rescan future guards at every actor arbitration.
        if (context->powerNBAs) {
          auto status = retireInvalidPowerNBAsUnlocked(context);
          if (status != TALOS_RT_OK)
            return context->schedulerStatus = status;
        }
        std::optional<uint64_t> nextTime;
        auto considerTime = [&](uint64_t candidate) {
          if (candidate > context->schedulerTime &&
              (!nextTime || candidate < *nextTime))
            nextTime = candidate;
        };
        if (context->nextVPITimeCallback)
          considerTime(*context->nextVPITimeCallback);
        if (context->nextVPISyncCallback)
          considerTime(*context->nextVPISyncCallback);
        auto generation = context->schedulerSelectionGeneration;
        if (auto wakeTime = nextScheduledProcessDelayUnlocked(context))
          considerTime(*wakeTime);
        if (context->schedulerStatus != TALOS_RT_OK)
          return context->schedulerStatus;
        if (generation != context->schedulerSelectionGeneration)
          continue; // The lookup admitted work for this slot.
        for (const ScheduledDesignNBA &update : context->scheduledDesignNBAs)
          if (update.sequence && update.dueTime > context->schedulerTime)
            considerTime(update.dueTime);
        for (const ScheduledNBA &update : context->scheduledNBAs)
          if (!update.cancelled && update.dueTime > context->schedulerTime)
            considerTime(update.dueTime);
        if (!context->scheduledInertialPathNBAs.empty())
          considerTime(
              earliestInertial(context->scheduledInertialPathNBAs)->first.time);
        for (uint32_t region : {TALOS_RT_REGION_NBA, TALOS_RT_REGION_RE_NBA})
          if (const ScheduledManagedNBA *update =
                  context->scheduledManagedNBAs.front(region))
            considerTime(update->dueTime);
        for (const ScheduledDesignEvent &event : context->scheduledDesignEvents)
          if (event.dueTime > context->schedulerTime)
            considerTime(event.dueTime);
        if (const ReplaceableEventFeatureState *replaceable =
                talos_rt_replaceable_events(context);
            replaceable && !replaceable->calendar.empty())
          considerTime(replaceable->calendar.begin()->first.first);
        if (!context->scheduledPassSwitchEvents.empty())
          considerTime(context->scheduledPassSwitchEvents.begin()->first.first);
        if (nextTime) {
          talos_rt_dump_slot_unlocked(context);
          if (talos_rt_status collected = collectBetweenTimeSlots(context);
              collected != TALOS_RT_OK)
            return collected;
          serveManagedRunHold();
          if (context->wakeupCheck && !talos_rt_check_wakeups_unlocked(context))
            return context->schedulerStatus;
          context->schedulerTime = *nextTime;
          if (context->nativeScheduleSingleStep)
            return TALOS_RT_OK;
          continue;
        }
        if (context->wakeupCheck && !talos_rt_check_wakeups_unlocked(context))
          return context->schedulerStatus;
        bool hasFinal = false;
        if (context->scheduledFinalProcessPresent) {
          for (const ScheduledProcess &candidate : context->scheduledProcesses)
            hasFinal |= candidate.instance && candidate.phase == 1;
        }
        for (const ScheduledDesignTask &candidate :
             context->scheduledDesignTasks)
          hasFinal |= !candidate.terminated && candidate.phase == 1;
        if (hasFinal) {
          enterFinalPhaseUnlocked(context);
          if (context->nativeScheduleSingleStep)
            return TALOS_RT_OK;
          continue;
        }
      }
    }
    if (!selected) {
      ContextMutexLock lock(context);
      return context->schedulerFinishStatus;
    }

    auto status = executeSelectedDescriptor(
        context, selected, selectedIndex, selectedResuming,
        cachedNativeSelection.has_value(), readmitNativeCandidate);
    if (status != TALOS_RT_OK || context->nativeScheduleSingleStep)
      return status;
  }
}

// A finished actor leaves no wake behind: its delay deadline or a ready node
// would otherwise name an empty slot at a later checkpoint, as every other
// release of a slot ensures. Out of line: the descriptor path is inlined into
// the scheduler's drain loops.
__attribute__((noinline, cold)) static void
forgetFinishedNativeAOTSlotUnlocked(talos_rt_context *context, uint32_t slot) {
  if (slot < context->nativeScheduleActorNodes.size())
    for (auto [continuation, node] : context->nativeScheduleActorNodes[slot]) {
      (void)continuation;
      clearNativeAOTNodeReadyUnlocked(context, node);
    }
  removeNativeAOTDeadlineUnlocked(context, slot);
}

template <typename Readmit>
static talos_rt_status executeSelectedDescriptor(
    talos_rt_context *context, talos_rt_process_instance_v1 *selected,
    size_t selectedIndex, bool selectedResuming, bool wasCached,
    const Readmit &readmitNativeCandidate) {
  if (context->nativeScheduleForcedSlot != UINT32_MAX)
    context->nativeScheduleForcedExecuted = true;
  if (talos_rt_status status = noteProcessRunUnlocked(
          context, context->scheduledProcesses[selectedIndex]);
      status != TALOS_RT_OK)
    return status;
  bool killedWaiting = false;
  if (selectedResuming && owesComputedWaitEvaluation(context, selectedIndex)) {
    bool waits = false;
    if (talos_rt_status status =
            evaluateSelectedWait(context, selected, selectedIndex, wasCached,
                                 readmitNativeCandidate, waits, killedWaiting);
        status != TALOS_RT_OK || waits)
      return status;
  }
  {
    ContextMutexLock lock(context);
    if (context->activeNativeProcess)
      return TALOS_RT_INVALID_LIFECYCLE;
    context->activeNativeProcess = selected;
    context->activeHomeRegion =
        context->scheduledProcesses[selectedIndex].homeRegion;
    context->activeExecRegion =
        context->scheduledProcesses[selectedIndex].queuedRegion;
    context->activeLogicalProcessToken =
        kNativeLogicalProcessTag |
        context->scheduledProcesses[selectedIndex].token;
    context->activeProgramOwner =
        context->scheduledProcesses[selectedIndex].programOwner;
    context->controlEscapePending = false;
    context->activeLogicalProcessParent =
        context->scheduledProcesses[selectedIndex].parent;
    context->activeWaitOrderFailed =
        selectedResuming &&
        takeWaitFailure(context->scheduledProcesses[selectedIndex]);
    if (selectedResuming)
      talos_rt_flush_deferred_reports_at_resume(
          context, context->activeLogicalProcessToken,
          context->scheduledProcesses[selectedIndex].suspendKind, [&] {
            return currentWait(context->scheduledProcesses[selectedIndex]);
          });
    context->activeControls =
        std::move(context->scheduledProcesses[selectedIndex].controls);
  }
  talos_rt_fragment_action_v1 action{};
  talos_rt_execution_tier tier = selected->tier;
  const ScheduledProcess &scheduled =
      context->scheduledProcesses[selectedIndex];
  const uint64_t selectedToken = scheduled.token;
  uint32_t executionFlags = context->execution ? context->execution->flags : 0;
  bool requireBytecode =
      (executionFlags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) != 0;
  if (requireBytecode ||
      !(selected->descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE)) {
    tier = TALOS_RT_TIER_BYTECODE;
  } else if (scheduled.aotActorSlot != UINT32_MAX) {
    bool bytecodeFragment = std::binary_search(
        scheduled.bytecodeContinuations.begin(),
        scheduled.bytecodeContinuations.end(), selected->continuation);
    tier = bytecodeFragment ? TALOS_RT_TIER_BYTECODE : TALOS_RT_TIER_NATIVE;
    // External writes fracture the fused Tier-1 schedule, but supported
    // fragments remain native while the fine scheduler converges them.
    // Only an explicitly bytecode-only continuation enters Tier 3.
  } else if (context->vpiGateDelays &&
             std::binary_search(scheduled.bytecodeContinuations.begin(),
                                scheduled.bytecodeContinuations.end(),
                                selected->continuation)) {
    // A process VPI moved to bytecode (VPIGateDelays.cpp); until VPI gives
    // a gate delays or watches what such a process publishes before a gate
    // drive, none has moved.
    tier = TALOS_RT_TIER_BYTECODE;
  }
  if (tier != TALOS_RT_TIER_NATIVE && tier != TALOS_RT_TIER_BYTECODE)
    tier = (selected->descriptor->available_tiers & TALOS_RT_TIER_MASK_NATIVE)
               ? TALOS_RT_TIER_NATIVE
               : TALOS_RT_TIER_BYTECODE;
  // A waiter its own event expression killed (9.7) ends without running.
  talos_rt_status status =
      killedWaiting
          ? TALOS_RT_OK
          : executeScheduledProcessInstance(selected, context, tier, &action,
                                            executionFlags,
                                            scheduled.aotActorSlot);
  if (killedWaiting)
    action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  uint64_t preparedCallID = 0;
  talos_rt_status preparedCallStatus = TALOS_RT_OK;
  if (status == TALOS_RT_OK && context->vpiState &&
      action.kind == TALOS_RT_FRAGMENT_TASK_CALL)
    preparedCallStatus = talos_rt_vpi_pending_call(context, &preparedCallID);
  bool terminationRequested = false;
  bool killRequested = false;
  auto clearActiveProcess = [&] {
    ContextMutexLock lock(context);
    // A nested DPI export can finish other processes and compact the
    // schedule while this process is executing. Recover its current index
    // from the stable token before restoring controls or applying its action.
    auto indexed = context->scheduledProcessIndices.find(selectedToken);
    selectedIndex = indexed != context->scheduledProcessIndices.end()
                        ? indexed->second
                        : SIZE_MAX;
    if (selectedIndex < context->scheduledProcesses.size() &&
        context->scheduledProcesses[selectedIndex].token == selectedToken &&
        context->scheduledProcesses[selectedIndex].instance == selected) {
      context->scheduledProcesses[selectedIndex].controls =
          std::move(context->activeControls);
      killRequested |=
          context->killedNativeProcesses.count(
              context->scheduledProcesses[selectedIndex].token) != 0;
    }
    context->activeControls.clear();
    context->activeNativeProcess = nullptr;
    context->activeHomeRegion = UINT32_MAX;
    context->activeExecRegion = UINT32_MAX;
    context->activeLogicalProcessToken = 0;
    context->activeProgramOwner = 0;
    context->controlEscapePending = false;
    context->activeLogicalProcessParent = 0;
    context->activeWaitOrderFailed = false;
    terminationRequested =
        context->schedulerFinishRequested.load(std::memory_order_relaxed);
  };
  if (status != TALOS_RT_OK) [[unlikely]] {
    clearActiveProcess();
    if (status == TALOS_RT_DPI_DISABLE_UNSUPPORTED) {
      uint64_t control = std::exchange(context->dpiDisabledControl, 0);
      if (control != 0 && !terminationRequested && !killRequested) {
        // IEEE 1800-2023 35.9, 9.6.2: the disable moves or ends the process
        // as it does any suspended one.
        status = talos_rt_disable_import_caller(context, control);
        if (status != TALOS_RT_OK)
          return status;
        {
          ContextMutexLock lock(context);
          auto indexed = context->scheduledProcessIndices.find(selectedToken);
          if (indexed != context->scheduledProcessIndices.end() &&
              indexed->second < context->scheduledProcesses.size() &&
              context->scheduledProcesses[indexed->second].instance)
            readmitNativeCandidate(context->scheduledProcesses[indexed->second],
                                   indexed->second, wasCached);
        }
        status = talos_rt_end_programs_if_any(context);
        return status != TALOS_RT_OK ? status : recordSlotProgress(context);
      }
      killRequested = true;
      status = TALOS_RT_OK;
      action = {
          TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
    } else if (!terminationRequested) {
      return status;
    }
  } else {
    clearActiveProcess();
  }
  auto destroyPendingCallee =
      [](talos_rt_process_instance_v1 *instance) noexcept {
        if (instance)
          (void)talos_rt_v1_process_instance_destroy(instance);
      };
  std::unique_ptr<talos_rt_process_instance_v1,
                  decltype(destroyPendingCallee)>
      pendingCallee(nullptr, destroyPendingCallee);
  if (status == TALOS_RT_OK && action.kind == TALOS_RT_FRAGMENT_TASK_CALL) {
    auto *callee = reinterpret_cast<talos_rt_process_instance_v1 *>(
        static_cast<uintptr_t>(action.payload));
    if (!callee || callee == selected)
      return TALOS_RT_INVALID_LIFECYCLE;
    pendingCallee.reset(callee);
    if (callee->lifecycle != TALOS_RT_PROCESS_READY || !callee->descriptor ||
        callee->descriptor->execution != selected->descriptor->execution ||
        (callee->ownership_context && callee->ownership_context != context))
      return TALOS_RT_INVALID_LIFECYCLE;
    callee->ownership_context = context;
    const uint64_t callID =
        (action.flags & TALOS_RT_ACTION_VPI_CALL_SITE) ? action.auxiliary : 0;
    if (preparedCallStatus != TALOS_RT_OK)
      return preparedCallStatus;
    auto callStatus = talos_rt_vpi_bind_native_callsite(
        context, callee, callID, preparedCallID);
    if (callStatus != TALOS_RT_OK)
      return callStatus;
  }
  // A process killed while it runs ends at its next wait or task call at the
  // latest (IEEE 1800-2023 9.6.2, 9.7).
  if (terminationRequested || killRequested)
    action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
  bool destroy = false;
  std::vector<talos_rt_process_instance_v1 *> terminatedCallers;
  {
    ContextMutexLock lock(context);
    if (selectedIndex >= context->scheduledProcesses.size() ||
        context->scheduledProcesses[selectedIndex].instance != selected)
      return TALOS_RT_INVALID_LIFECYCLE;
    ScheduledProcess &scheduled = context->scheduledProcesses[selectedIndex];
    if (action.kind == TALOS_RT_FRAGMENT_TERMINATE) {
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      if (!scheduled.callers.empty() &&
          !context->schedulerFinishRequested.load(
              std::memory_order_relaxed) &&
          !killRequested) {
        if (scheduled.callerDepths.size() != scheduled.callers.size())
          return TALOS_RT_INVALID_LIFECYCLE;
        if (context->vpiState) {
          status = talos_rt_vpi_frame_unwind_process(
              context, kNativeLogicalProcessTag | scheduled.token,
              scheduled.callerDepths.back().vpiFrameDepth);
          if (status != TALOS_RT_OK)
            return status;
        }
        updateScheduledProcessInstance(context, scheduled,
                                       scheduled.callers.back());
        scheduled.callers.pop_back();
        scheduled.callerDepths.pop_back();
        scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
        scheduled.waitOffset = 0;
        scheduled.waitSize = 0;
        scheduled.waitGenerations.clear();
        scheduled.signalTriggered = false;
        scheduled.urgent = true;
        scheduled.queuedRegion = scheduled.homeRegion;
        destroy = true;
      } else {
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(
              context, kNativeLogicalProcessTag | scheduled.token, 0);
        uint64_t token = scheduled.token;
        talos_rt_program_complete_unlocked(context,
                                           kNativeLogicalProcessTag | token,
                                           scheduled.programOwner);
        if (scheduled.rootProcess) {
          if (tier == TALOS_RT_TIER_NATIVE &&
              !importNativeRootInitializerPlanesUnlocked(context))
            return TALOS_RT_LAYOUT_MISMATCH;
          talos_rt_program_seal_unlocked(context);
          if (talos_rt_status status =
                  armStartedNativeAOTActorsUnlocked(context);
              status != TALOS_RT_OK)
            return status;
          if (talos_rt_status status =
                  talos_rt_recapture_initialized_preponed_unlocked(context);
              status != TALOS_RT_OK)
            return status;
        }
        talos_rt_retire_process_parent_unlocked(
            context, kNativeLogicalProcessTag | token, scheduled.parent);
        talos_rt_record_termination_unlocked(
            context, kNativeLogicalProcessTag | token, scheduled.random);
        updateScheduledProcessInstance(context, scheduled, nullptr);
        ++context->schedulerDeadProcessCount;
        context->schedulerCompactionPending = true;
        if (terminationRequested || killRequested)
          terminatedCallers.swap(scheduled.callers);
        scheduled.callerDepths.clear();
        talos_rt_release_controls_unlocked(context, scheduled.controls);
        scheduled.controls.clear();
        destroy = true;
        scheduled.signalTriggered = false;
        scheduled.urgent = false;
        if (++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
      }
    } else if (action.kind == TALOS_RT_FRAGMENT_SUSPEND) {
      status = adoptScheduledSuspendUnlocked(context, scheduled, action);
      if (status != TALOS_RT_OK)
        return status;
    } else if (action.kind == TALOS_RT_FRAGMENT_PROCESS_SUSPEND) {
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.explicitlySuspended = true;
      scheduled.urgent = false;
      scheduled.queuedRegion = scheduled.homeRegion;
    } else if (action.kind == TALOS_RT_FRAGMENT_TASK_CALL) {
      auto *callee = pendingCallee.get();
      if (!callee)
        return TALOS_RT_INVALID_LIFECYCLE;
      if (scheduled.callers.size() == std::numeric_limits<size_t>::max())
        return TALOS_RT_OUT_OF_RESOURCES;
      uint64_t frameDepth = 0;
      if (context->vpiState) {
        status = talos_rt_vpi_frame_depth_process(
            context, kNativeLogicalProcessTag | scheduled.token, &frameDepth);
        if (status != TALOS_RT_OK)
          return status;
      }
      scheduled.callers.reserve(scheduled.callers.size() + 1);
      scheduled.callerDepths.reserve(scheduled.callerDepths.size() + 1);
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      status = suspendNativeAOTTaskCallerUnlocked(context, scheduled);
      if (status != TALOS_RT_OK)
        return status;
      scheduled.callers.push_back(selected);
      scheduled.callerDepths.push_back(
          {scheduled.controls.size(), frameDepth});
      updateScheduledProcessInstance(context, scheduled, callee);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.urgent = true;
      scheduled.queuedRegion = scheduled.homeRegion;
      pendingCallee.release();
    } else {
      if (!scheduled.signalSubscriptions.empty() ||
          scheduled.computedObserverWaitRegistered)
        talos_rt_unregister_signal_wait_unlocked(
            context, scheduled.signalSubscriptions, scheduled.token, false);
      scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
      scheduled.waitOffset = 0;
      scheduled.waitSize = 0;
      scheduled.waitGenerations.clear();
      scheduled.signalTriggered = false;
      scheduled.urgent = false;
      scheduled.queuedRegion = scheduled.homeRegion;
    }
    if (!scheduled.instance &&
        scheduled.suspendedAOTActorSlot != UINT32_MAX) {
      uint32_t slot = scheduled.suspendedAOTActorSlot;
      context->nativeScheduleActorTokens[slot] = 0;
      context->nativeScheduleActorIndices[slot] = SIZE_MAX;
      scheduled.suspendedAOTActorSlot = UINT32_MAX;
    }
    if (destroy && scheduled.aotActorSlot != UINT32_MAX) {
      uint32_t slot = scheduled.aotActorSlot;
      if (!context->nativeSchedulePlan ||
          slot >= context->nativeScheduleActors.size())
        return TALOS_RT_INVALID_LIFECYCLE;
      if (context->nativeScheduleActors[slot] != scheduled.instance) {
        if (context->nativeScheduleActors[slot] != selected)
          return TALOS_RT_INVALID_LIFECYCLE;
        status = context->nativeSchedulePlan->bind(
            context->nativeSchedulePlan->mutable_state, context, slot,
            scheduled.instance);
        if (status != TALOS_RT_OK)
          return status;
        context->nativeScheduleActors[slot] = scheduled.instance;
        context->nativeScheduleActorTokens[slot] =
            scheduled.instance ? scheduled.token : 0;
        context->nativeScheduleActorIndices[slot] =
            scheduled.instance ? selectedIndex : SIZE_MAX;
        if (!scheduled.instance)
          forgetFinishedNativeAOTSlotUnlocked(context, slot);
      }
    }
    if (scheduled.instance && !indexedBlocked(*context, scheduled))
      context->nativePollCandidates.insert(scheduled.token);
    else
      context->nativePollCandidates.erase(scheduled.token);
    readmitNativeCandidate(scheduled, selectedIndex, wasCached);
  }
  if (destroy) {
    status = talos_rt_v1_process_instance_destroy(selected);
    if (status != TALOS_RT_OK)
      return status;
  }
  for (auto caller = terminatedCallers.rbegin();
       caller != terminatedCallers.rend(); ++caller) {
    status = talos_rt_v1_process_instance_destroy(*caller);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (destroy) {
    status = talos_rt_end_programs_if_any(context);
    if (status != TALOS_RT_OK)
      return status;
  }
  return recordSlotProgress(context);
}

// Runs one process up to its next wait inside the statement that is executing.
// `restart` also accepts a process that already ran and was made runnable.
static talos_rt_status
runScheduledProcessNow(talos_rt_context *context,
                       talos_rt_process_instance_v1 *instance, bool restart) {
  if (!context || !instance)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  struct ActiveStateGuard {
    talos_rt_context *context;
    talos_rt_process_instance_v1 *native = context->activeNativeProcess;
    uint64_t logical = context->activeLogicalProcessToken;
    uint64_t logicalParent = context->activeLogicalProcessParent;
    uint64_t design = context->activeDesignTaskID;
    ScheduledDesignTask *designTask = context->activeDesignTask;
    uint32_t phase = context->activeDesignTaskPhase;
    uint32_t home = context->activeHomeRegion;
    uint32_t region = context->activeExecRegion;
    bool waitOrderFailed = context->activeWaitOrderFailed;
    bool designExecuting = context->designTaskExecuting;
    bool escapePending = context->controlEscapePending;
    talos_rt_random_state_v1 *random = context->activeRandom;
    bool designFilter = context->nativeScheduleDesignTaskFilterActive;
    uint64_t forcedDesignTask = context->nativeScheduleForcedDesignTask;
    std::vector<uint64_t> controls = std::move(context->activeControls);

    talos_rt_context::PrimingDesignTask priming{designTask,
                                                context->primingDesignTask};

    explicit ActiveStateGuard(talos_rt_context *context) : context(context) {
      if (designTask)
        context->primingDesignTask = &priming;
    }

    ~ActiveStateGuard() noexcept {
      context->primingDesignTask = priming.outer;
      context->activeControls = std::move(controls);
      context->activeNativeProcess = native;
      context->activeLogicalProcessToken = logical;
      context->activeLogicalProcessParent = logicalParent;
      context->activeDesignTaskID = design;
      context->activeDesignTask = designTask;
      context->activeDesignTaskPhase = phase;
      context->activeHomeRegion = home;
      context->activeExecRegion = region;
      context->activeWaitOrderFailed = waitOrderFailed;
      context->designTaskExecuting = designExecuting;
      context->controlEscapePending = escapePending;
      context->activeRandom = random;
      talos_rt_set_design_task_filter_unlocked(context, designFilter,
                                               forcedDesignTask);
    }
  } activeState{context};
  TALOS_RT_TRY {
    uint64_t token = 0;
    {
      ContextMutexLock lock(context);
      auto found = context->scheduledProcesses.end();
      // prime_on_spawn is normally called immediately after appending the
      // detached actor. Avoid rescanning every prior actor in a large spawn
      // cohort, while retaining the exact general lookup for direct callers.
      if (!context->scheduledProcesses.empty() &&
          context->scheduledProcesses.back().instance == instance)
        found = std::prev(context->scheduledProcesses.end());
      else
        found = std::find_if(context->scheduledProcesses.begin(),
                             context->scheduledProcesses.end(),
                             [&](const ScheduledProcess &entry) {
                               return entry.instance == instance;
                             });
      if (found == context->scheduledProcesses.end() ||
          (found->started && !restart)) {
        return TALOS_RT_INVALID_LIFECYCLE;
      }
      token = found->token;
      found->started = true;
      found->observedEpoch = context->schedulerEpoch;
      if (found->aotActorSlot != UINT32_MAX) {
        uint32_t node = findNativeAOTNodeUnlocked(
            context, found->aotActorSlot, found->instance->continuation);
        if (node != UINT32_MAX)
          clearNativeAOTNodeReadyUnlocked(context, node);
      }
    }

    for (uint32_t step = 0; step != 1024; ++step) {
      size_t index = 0;
      talos_rt_execution_tier tier = TALOS_RT_TIER_NATIVE;
      uint32_t executionFlags = 0;
      {
        ContextMutexLock lock(context);
        auto indexed = context->scheduledProcessIndices.find(token);
        if (indexed == context->scheduledProcessIndices.end() ||
            indexed->second >= context->scheduledProcesses.size())
          return TALOS_RT_INVALID_LIFECYCLE;
        index = indexed->second;
        ScheduledProcess &scheduled = context->scheduledProcesses[index];
        if (scheduled.instance != instance)
          return TALOS_RT_INVALID_LIFECYCLE;
        context->activeNativeProcess = nullptr;
        context->activeLogicalProcessToken = kNativeLogicalProcessTag | token;
        context->controlEscapePending = false;
        context->activeLogicalProcessParent = scheduled.parent;
        context->activeHomeRegion = scheduled.homeRegion;
        context->activeExecRegion = scheduled.queuedRegion;
        context->activeWaitOrderFailed = false;
        context->activeControls = std::move(scheduled.controls);
        executionFlags = context->execution ? context->execution->flags : 0;
        bool requireBytecode =
            (executionFlags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) != 0;
        if (requireBytecode || !(instance->descriptor->available_tiers &
                                 TALOS_RT_TIER_MASK_NATIVE))
          tier = TALOS_RT_TIER_BYTECODE;
        else if (scheduled.aotActorSlot != UINT32_MAX) {
          bool bytecodeFragment = std::binary_search(
              scheduled.bytecodeContinuations.begin(),
              scheduled.bytecodeContinuations.end(), instance->continuation);
          tier =
              bytecodeFragment ? TALOS_RT_TIER_BYTECODE : TALOS_RT_TIER_NATIVE;
        } else if (context->vpiGateDelays &&
                   std::binary_search(scheduled.bytecodeContinuations.begin(),
                                      scheduled.bytecodeContinuations.end(),
                                      instance->continuation)) {
          // A process VPI moved to bytecode (VPIGateDelays.cpp).
          tier = TALOS_RT_TIER_BYTECODE;
        } else if (instance->tier == TALOS_RT_TIER_NATIVE ||
                   instance->tier == TALOS_RT_TIER_BYTECODE)
          tier = static_cast<talos_rt_execution_tier>(instance->tier);
        else if ((instance->descriptor->available_tiers &
                  TALOS_RT_TIER_MASK_NATIVE) == 0)
          tier = TALOS_RT_TIER_BYTECODE;
      }

      talos_rt_fragment_action_v1 action{};
      talos_rt_status status = executeScheduledProcessInstance(
          instance, context, tier, &action, executionFlags, UINT32_MAX);
      {
        ContextMutexLock lock(context);
        auto indexed = context->scheduledProcessIndices.find(token);
        if (indexed == context->scheduledProcessIndices.end() ||
            indexed->second >= context->scheduledProcesses.size() ||
            context->scheduledProcesses[indexed->second].instance != instance)
          return TALOS_RT_INVALID_LIFECYCLE;
        ScheduledProcess &scheduled =
            context->scheduledProcesses[indexed->second];
        scheduled.controls = std::move(context->activeControls);
        if (restart && context->schedulerFinishRequested.load(
                           std::memory_order_relaxed) != 0) {
          // It ended the simulation (IEEE 1800-2023 20.2) and never runs again.
          talos_rt_unregister_signal_wait_unlocked(
              context, scheduled.signalSubscriptions, token, false);
          scheduled.suspendKind = TALOS_RT_SUSPEND_FOREVER;
          context->nativePollCandidates.erase(token);
          return TALOS_RT_OK;
        }
        if (status == TALOS_RT_OK && action.kind == TALOS_RT_FRAGMENT_SUSPEND)
          status = adoptScheduledSuspendUnlocked(context, scheduled, action);
        else if (status == TALOS_RT_OK &&
                 action.kind == TALOS_RT_FRAGMENT_CONTINUE) {
          scheduled.suspendKind = TALOS_RT_SUSPEND_NONE;
          scheduled.waitOffset = 0;
          scheduled.waitSize = 0;
          scheduled.waitGenerations.clear();
          scheduled.signalTriggered = false;
          scheduled.urgent = false;
          scheduled.queuedRegion = scheduled.homeRegion;
          updateNativeAOTContinuationRank(scheduled, action.continuation);
        } else if (status == TALOS_RT_OK) {
          status = TALOS_RT_INVALID_LIFECYCLE;
        }
        if (status == TALOS_RT_OK && action.kind == TALOS_RT_FRAGMENT_SUSPEND) {
          if (indexedBlocked(*context, scheduled))
            context->nativePollCandidates.erase(token);
          else
            context->nativePollCandidates.insert(token);
          return TALOS_RT_OK;
        }
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_prime(talos_rt_context *context,
                            talos_rt_process_instance_v1 *instance) {
  return runScheduledProcessNow(context, instance, false);
}

extern "C" talos_rt_status
talos_rt_v1_monitor_control(talos_rt_context *context, uint32_t enabled) {
  if (!context || enabled > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint64_t monitor = 0;
    talos_rt_process_instance_v1 *instance = nullptr;
    {
      ContextMutexLock lock(context);
      context->monitorEnabled = enabled != 0;
      talos_rt_update_slot_watches_unlocked(context);
      monitor = context->monitorLogicalProcessToken;
      // An argument of the $monitor that calls $monitoron is already being
      // displayed.
      if (!enabled || monitor == 0 ||
          monitor == context->activeLogicalProcessToken)
        return TALOS_RT_OK;
      if ((monitor & kNativeLogicalProcessTag) != 0) {
        ScheduledProcess *process =
            findScheduledProcess(context, monitor & ~kNativeLogicalProcessTag);
        if (!process || !process->instance ||
            process->instance->lifecycle == TALOS_RT_PROCESS_EXECUTING ||
            process->instance->lifecycle == TALOS_RT_PROCESS_TERMINATED)
          return TALOS_RT_OK;
        instance = process->instance;
      } else if (std::none_of(context->scheduledDesignTasks.begin(),
                              context->scheduledDesignTasks.end(),
                              [&](const ScheduledDesignTask &task) {
                                return task.id == monitor && !task.terminated;
                              })) {
        return TALOS_RT_OK;
      }
      // IEEE 1800-2023 21.2.3: $monitoron displays at once, whether or not a
      // value changed. The process then waits for changes from here on.
      wakeMonitorProcessUnlocked(context, monitor);
    }
    // A final procedure runs after a $finish (9.2.3), which must not end the
    // monitor after its first display there. One of its own arguments still
    // can.
    struct FinishRequest {
      std::atomic<uint32_t> &request;
      uint32_t earlier = request.exchange(0, std::memory_order_relaxed);
      ~FinishRequest() {
        if (earlier)
          request.store(earlier, std::memory_order_relaxed);
      }
    } finish{context->schedulerFinishRequested};
    talos_rt_status status =
        instance ? runScheduledProcessNow(context, instance, true)
                 : talos_rt_prime_design_task(context, monitor, true);
    // The immediate display (21.2.3) leaves the Postponed sample outstanding.
    ContextMutexLock lock(context);
    if (auto *waiter = talos_rt_monitor_waiter_unlocked(context, monitor))
      waiter->evaluatedAt = UINT64_MAX;
    return status;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_run(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    // One scheduler invocation is one serialized runtime transaction.  Hold
    // the context mutex across the generated/native execution scope so nested
    // state, fanout, and NBA helpers do not repeatedly acquire the recursive
    // lock.  Evaluator callbacks use ContextCallbackUnlock and therefore keep
    // the existing reentrancy contract while arbitrary user code runs.
    NativeAOTMutexScope schedulerLock(context);
    return runScheduler(context);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

talos_rt_status
talos_rt_run_dpi_export_task_logical(talos_rt_context *context,
                                     uint64_t logical) noexcept {
  if (!context || logical == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  auto frameStatus = talos_rt_vpi_export_task_enter(context, logical);
  if (frameStatus != TALOS_RT_OK)
    return frameStatus;
  // Re-entry originates while the importing logical process is executing C.
  // Detach that host activation temporarily, leaving its canonical frame and
  // C stack intact while the exported task advances in its selected tier.
  struct ActiveStateGuard {
    talos_rt_context *context;
    talos_rt_process_instance_v1 *native = context->activeNativeProcess;
    uint64_t logical = context->activeLogicalProcessToken;
    uint64_t logicalParent = context->activeLogicalProcessParent;
    uint64_t design = context->activeDesignTaskID;
    ScheduledDesignTask *designTask = context->activeDesignTask;
    uint32_t phase = context->activeDesignTaskPhase;
    uint32_t home = context->activeHomeRegion;
    uint32_t region = context->activeExecRegion;
    bool waitOrderFailed = context->activeWaitOrderFailed;
    bool designExecuting = context->designTaskExecuting;
    bool escapePending = context->controlEscapePending;
    talos_rt_random_state_v1 *random = context->activeRandom;
    uint64_t programOwner = context->activeProgramOwner;
    bool nativeWasExplicitlySuspended = false;
    uint32_t nativeSuspendKind = TALOS_RT_SUSPEND_NONE;
    bool nativeWasScheduled = false;
    bool hostPushed = false;
    std::vector<uint64_t> controls = std::move(context->activeControls);

    // Whether a kill reached the calling thread while the task ran.
    bool callerKilled() const {
      ContextMutexLock lock(context);
      return logical & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG
                 ? context->killedNativeProcesses.count(
                       logical & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0
                 : context->killedDesignTasks.count(logical) != 0;
    }
    // The outermost control of the calling thread that a disable targeted
    // while the task ran (IEEE 1800-2023 35.9), or zero.
    uint64_t disabledControl() const {
      return hostPushed ? context->dpiHostActivations.back().disabledControl
                        : 0;
    }

    ~ActiveStateGuard() noexcept {
      if (hostPushed)
        context->dpiHostActivations.pop_back();
      context->activeControls = std::move(controls);
      context->activeNativeProcess = native;
      context->activeLogicalProcessToken = logical;
      context->activeLogicalProcessParent = logicalParent;
      context->activeDesignTaskID = design;
      context->activeDesignTask = designTask;
      context->activeDesignTaskPhase = phase;
      context->activeHomeRegion = home;
      context->activeExecRegion = region;
      context->activeWaitOrderFailed = waitOrderFailed;
      context->designTaskExecuting = designExecuting;
      context->controlEscapePending = escapePending;
      context->activeRandom = random;
      context->activeProgramOwner = programOwner;
      if (nativeWasScheduled)
        for (ScheduledProcess &process : context->scheduledProcesses)
          if (process.instance == native) {
            process.explicitlySuspended = nativeWasExplicitlySuspended;
            process.suspendKind = nativeSuspendKind;
            break;
          }
    }
  } active{context};
  {
    ContextMutexLock lock(context);
    if (active.logical != 0) {
      TALOS_RT_TRY {
        context->dpiHostActivations.push_back(
            {active.logical, active.logicalParent, logical, &active.controls});
        active.hostPushed = true;
      }
      TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
    }
    if (active.native)
      for (ScheduledProcess &process : context->scheduledProcesses)
        if (process.instance == active.native) {
          active.nativeWasExplicitlySuspended = process.explicitlySuspended;
          active.nativeWasScheduled = true;
          process.explicitlySuspended = true;
          // The record still holds the wait the caller resumed from. While it
          // runs the exported task it waits on nothing: a rebuilt delay index
          // must not take that past wake for the next time slot.
          active.nativeSuspendKind = process.suspendKind;
          process.suspendKind = TALOS_RT_SUSPEND_NONE;
          break;
        }
    context->activeNativeProcess = nullptr;
    context->activeLogicalProcessToken = 0;
    context->activeLogicalProcessParent = 0;
    context->activeDesignTaskID = 0;
    context->activeDesignTask = nullptr;
    context->activeDesignTaskPhase = 0;
    context->activeHomeRegion = UINT32_MAX;
    context->activeExecRegion = UINT32_MAX;
    context->activeWaitOrderFailed = false;
    context->designTaskExecuting = false;
    context->controlEscapePending = false;
    context->activeRandom = nullptr;
    context->activeProgramOwner = 0;
    context->activeControls.clear();
  }

  // Suspend the caller's executor restriction as well as its activation.
  // The exported task runs in the same queue/time universe and restores the
  // exact outer selection when it returns, including through an error path.
  NativeScheduleStepScope exportSelection(context, UINT32_MAX, false);
  for (;;) {
    talos_rt_process_state state = TALOS_RT_PROCESS_WAITING;
    talos_rt_status status =
        talos_rt_v1_process_status(context, logical, &state);
    if (status != TALOS_RT_OK)
      return status;
    // IEEE 1800-2023 35.9: a disable of a control of the calling thread ended
    // the task too, which returns 1. The caller leaves the control when its
    // import call has returned.
    uint64_t disabledControl = active.disabledControl();
    // IEEE 1800-2023 9.7, 9.6.3, 24.7: a kill of the calling thread, by the
    // task or by another thread, also ended the task, which runs on that
    // thread (35.5.1.5); the import call reports the kill, and the caller's
    // status check ends the caller.
    if (disabledControl != 0 || state == TALOS_RT_PROCESS_FINISHED ||
        state == TALOS_RT_PROCESS_KILLED) {
      // IEEE 1800-2023 18.14.1: the thread goes on with the generator state
      // its exported task left.
      {
        ContextMutexLock lock(context);
        talos_rt_random_state_v1 *caller =
            active.random ? active.random
            : active.logical
                ? talos_rt_process_random_state_unlocked(context,
                                                         active.logical)
                : &context->random;
        if (auto *task =
                talos_rt_process_random_state_unlocked(context, logical);
            caller && task)
          *caller = *task;
        // The task kept its state only for this copy: no handle names it.
        if ((logical & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0)
          context->terminatedNativeProcesses.eraseRandomState(
              logical & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG);
        else
          context->terminatedDesignTasks.eraseRandomState(logical);
      }
      if (active.logical != 0 && active.callerKilled())
        return TALOS_RT_PROCESS_KILLED_CURRENT;
      if (disabledControl != 0) {
        context->dpiDisabledControl = disabledControl;
        return TALOS_RT_DPI_DISABLE_UNSUPPORTED;
      }
      return TALOS_RT_OK;
    }
    uint64_t progress = 0, time = 0, epoch = 0, selectionGeneration = 0;
    uint64_t enteredSlot = 0;
    bool runningFinals = false;
    {
      ContextMutexLock lock(context);
      progress = context->schedulerSlotProgress;
      time = context->schedulerTime;
      enteredSlot = context->schedulerPreponedTime;
      epoch = context->schedulerEpoch;
      selectionGeneration = context->schedulerSelectionGeneration;
      runningFinals = context->schedulerRunningFinals;
    }
    status = runScheduler(context);
    if (status != TALOS_RT_OK)
      return status;
    {
      ContextMutexLock lock(context);
      // Entering a time slot resets its progress count, so it is progress
      // in itself.
      if (context->schedulerSlotProgress == progress &&
          context->schedulerTime == time &&
          context->schedulerPreponedTime == enteredSlot &&
          context->schedulerEpoch == epoch &&
          context->schedulerSelectionGeneration == selectionGeneration &&
          context->schedulerRunningFinals == runningFinals)
        return TALOS_RT_INVALID_LIFECYCLE;
    }
  }
}

extern "C" TALOS_RT_FEATURE_TEXT talos_rt_status
talos_rt_v1_dpi_export_task_run(talos_rt_context *context,
                                talos_rt_process_instance_v1 *instance) {
  if (!context || !instance)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint32_t home = TALOS_RT_REGION_ACTIVE;
    talos_rt_random_state_v1 callerRandom{};
    {
      ContextMutexLock lock(context);
      if (context->activeHomeRegion <= TALOS_RT_REGION_POSTPONED)
        home = context->activeHomeRegion;
      callerRandom = *talos_rt_random_active_state_unlocked(context);
    }
    talos_rt_status status = talos_rt_v1_scheduler_add(
        context, instance, TALOS_RT_SCHEDULE_HOME(home));
    if (status != TALOS_RT_OK) {
      (void)talos_rt_v1_process_instance_destroy(instance);
      return status;
    }
    uint64_t logical = talos_rt_v1_scheduler_process_token(context, instance);
    if (logical == 0)
      return TALOS_RT_INVALID_LIFECYCLE;
    {
      // IEEE 1800-2023 18.14.1, 35.5.1.5: the exported task draws from the
      // generator of the thread it runs on; unlike a forked process, it is no
      // new thread seeded from its parent's generator.
      ContextMutexLock lock(context);
      *talos_rt_random_active_state_unlocked(context) = callerRandom;
      if (auto *own = talos_rt_process_random_state_unlocked(context, logical))
        *own = callerRandom;
    }
    return talos_rt_run_dpi_export_task_logical(context, logical);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}
