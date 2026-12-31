//===- DesignBytecode.cpp - Design-wide validated bytecode interpreter ----===//

#include "ComputedWaits.h"
#include "DesignBytecodeExecution.h"
#include "DesignBytecodeImage.h"
#include "DesignBytecodeLogic.h"
#include "DesignBytecodeNets.h"
#include "DesignBytecodeRealSpans.h"
#include "DesignBytecodeRoots.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RealTransitions.h"
#include "RuntimeInternal.h"
#include "SlotConvergence.h"
#include "WakeupCheck.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <deque>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <vector>

decltype(&talos_rt_v1_dpi_aggregate_state_alloc)
    designBytecodeDpiAggregateStateAlloc = nullptr;

namespace talos::designbytecode {
enum class FastKind : uint16_t {
#define OP(Name, ...) Name,
#include "DesignBytecodeOps.def"
#undef OP
  Count
};
} // namespace talos::designbytecode

namespace {

using namespace talos::designbytecode;

size_t checkedSizeSum(size_t lhs, size_t rhs) {
  if (rhs > std::numeric_limits<size_t>::max() - lhs)
    talos_rt_out_of_memory();
  return lhs + rhs;
}

bool hasSameDirectSignalWait(const ScheduledDesignTask &task,
                             const talos_rt_wait_record_v1 *wait) {
  if (!wait || !task.signalLatch ||
      task.signalSubscriptions.size() != wait->count)
    return false;
  const bool conditional = (wait->flags & TALOS_RT_WAIT_EDGE_IFF) != 0;
  const auto *entries =
      reinterpret_cast<const talos_rt_wait_entry_v1 *>(wait + 1);
  bool suppressActiveSelf =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) != 0;
  bool suppressOwnUpdates =
      (wait->flags & TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES) != 0;
  if (task.signalLatch->suppressOwnUpdates != suppressOwnUpdates)
    return false;
  bool observesRealBits = (wait->flags & TALOS_RT_WAIT_REAL_BITS) != 0;
  if (conditional != (task.signalLatch->conditionWidth != 0))
    return false;
  // The second entry of an `iff` wait is its condition.
  if (conditional && (task.signalLatch->conditionID != entries[1].stable_id ||
                      task.signalLatch->conditionWidth != entries[1].reserved))
    return false;
  const uint32_t events = conditional ? 1 : wait->count;
  for (uint32_t index = 0; index != events; ++index) {
    const SignalSubscription *subscription =
        task.signalSubscriptions[index].get();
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
          subscription->target != SignalSubscription::DesignManagedWait)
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
        subscription->target != SignalSubscription::DesignDirectWait)
      return false;
  }
  return true;
}

class ScopedReusableByteBuffer {
public:
  ScopedReusableByteBuffer(talos_rt_context *context, size_t size)
      : pool(context ? &context->designTaskFrames : nullptr),
        buffer(pool ? pool->acquire(size) : std::vector<uint8_t>(size)) {}
  ScopedReusableByteBuffer(const ScopedReusableByteBuffer &) = delete;
  ScopedReusableByteBuffer &
  operator=(const ScopedReusableByteBuffer &) = delete;
  ~ScopedReusableByteBuffer() {
    if (pool)
      pool->release(std::move(buffer));
  }

  uint8_t *data() { return buffer.data(); }

private:
  ReusableByteBufferPool *pool;
  std::vector<uint8_t> buffer;
};

class ScopedCopyMapBuffer {
public:
  ScopedCopyMapBuffer(talos_rt_context *context, size_t size) {
    if (size > inlineBuffer.size())
      overflow.emplace(context, size);
  }
  ScopedCopyMapBuffer(const ScopedCopyMapBuffer &) = delete;
  ScopedCopyMapBuffer &operator=(const ScopedCopyMapBuffer &) = delete;

  uint8_t *data() { return overflow ? overflow->data() : inlineBuffer.data(); }

private:
  // Most block maps only move a handful of scalar values. Keeping that
  // snapshot inline avoids both allocator traffic and pressure on the shared
  // frame pool; unusually wide maps still reuse a context-owned buffer.
  alignas(std::max_align_t) std::array<uint8_t, 256> inlineBuffer;
  std::optional<ScopedReusableByteBuffer> overflow;
};

struct PendingDesignActivation {
  DesignActivation activation;
  talos_rt_context *context = nullptr;
  std::vector<std::pair<uint32_t, uint64_t>> retainedAutomaticStates;
  bool ownsRetainedAutomaticStates = false;

  ~PendingDesignActivation() noexcept;
  void disarm() noexcept {
    ownsRetainedAutomaticStates = false;
    context = nullptr;
    retainedAutomaticStates.clear();
  }
};

talos_rt_status releaseCapturedAutomaticStates(const Image &image,
                                               uint32_t functionIndex,
                                               talos_rt_context *context,
                                               const uint8_t *canonicalFrame,
                                               uint64_t canonicalFrameSize) {
  if (!context || !canonicalFrame)
    return TALOS_RT_OK;
  Function function = functionAt(image, functionIndex);
  if ((function.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) == 0)
    return TALOS_RT_OK;
  const auto [firstCapture, endCapture] =
      processCaptures(image, functionIndex, function);
  auto stableAt = [&](uint64_t index, uint64_t &stable,
                      bool &hasHandle) -> talos_rt_status {
    hasHandle = false;
    stable = UINT64_MAX;
    CaptureRecord capture = captureAt(image, index);
    Layout layout = layoutAt(image, function, capture.argument);
    if (layout.kind != TALOS_RT_DBREG_HANDLE ||
        capture.valueOffset == UINT64_MAX)
      return TALOS_RT_OK;
    if (capture.valueOffset > canonicalFrameSize ||
        8 > canonicalFrameSize - capture.valueOffset)
      return TALOS_RT_INVALID_FRAME;
    std::memcpy(&stable, canonicalFrame + capture.valueOffset, 8);
    hasHandle = stable != UINT64_MAX;
    return TALOS_RT_OK;
  };

  // Validate every captured handle before changing any reference count.
  for (uint64_t index = firstCapture; index != endCapture; ++index) {
    uint64_t stable = UINT64_MAX;
    bool hasHandle = false;
    talos_rt_status status = stableAt(index, stable, hasHandle);
    if (status != TALOS_RT_OK)
      return status;
    if (!hasHandle)
      continue;
    uint32_t id = 0;
    int64_t offset = 0;
    if (decodeAutomaticHandle(stable, id, offset))
      continue;
    if (decodeStaticHandle(stable, id, offset))
      continue;
    if (isDynamicEventStableHandle(stable))
      continue;
    if (!decodeGlobalHandle(stable, offset))
      return TALOS_RT_INVALID_HANDLE;
  }

  // Decrement in place without allocating. If a duplicate capture exceeds
  // the available count, restore all earlier decrements before failing.
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto rollback = [&, begin = firstCapture](uint64_t end) {
    for (uint64_t index = begin; index != end; ++index) {
      uint64_t stable = UINT64_MAX;
      bool hasHandle = false;
      if (stableAt(index, stable, hasHandle) != TALOS_RT_OK || !hasHandle)
        continue;
      uint32_t id = 0;
      int64_t offset = 0;
      if (!decodeAutomaticHandle(stable, id, offset))
        continue;
      auto found = context->nativeAutomaticStates.find(id);
      if (found != context->nativeAutomaticStates.end())
        ++found->second.referenceCount;
    }
  };
  for (uint64_t index = firstCapture; index != endCapture; ++index) {
    uint64_t stable = UINT64_MAX;
    bool hasHandle = false;
    (void)stableAt(index, stable, hasHandle);
    if (!hasHandle)
      continue;
    uint32_t id = 0;
    int64_t offset = 0;
    if (!decodeAutomaticHandle(stable, id, offset))
      continue;
    auto found = context->nativeAutomaticStates.find(id);
    if (found == context->nativeAutomaticStates.end() ||
        found->second.referenceCount == 0) {
      rollback(index);
      return TALOS_RT_INVALID_HANDLE;
    }
    --found->second.referenceCount;
  }
  // Only the states decremented above can have reached zero: every other
  // release erases at zero itself.
  for (uint64_t index = firstCapture; index != endCapture; ++index) {
    uint64_t stable = UINT64_MAX;
    bool hasHandle = false;
    (void)stableAt(index, stable, hasHandle);
    uint32_t id = 0;
    int64_t offset = 0;
    if (!hasHandle || !decodeAutomaticHandle(stable, id, offset))
      continue;
    auto found = context->nativeAutomaticStates.find(id);
    if (found != context->nativeAutomaticStates.end() &&
        found->second.referenceCount == 0) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
      context->nativeAutomaticStates.erase(found);
    }
  }
  return TALOS_RT_OK;
}

PendingDesignActivation::~PendingDesignActivation() noexcept {
  if (!context)
    return;
  if (ownsRetainedAutomaticStates) {
    TALOS_RT_TRY {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      for (const auto &[id, count] : retainedAutomaticStates) {
        auto found = context->nativeAutomaticStates.find(id);
        if (found == context->nativeAutomaticStates.end())
          continue;
        if (count <= found->second.referenceCount)
          found->second.referenceCount -= count;
      }
      // Only the states decremented above can have reached zero.
      for (const auto &[id, count] : retainedAutomaticStates) {
        (void)count;
        auto found = context->nativeAutomaticStates.find(id);
        if (found != context->nativeAutomaticStates.end() &&
            found->second.referenceCount == 0) {
          talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
          context->nativeAutomaticStates.erase(found);
        }
      }
    }
    TALOS_RT_CATCH_ALL {
      // Destructors on error paths must not obscure the scheduler failure.
    }
  }
  context->designTaskFrames.release(std::move(activation.frame));
}

// A disable that discards frames a design task called ends their automatic
// storage, as the end of a native task instance ends its own: drop the task's
// ownership of the states allocated in [first, end). The owner's list holds
// ids in allocation order.
void releaseDesignTaskStatesBetweenUnlocked(talos_rt_context *context,
                                            uint64_t taskID, uint32_t first,
                                            uint32_t end) {
  if (first == UINT32_MAX || first >= end)
    return;
  auto owned = context->designTaskAutomaticStates.find(taskID);
  if (owned == context->designTaskAutomaticStates.end())
    return;
  std::vector<uint32_t> &list = owned->second.ids;
  auto begin = std::lower_bound(list.begin(), list.end(), first);
  auto stop = std::lower_bound(begin, list.end(), end);
  std::vector<uint32_t> ids(begin, stop);
  list.erase(begin, stop);
  for (uint32_t id : ids) {
    auto state = context->nativeAutomaticStates.find(id);
    if (state == context->nativeAutomaticStates.end() ||
        state->second.designOwner != taskID)
      continue;
    state->second.endOwnership();
    if (state->second.referenceCount <= 1) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, state->first);
      context->nativeAutomaticStates.erase(state);
    } else {
      --state->second.referenceCount;
    }
  }
}

void releaseNativeProcessStatesBetweenUnlocked(
    talos_rt_context *context, talos_rt_process_instance_v1 *instance,
    uint32_t first, uint32_t end) {
  if (!instance || first == UINT32_MAX || first >= end)
    return;
  auto owned = context->nativeProcessAutomaticStates.find(instance);
  if (owned == context->nativeProcessAutomaticStates.end())
    return;
  std::vector<uint32_t> &list = owned->second.ids;
  auto begin = std::lower_bound(list.begin(), list.end(), first);
  auto stop = std::lower_bound(begin, list.end(), end);
  std::vector<uint32_t> ids(begin, stop);
  list.erase(begin, stop);
  for (uint32_t id : ids) {
    auto state = context->nativeAutomaticStates.find(id);
    if (state == context->nativeAutomaticStates.end() ||
        state->second.owner != instance)
      continue;
    state->second.endOwnership();
    if (state->second.referenceCount <= 1) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, state->first);
      context->nativeAutomaticStates.erase(state);
    } else {
      --state->second.referenceCount;
    }
  }
}

void releaseDesignTaskOwnedStatesUnlocked(talos_rt_context *context,
                                          uint64_t taskID) {
  if (context->frameReferences)
    if (auto holds = context->frameReferences->designTasks.extract(taskID);
        !holds.empty())
      talos_rt_drop_frame_reference_holds_unlocked(context, holds.mapped());
  auto owned = context->designTaskAutomaticStates.find(taskID);
  if (owned == context->designTaskAutomaticStates.end())
    return;
  std::vector<uint32_t> ids = std::move(owned->second.ids);
  context->designTaskAutomaticStates.erase(owned);
  for (uint32_t id : ids) {
    auto state = context->nativeAutomaticStates.find(id);
    if (state == context->nativeAutomaticStates.end() ||
        state->second.designOwner != taskID)
      continue;
    state->second.endOwnership();
    if (state->second.referenceCount <= 1) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, state->first);
      context->nativeAutomaticStates.erase(state);
    } else {
      --state->second.referenceCount;
    }
  }
}

struct ExecutionState {
  static constexpr size_t kMaxFrameCount = 1026;
  uint32_t callDepth = 0;
  /// A process control or a callee killed the process this execution runs
  /// for (IEEE 1800-2023 9.7). Its TERMINATE action says so; other
  /// terminations, such as one after $finish, leave this unset.
  bool killedCurrent = false;
  std::array<Frame *, kMaxFrameCount> frames;
};

/// Copy one register or a contiguous run, including overlapping ranges.
/// Scalar logic registers are one or two limbs, copied with fixed-size moves.
void copyRegisterBytes(uint8_t *to, const uint8_t *from, uint64_t size) {
  if (to == from)
    return;
  uint64_t limbs[2];
  switch (size) {
  case 8:
    std::memcpy(limbs, from, 8);
    std::memcpy(to, limbs, 8);
    return;
  case 16:
    std::memcpy(limbs, from, 16);
    std::memcpy(to, limbs, 16);
    return;
  default:
    std::memmove(to, from, static_cast<size_t>(size));
  }
}

bool copyRegister(const Image &image, const Frame &source, uint32_t sourceIndex,
                  Frame &destination, uint32_t destinationIndex) {
  if (!validRegister(source.function, sourceIndex) ||
      !validRegister(destination.function, destinationIndex))
    return false;
  Layout sourceLayout = layoutAt(image, source.function, sourceIndex);
  Layout destinationLayout =
      layoutAt(image, destination.function, destinationIndex);
  if (!compatible(sourceLayout, destinationLayout))
    return false;
  copyRegisterBytes(destination.data + destinationLayout.offset,
                    source.data + sourceLayout.offset, sourceLayout.size);
  return true;
}

bool readKnownScalar(const Image &image, const Frame &frame, uint32_t reg,
                     uint64_t &value) {
  Layout layout = layoutAt(image, frame.function, reg);
  if ((layout.kind != TALOS_RT_DBREG_BITS &&
       layout.kind != TALOS_RT_DBREG_LOGIC) ||
      layout.width == 0 || layout.width > 64)
    return false;
  value = 0;
  if (layout.size >= 8)
    std::memcpy(&value, frame.data + layout.offset, 8);
  else
    std::memcpy(&value, frame.data + layout.offset,
                static_cast<size_t>(layout.size));
  if (layout.kind == TALOS_RT_DBREG_LOGIC) {
    uint64_t unknown = 0;
    std::memcpy(&unknown, frame.data + layout.offset + 8, sizeof(unknown));
    if (unknown != 0)
      return false;
  }
  value &= finalMask(layout.width);
  return true;
}

bool writeKnownScalar(const Image &image, Frame &frame, uint32_t reg,
                      uint64_t value) {
  Layout layout = layoutAt(image, frame.function, reg);
  if ((layout.kind != TALOS_RT_DBREG_BITS &&
       layout.kind != TALOS_RT_DBREG_LOGIC) ||
      layout.width == 0 || layout.width > 64)
    return false;
  value &= finalMask(layout.width);
  if (layout.size >= 8)
    std::memcpy(frame.data + layout.offset, &value, 8);
  else
    std::memcpy(frame.data + layout.offset, &value,
                static_cast<size_t>(layout.size));
  if (layout.kind == TALOS_RT_DBREG_LOGIC) {
    uint64_t known = 0;
    std::memcpy(frame.data + layout.offset + 8, &known, 8);
  }
  return true;
}

bool copyMap(const Image &image, const Frame &source, Frame &destination,
             uint64_t first, uint64_t count, talos_rt_context *context) {
  if (first > image.operandCount || count > image.operandCount - first)
    return false;
  if (count == 0)
    return true;

  // Snapshot sources to make parallel block-argument assignment well defined.
  size_t byteCount = 0;
  for (uint64_t index = 0; index != count; ++index) {
    auto [destinationRegister, sourceRegister] =
        operandAt(image, first + index);
    (void)destinationRegister;
    if (!validRegister(source.function, sourceRegister))
      return false;
    Layout layout = layoutAt(image, source.function, sourceRegister);
    if (layout.size > std::numeric_limits<size_t>::max())
      talos_rt_out_of_memory();
    byteCount = checkedSizeSum(byteCount, static_cast<size_t>(layout.size));
  }
  ScopedCopyMapBuffer values(context, byteCount);
  size_t valueOffset = 0;
  for (uint64_t index = 0; index != count; ++index) {
    auto [destinationRegister, sourceRegister] =
        operandAt(image, first + index);
    (void)destinationRegister;
    Layout layout = layoutAt(image, source.function, sourceRegister);
    std::memcpy(values.data() + valueOffset, source.data + layout.offset,
                static_cast<size_t>(layout.size));
    valueOffset += static_cast<size_t>(layout.size);
  }
  valueOffset = 0;
  for (uint64_t index = 0; index != count; ++index) {
    auto [destinationRegister, sourceRegister] =
        operandAt(image, first + index);
    if (!validRegister(destination.function, destinationRegister))
      return false;
    Layout layout = layoutAt(image, destination.function, destinationRegister);
    Layout sourceLayout = layoutAt(image, source.function, sourceRegister);
    if (layout.size != sourceLayout.size)
      return false;
    std::memcpy(destination.data + layout.offset, values.data() + valueOffset,
                static_cast<size_t>(layout.size));
    valueOffset += static_cast<size_t>(layout.size);
  }
  return true;
}

struct StepBudget {
  uint64_t limit = 0;
  uint64_t used = 0;
  bool consume() { return limit == 0 || ++used <= limit; }
};

talos_rt_status prepareTaskActivation(
    const Image &image, Frame &caller, talos_rt_context *context,
    uint32_t calleeIndex, uint32_t firstOperand, uint32_t operandCount,
    std::unique_ptr<PendingDesignActivation> *pendingActivation) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!pendingActivation || *pendingActivation)
    return TALOS_RT_INVALID_LIFECYCLE;
  if (calleeIndex >= image.functionCount)
    return TALOS_RT_INVALID_BYTECODE;
  Function callee = functionAt(image, calleeIndex);
  if ((callee.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) == 0 ||
      callee.resultCount != 0 || callee.argumentCount != operandCount ||
      !validMap(image, caller.function, callee, firstOperand, operandCount))
    return TALOS_RT_INVALID_BYTECODE;
  for (uint32_t index = 0; index != operandCount; ++index)
    if (operandAt(image, firstOperand + index).first != index)
      return TALOS_RT_INVALID_BYTECODE;

  uint64_t canonicalSize =
      (callee.flags & TALOS_RT_DESIGN_FUNCTION_FRAME_SIZE_MASK) >> 1;
  if (callee.scratchAlignment == 0 ||
      canonicalSize > UINT64_MAX - (callee.scratchAlignment - 1))
    return TALOS_RT_INVALID_BYTECODE;
  uint64_t scratchOffset = (canonicalSize + callee.scratchAlignment - 1) &
                           ~(callee.scratchAlignment - 1);
  if (scratchOffset > UINT64_MAX - callee.scratchSize ||
      scratchOffset + callee.scratchSize > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_MEMORY;
  auto pending = std::make_unique<PendingDesignActivation>();
  pending->context = context;
  DesignActivation &activation = pending->activation;
  activation.function = calleeIndex;
  if (context->vpiState) {
    auto status =
        talos_rt_vpi_pending_call(context, &activation.vpiSourceCallID);
    if (status != TALOS_RT_OK)
      return status;
    if (activation.vpiSourceCallID) {
      status = talos_rt_cached_vpi_call_target(
          context, activation.vpiSourceCallID, callee.id);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
    }
  }
  activation.scheduleRank = static_cast<uint32_t>(callee.initialScheduleRank);
  activation.scratchOffset = scratchOffset;
  activation.scratchSize = callee.scratchSize;
  activation.frame = context->designTaskFrames.acquire(
      static_cast<size_t>(scratchOffset + callee.scratchSize));
  uint32_t copied = 0;
  std::unordered_map<uint32_t, uint64_t> retainedAutomaticStates;
  const auto [firstCapture, endCapture] =
      processCaptures(image, calleeIndex, callee);
  for (uint64_t index = firstCapture; index != endCapture; ++index) {
    CaptureRecord capture = captureAt(image, index);
    ++copied;
    if (capture.argument >= operandCount)
      return TALOS_RT_INVALID_BYTECODE;
    if (capture.valueOffset == UINT64_MAX)
      continue;
    uint32_t sourceRegister =
        operandAt(image, firstOperand + capture.argument).second;
    Layout source = layoutAt(image, caller.function, sourceRegister);
    if (source.kind == TALOS_RT_DBREG_HANDLE) {
      uint64_t stable = UINT64_MAX;
      if (!encodeCanonicalHandle(caller.data + source.offset, stable))
        return TALOS_RT_INVALID_HANDLE;
      std::memcpy(activation.frame.data() + capture.valueOffset, &stable,
                  sizeof(stable));
      uint32_t automaticID = 0;
      int64_t automaticOffset = 0;
      if (decodeAutomaticHandle(stable, automaticID, automaticOffset) &&
          ++retainedAutomaticStates[automaticID] == 0)
        return TALOS_RT_OUT_OF_RESOURCES;
      continue;
    }
    std::memcpy(activation.frame.data() + capture.valueOffset,
                caller.data + source.offset, capture.planeSize);
    if (capture.unknownOffset != UINT64_MAX) {
      uint64_t sourcePlane = source.kind == TALOS_RT_DBREG_LOGIC
                                 ? limbCount(source.width) * sizeof(uint64_t)
                                 : capture.planeSize;
      std::memcpy(activation.frame.data() + capture.unknownOffset,
                  caller.data + source.offset + sourcePlane, capture.planeSize);
    }
  }
  if (copied != callee.argumentCount)
    return TALOS_RT_INVALID_BYTECODE;
  pending->retainedAutomaticStates.reserve(retainedAutomaticStates.size());
  for (const auto &[automaticID, count] : retainedAutomaticStates)
    pending->retainedAutomaticStates.emplace_back(automaticID, count);
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    for (const auto &[automaticID, count] : pending->retainedAutomaticStates) {
      auto found = context->nativeAutomaticStates.find(automaticID);
      if (found == context->nativeAutomaticStates.end())
        return TALOS_RT_INVALID_HANDLE;
      if (count > UINT64_MAX - found->second.referenceCount)
        return TALOS_RT_OUT_OF_RESOURCES;
    }
    for (const auto &[automaticID, count] : pending->retainedAutomaticStates)
      context->nativeAutomaticStates.find(automaticID)->second.referenceCount +=
          count;
  }
  pending->ownsRetainedAutomaticStates = true;
  *pendingActivation = std::move(pending);
  return TALOS_RT_OK;
}

// Threaded interpretation of validated word operations. The image format,
// PC numbering and the general interpreter remain independent of the plan.
constexpr uint64_t kFastWideBytes = 256;
inline uint64_t fastMask(uint32_t width) {
  return width >= 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
}

inline uint64_t fastLoad(const uint8_t *data, uint32_t offset) {
  uint64_t word;
  std::memcpy(&word, data + offset, sizeof(word));
  return word;
}

inline void fastStoreWord(uint8_t *data, uint32_t offset, uint64_t word) {
  std::memcpy(data + offset, &word, sizeof(word));
}

/// Copies `size` bytes in words, then the tail.
inline void fastCopyBytes(uint8_t *to, const uint8_t *from, uint64_t size) {
  for (; size >= 8; size -= 8, to += 8, from += 8)
    std::memcpy(to, from, 8);
  for (; size != 0; --size)
    *to++ = *from++;
}

/// A run starts with the required snapshot size, followed by triples of
/// destination offset, source offset and byte count.
__attribute__((noinline)) void fastCopyRun(uint8_t *data, const uint32_t *run,
                                           uint32_t count) {
  uint32_t snapshotBytes = *run++;
  if (!snapshotBytes) {
    for (uint32_t index = 0; index != count; ++index, run += 3)
      copyRegisterBytes(data + run[0], data + run[1], run[2]);
    return;
  }
  assert(snapshotBytes <= kFastWideBytes);
  alignas(8) uint8_t values[kFastWideBytes];
  uint64_t offset = 0;
  for (uint32_t index = 0; index != count; ++index) {
    fastCopyBytes(values + offset, data + run[3 * index + 1],
                  run[3 * index + 2]);
    offset += run[3 * index + 2];
  }
  offset = 0;
  for (uint32_t index = 0; index != count; ++index) {
    fastCopyBytes(data + run[3 * index], values + offset, run[3 * index + 2]);
    offset += run[3 * index + 2];
  }
}

// The dispatch table is also the list of valid decoded opcodes. A handler
// either returns the next cursor or declines before writing anything.
using Kind = FastKind;
using Cursor = const FastOp *;
struct Loop {
  Cursor base;
  talos_rt_context *context;
  uint8_t *frame;
  uint64_t frameSize;
  StaticView *views;
  const uint32_t *runs;
  const Instruction *instructions;
  const uint8_t *constants = nullptr;
  bool plainReads = false, plainWrites = false, mirror = false;
  bool fullPlanes = false;
  bool restored = false, boundReads = false, boundWrites = false;
  bool publicationFences = false;
  void checkBindings() {
    boundReads = restored && fullPlanes && plainReads;
    boundWrites = restored && fullPlanes && plainWrites;
  }
  CanonicalLimb *values = nullptr, *unknown = nullptr;
  talos_rt_status status = TALOS_RT_OK;
};

struct Word {
  uint64_t value, unknown;
};

template <bool Four>
inline Word readWord(const uint8_t *data, uint32_t offset,
                     uint64_t mask = UINT64_MAX) {
  return {fastLoad(data, offset) & mask,
          Four ? fastLoad(data, offset + 8) & mask : 0};
}

// IEEE 1800-2023 L6556-6557. Conversion to two states clears both X and Z.
template <bool Four>
inline Cursor writeWord(Cursor p, uint8_t *data, Word w,
                        uint64_t mask = UINT64_MAX) {
  if constexpr (Four) {
    fastStoreWord(data, p->destination, w.value & mask);
    fastStoreWord(data, p->destination + 8, w.unknown & mask);
  } else {
    fastStoreWord(data, p->destination, w.value & ~w.unknown & mask);
  }
  return p + 1;
}

template <bool Four> inline Cursor constant(Cursor p, uint8_t *data) {
  fastStoreWord(data, p->destination, p->literal.value);
  if constexpr (Four)
    fastStoreWord(data, p->destination + 8, p->literal.unknown);
  return p + 1;
}

inline Cursor constantBytes(Cursor p, uint8_t *data) {
  std::memcpy(data + p->destination, p->bytes.data, p->bytes.size);
  return p + 1;
}

template <bool Four> inline Cursor moveWord(Cursor p, uint8_t *data) {
  return writeWord<Four>(p, data, readWord<Four>(data, p->words.lhs));
}

template <bool Conditional, bool Four, bool Map>
inline Cursor jump(Cursor p, uint8_t *data, Loop *loop) {
  if constexpr (Conditional) {
    Word test = readWord<Four>(data, p->jump.condition);
    if (!((test.value | test.unknown) & 1))
      return p + 1;
  }
  if constexpr (Map) {
    const uint32_t *run = loop->runs + p->jump.first;
    // A single word, such as a counter carried across a wait, needs only
    // the value loaded before the store as its parallel-copy snapshot.
    if (p->jump.count == 1 && run[3] == sizeof(uint64_t))
      fastStoreWord(data, run[1], fastLoad(data, run[2]));
    else
      fastCopyRun(data, run, p->jump.count);
  }
  return loop->base + p->jump.target;
}

// IEEE 1800-2023 L18079-18198. Compute the two known sets independently.
// Only arithmetic needs to propagate an unknown to the entire word.
enum class Input { Registers, Immediate, Forward };
template <unsigned Op, bool Four, bool Masked, Input source = Input::Registers>
inline Cursor binary(Cursor p, uint8_t *data) {
  Cursor result = source == Input::Registers ? p : p + 1;
  uint64_t mask = Masked ? result->words.mask : UINT64_MAX;
  Word a, b;
  if constexpr (source == Input::Immediate) {
    a = readWord<Four>(data, p->immediate.input);
    b = {p->immediate.value, 0};
  } else {
    a = readWord<Four>(data, p->words.lhs,
                       source == Input::Forward ? fastMask(p->sourceWidth)
                                                : UINT64_MAX);
    b = Op == TALOS_RT_DB_NOT ? Word{} : readWord<Four>(data, p->words.rhs);
  }
  p = result;
  uint64_t x = a.unknown | b.unknown;
  if constexpr (Op == TALOS_RT_DB_NOT)
    return writeWord<Four>(p, data, {~a.value & ~x, x}, mask);
  if constexpr (Op == TALOS_RT_DB_XOR)
    return writeWord<Four>(p, data, {(a.value ^ b.value) & ~x, x}, mask);
  if constexpr (Op == TALOS_RT_DB_AND || Op == TALOS_RT_DB_OR) {
    uint64_t a1 = a.value & ~a.unknown, b1 = b.value & ~b.unknown;
    uint64_t a0 = ~a.value & ~a.unknown, b0 = ~b.value & ~b.unknown;
    uint64_t ones = Op == TALOS_RT_DB_AND ? a1 & b1 : a1 | b1;
    uint64_t zeros = Op == TALOS_RT_DB_AND ? a0 | b0 : a0 & b0;
    return writeWord<Four>(p, data, {ones, ~(ones | zeros)}, mask);
  }
  if (x & mask)
    return writeWord<Four>(p, data, {0, mask});
  uint64_t v = Op == TALOS_RT_DB_ADD   ? a.value + b.value
               : Op == TALOS_RT_DB_SUB ? a.value - b.value
                                       : a.value * b.value;
  return writeWord<Four>(p, data, {v, 0}, mask);
}

template <unsigned Op, bool Four, bool IndexFour>
inline Cursor shiftWord(Cursor p, uint8_t *data) {
  uint64_t mask = p->words.mask;
  Word a = readWord<Four>(data, p->words.lhs, mask);
  Word b = readWord<IndexFour>(data, p->words.rhs, fastMask(p->sourceWidth));
  if (b.unknown)
    return writeWord<Four>(p, data, {0, mask});
  auto shift = [&](uint64_t value) {
    bool over = b.value >= p->width;
    if constexpr (Op == TALOS_RT_DB_SHL)
      return over ? uint64_t{0} : (value << b.value) & mask;
    uint64_t result = over ? 0 : value >> b.value;
    if constexpr (Op == TALOS_RT_DB_ASHR)
      if (value >> (p->width - 1))
        result |= over ? mask : mask & ~(mask >> b.value);
    return result;
  };
  return writeWord<Four>(p, data, {shift(a.value), shift(a.unknown)});
}

template <bool Sign, bool Pair, bool SourceFour, bool Four>
inline Cursor extractWord(Cursor p, uint8_t *data) {
  Word a = readWord<SourceFour>(data, p->extract.input);
  if constexpr (!Four)
    a.value &= ~a.unknown;
  auto extend = [&](uint64_t bits, uint32_t offset) {
    uint64_t result = (bits >> p->extract.low) & p->extract.mask;
    bool negative = Sign && ((bits >> (p->sourceWidth - 1)) & 1);
    if (negative)
      result |= ~p->extract.mask & (Pair ? UINT64_MAX : fastMask(p->width));
    fastStoreWord(data, offset, result);
    if constexpr (Pair)
      fastStoreWord(data, offset + 8, negative ? finalMask(p->width) : 0);
  };
  extend(a.value, p->destination);
  if constexpr (Four)
    extend(a.unknown, p->destination + (Pair ? 16 : 8));
  return p + 1;
}

template <bool Dynamic, bool IndexFour, bool SourceFour, bool Four>
inline Cursor window(Cursor p, uint8_t *data) {
  uint32_t first = p->window.input;
  unsigned shift = 0;
  if constexpr (Dynamic) {
    Word index =
        readWord<IndexFour>(data, p->window.index, fastMask(p->sourceWidth));
    if (index.unknown || (index.value >> (p->sourceWidth - 1)) ||
        index.value >= p->window.inputWidth ||
        p->width > p->window.inputWidth - index.value)
      return nullptr; // The reference pads clipped selections.
    first += static_cast<uint32_t>(index.value / 64 * 8);
    shift = index.value % 64;
  } else {
    shift = p->shift;
  }
  auto load = [&](uint32_t offset) {
    uint64_t bits = fastLoad(data, offset) >> shift;
    if (p->width > 64 - shift)
      bits |= fastLoad(data, offset + 8) << (64 - shift);
    return bits;
  };
  return writeWord<Four>(
      p, data,
      {load(first), SourceFour ? load(first + p->window.planeBytes) : 0},
      fastMask(p->width));
}

template <bool Four> inline Cursor concatWord(Cursor p, uint8_t *data) {
  Word a = readWord<Four>(data, p->words.lhs);
  Word b = readWord<Four>(data, p->words.rhs, fastMask(p->sourceWidth));
  return writeWord<Four>(p, data,
                         {(a.value << p->sourceWidth) | b.value,
                          (a.unknown << p->sourceWidth) | b.unknown},
                         p->words.mask);
}

template <bool Dynamic, bool IndexFour, bool Four>
inline Cursor insertWord(Cursor p, uint8_t *data) {
  Word a = readWord<Four>(data, p->insert.base, fastMask(p->width));
  Word b = readWord<Four>(data, p->insert.part, fastMask(p->sourceWidth));
  unsigned low = p->insert.low;
  if constexpr (Dynamic) {
    Word index = readWord<IndexFour>(data, p->insert.index,
                                     fastMask(p->insert.indexWidth));
    if (index.unknown || (index.value >> (p->insert.indexWidth - 1)))
      return nullptr;
    if (index.value >= p->width)
      return writeWord<Four>(p, data, a);
    low = static_cast<unsigned>(index.value);
  }
  uint64_t keep = ~(fastMask(p->sourceWidth) << low);
  return writeWord<Four>(p, data,
                         {(a.value & keep) | (b.value << low),
                          (a.unknown & keep) | (b.unknown << low)},
                         fastMask(p->width));
}

template <unsigned Mode, bool ConditionFour, bool Four>
inline Cursor selectWord(Cursor p, uint8_t *data) {
  Word c = readWord<ConditionFour>(data, p->select.condition);
  if constexpr (Mode != TALOS_RT_DB_SELECT_BITWISE) {
    if (!(c.unknown & 1))
      return writeWord<Four>(
          p, data,
          readWord<Four>(data, c.value & 1 ? p->select.lhs : p->select.rhs));
    if constexpr (Mode == TALOS_RT_DB_SELECT_BINARY)
      return writeWord<Four>(p, data, {0, fastMask(p->width)});
    c.unknown = UINT64_MAX;
  }
  Word a = readWord<Four>(data, p->select.lhs);
  Word b = readWord<Four>(data, p->select.rhs);
  uint64_t mismatch = a.unknown | b.unknown | (a.value ^ b.value);
  uint64_t pick = c.value & ~c.unknown, other = ~c.value & ~c.unknown;
  return writeWord<Four>(
      p, data,
      {(pick & a.value) | (other & b.value) | (c.unknown & a.value & ~mismatch),
       (pick & a.unknown) | (other & b.unknown) | (c.unknown & mismatch)},
      fastMask(p->width));
}

template <unsigned Op, bool SourceFour, bool Four>
inline Cursor reduceWord(Cursor p, uint8_t *data) {
  Word a = readWord<SourceFour>(data, p->words.lhs, p->words.mask);
  bool one = (a.value & ~a.unknown) != 0;
  bool zero = (~a.value & ~a.unknown & p->words.mask) != 0;
  bool result, x;
  if constexpr (Op == TALOS_RT_DB_REDUCE_AND || Op == TALOS_RT_DB_REDUCE_NAND) {
    x = !zero && a.unknown;
    result = zero == (Op == TALOS_RT_DB_REDUCE_NAND);
  } else if constexpr (Op == TALOS_RT_DB_REDUCE_XOR ||
                       Op == TALOS_RT_DB_REDUCE_XNOR) {
    x = a.unknown != 0;
    result =
        bool(__builtin_parityll(a.value)) != (Op == TALOS_RT_DB_REDUCE_XNOR);
  } else {
    x = Op != TALOS_RT_DB_REDUCE_IS_TRUE && !one && a.unknown;
    result = one != (Op == TALOS_RT_DB_REDUCE_NOR ||
                     Op == TALOS_RT_DB_REDUCE_LOGICAL_NOT);
  }
  return writeWord<Four>(p, data, {!x && result, x});
}

// A known mismatch decides logical equality even when other bits are X/Z
// (IEEE 1800-2023 L17964-17970).
template <bool Invert, bool SourceFour, bool Four>
inline Cursor equalPair(Cursor p, uint8_t *data) {
  auto difference = [&](unsigned offset, uint64_t mask) {
    unsigned a = p->words.lhs + offset, b = p->words.rhs + offset;
    uint64_t diff = (fastLoad(data, a) ^ fastLoad(data, b)) & mask;
    uint64_t x = SourceFour
                     ? (fastLoad(data, a + 16) | fastLoad(data, b + 16)) & mask
                     : 0;
    return Word{diff & ~x, x};
  };
  Word lo = difference(0, UINT64_MAX), hi = difference(8, p->words.mask);
  bool mismatch = (lo.value | hi.value) != 0;
  bool x = !mismatch && (lo.unknown | hi.unknown);
  return writeWord<Four>(p, data, {!x && mismatch == Invert, x});
}

template <unsigned Op> inline Word compare(Word a, Word b, unsigned width) {
  uint64_t x = a.unknown | b.unknown;
  uint64_t diff = a.value ^ b.value;
  if constexpr (Op == TALOS_RT_DB_CMP_CASE_EQ || Op == TALOS_RT_DB_CMP_CASE_NE)
    return {(diff == 0 && a.unknown == b.unknown) ==
                (Op == TALOS_RT_DB_CMP_CASE_EQ),
            0};
  if constexpr (Op == TALOS_RT_DB_CMP_CASEZ_EQ ||
                Op == TALOS_RT_DB_CMP_CASEXZ_EQ) {
    uint64_t ignore = Op == TALOS_RT_DB_CMP_CASEZ_EQ
                          ? (a.unknown & a.value) | (b.unknown & b.value)
                          : x;
    return {((diff | (a.unknown ^ b.unknown)) & ~ignore) == 0, 0};
  }
  if constexpr (Op == TALOS_RT_DB_CMP_EQ || Op == TALOS_RT_DB_CMP_NE ||
                Op == TALOS_RT_DB_CMP_WILD_EQ ||
                Op == TALOS_RT_DB_CMP_WILD_NE) {
    constexpr bool wild =
        Op == TALOS_RT_DB_CMP_WILD_EQ || Op == TALOS_RT_DB_CMP_WILD_NE;
    constexpr bool invert =
        Op == TALOS_RT_DB_CMP_NE || Op == TALOS_RT_DB_CMP_WILD_NE;
    bool mismatch = (diff & ~x) != 0;
    bool ambiguous = !mismatch && (wild ? a.unknown & ~b.unknown : x);
    return {!ambiguous && mismatch == invert, ambiguous};
  }
  if (x)
    return {0, 1};
  if constexpr (Op >= TALOS_RT_DB_CMP_SLT && Op <= TALOS_RT_DB_CMP_SGE) {
    a.value ^= uint64_t{1} << (width - 1);
    b.value ^= uint64_t{1} << (width - 1);
  }
  if constexpr (Op == TALOS_RT_DB_CMP_ULT || Op == TALOS_RT_DB_CMP_SLT)
    return {a.value < b.value, 0};
  if constexpr (Op == TALOS_RT_DB_CMP_ULE || Op == TALOS_RT_DB_CMP_SLE)
    return {a.value <= b.value, 0};
  if constexpr (Op == TALOS_RT_DB_CMP_UGT || Op == TALOS_RT_DB_CMP_SGT)
    return {a.value > b.value, 0};
  return {a.value >= b.value, 0};
}

template <unsigned Op, bool SourceFour, bool Four>
inline Cursor compareWord(Cursor p, uint8_t *data) {
  Word a = readWord<SourceFour>(data, p->words.lhs, p->words.mask);
  Word b = readWord<SourceFour>(data, p->words.rhs, p->words.mask);
  return writeWord<Four>(p, data, compare<Op>(a, b, p->sourceWidth));
}

template <unsigned Op, bool SourceFour, bool Four>
inline Cursor compareBranch(Cursor p, uint8_t *data, Loop *loop) {
  Word a = readWord<SourceFour>(data, p->words.lhs, p->words.mask);
  Word b = readWord<SourceFour>(data, p->words.rhs, p->words.mask);
  Word result = compare<Op>(a, b, p->sourceWidth);
  if (result.value || (Four && result.unknown))
    return loop->base + p[1].jump.target;
  return p + 2;
}

/// The handle register fields: kind, base, start, end.
struct FastHandle {
  uint32_t kind;
  uint64_t base;
  int64_t start, end;
};

inline FastHandle fastHandle(const uint8_t *data, uint32_t offset) {
  FastHandle handle;
  std::memcpy(&handle.kind, data + offset, 4);
  std::memcpy(&handle.base, data + offset + 8, 8);
  std::memcpy(&handle.start, data + offset + 16, 8);
  std::memcpy(&handle.end, data + offset + 24, 8);
  return handle;
}

/// Whether a store marked TALOS_RT_DB_STORE_STATE_VPI_GATE_SITE, whose
/// immediate is its site, drives an output of a gate VPI gave delays (IEEE
/// 1800-2023 38.32): the only stores that go through a gate's inertial site.
/// One byte by site decides it.
inline bool vpiGateSiteWritten(const talos_rt_context *context, uint64_t site) {
  const VPIGateDelayState *gates = context->vpiGateDelays.get();
  return gates && site < gates->writtenSites.size() &&
         gates->writtenSites[site];
}

/// Resolves a static state for this access, caching the result. The caller
/// holds the context mutex. Returns false when the state is unknown or out of
/// the execution's state planes (the general path reports the error).
inline bool fastStaticState(StaticView &view, talos_rt_context *context,
                            uint32_t id) {
  if (view.id == id && id != 0)
    return true;
  auto found = context->nativeStaticStates.find(id);
  if (found == context->nativeStaticStates.end() || !context->execution ||
      found->second.bitOffset > context->execution->state_bit_count ||
      found->second.bitWidth >
          context->execution->state_bit_count - found->second.bitOffset)
    return false;
  view.id = id;
  view.offset = found->second.bitOffset;
  view.width = found->second.bitWidth;
  return true;
}

/// Resolves a canonical (not local, not automatic) state view of `width`
/// bits for a scalar access: its first bit in the canonical planes and the
/// handle the access publishes under. The caller holds the context mutex.
inline bool fastCanonicalView(StaticView &view, talos_rt_context *context,
                              const FastHandle &handle, uint64_t width,
                              uint64_t &storageBit, uint64_t &published) {
  uint32_t id = 0;
  int64_t begin = 0;
  bool boundedStatic = decodeStaticHandle(handle.base, id, begin);
  if (!boundedStatic)
    begin = static_cast<int64_t>(handle.base);
  if (begin > handle.end || handle.start < 0 || handle.start < begin ||
      handle.start > handle.end ||
      width > static_cast<uint64_t>(handle.end - handle.start))
    return false;
  uint64_t absolute = static_cast<uint64_t>(handle.start);
  uint64_t available = context->stateValue.size() * 64;
  storageBit = absolute;
  if (boundedStatic) {
    if (!fastStaticState(view, context, id))
      return false;
    available = view.width;
    storageBit = view.offset + absolute;
  }
  if (absolute > available || width > available - absolute ||
      storageBit + width > context->stateValue.size() * 64 ||
      storageBit + width > context->stateUnknown.size() * 64)
    return false;
  published = boundedStatic ? encodeStaticHandle(id, handle.start) : absolute;
  return true;
}

// Private interpreter control result, consumed at the activation boundary.
static constexpr talos_rt_status kFinishedPublication = -1;

static bool canPublishToVPI(const talos_rt_context *context) {
  if (!context || !context->execution)
    return false;
  auto flags = context->execution->flags;
  return (flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS) ||
         ((flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) &&
          (flags & TALOS_RT_EXECUTION_VPI_READ) &&
          !(flags & TALOS_RT_EXECUTION_DPI_EXPORTS));
}

// A run holds the context lock through consecutive register operations,
// releasing it before any general instruction. Plane pointers are never
// cached across a publication or a return to the general interpreter.
struct Access {
  uint64_t at, published;
  NativeAutomaticState *automatic = nullptr;
};

inline bool resolveAccess(Loop *loop, StaticView &view, FastHandle h,
                          uint32_t width, Access &access) {
  if (h.start < 0 || h.start > h.end ||
      width > static_cast<uint64_t>(h.end - h.start))
    return false;
  auto *context = loop->context;
  if (h.kind == (TALOS_RT_DESCRIPTOR_STORAGE | kAutomaticHandleKind)) {
    uint32_t id;
    int64_t begin;
    if (!decodeAutomaticHandle(h.base, id, begin) || h.start < begin)
      return false;
    auto it = context->nativeAutomaticStates.find(id);
    if (it == context->nativeAutomaticStates.end())
      return false;
    auto &state = it->second;
    uint64_t end = static_cast<uint64_t>(h.start) + width;
    uint64_t bytes = (end + 7) / 8;
    if (end > state.bitWidth || bytes > state.value.size() ||
        (!state.unknown.empty() && bytes > state.unknown.size()))
      return false;
    access.automatic = &state;
    access.at = static_cast<uint64_t>(h.start);
    access.published =
        (h.base & ~uint64_t{UINT32_MAX}) | static_cast<uint32_t>(h.start);
    return true;
  }
  if (h.kind < TALOS_RT_DESCRIPTOR_STORAGE ||
      h.kind > TALOS_RT_DESCRIPTOR_DRIVER)
    return false;
  return fastCanonicalView(view, context, h, width, access.at,
                           access.published);
}

inline Word readStateWord(const talos_rt_context *context, const Access &access,
                          uint64_t at, unsigned bits) {
  if (auto *a = access.automatic)
    return {loadPackedBytes(a->value.data(), at, bits),
            a->unknown.empty() ? 0
                               : loadPackedBytes(a->unknown.data(), at, bits)};
  return {loadPackedBits(context->stateValue, at, bits),
          loadPackedBits(context->stateUnknown, at, bits)};
}

// The common state reference starts at offset zero in an immutable
// registration. A frame restore may substitute another object on the next
// activation. Check the actual base and bounds before using the cached
// coordinates. No pointer into either plane survives a publication.
inline bool directWord(Loop *loop, const StaticView &view, FastHandle h,
                       unsigned width, uint64_t &at) {
  if (!loop->fullPlanes || !view.id ||
      h.base != encodeStaticHandle(view.id, 0) || h.start < 0 ||
      h.start > h.end || width > static_cast<uint64_t>(h.end - h.start) ||
      static_cast<uint64_t>(h.start) + width > view.width)
    return false;
  at = view.offset + static_cast<uint64_t>(h.start);
  return (at & 63) + width <= 64;
}

inline Word directRead(const Loop *loop, uint64_t at, unsigned shift,
                       uint64_t mask) {
  return {(loop->values[at / 64] >> shift) & mask,
          loop->unknown ? (loop->unknown[at / 64] >> shift) & mask : 0};
}

inline void directWrite(CanonicalLimb *plane, uint64_t at, uint64_t mask,
                        uint64_t value) {
  unsigned shift = at % 64;
  auto &word = plane[at / 64];
  word = (word & ~(mask << shift)) | (value << shift);
}

template <bool Four>
inline __attribute__((always_inline)) Cursor loadState(Cursor p, uint8_t *data,
                                                       Loop *loop,
                                                       FastHandle h) {
  if (!loop->plainReads)
    return nullptr;
  auto &view = loop->views[p->state.cache];
  uint64_t at;
  if (h.kind >= TALOS_RT_DESCRIPTOR_STORAGE &&
      h.kind <= TALOS_RT_DESCRIPTOR_DRIVER &&
      directWord(loop, view, h, p->width, at))
    return writeWord<Four>(p, data,
                           directRead(loop, at, at % 64, fastMask(p->width)));
  Access access;
  if (!resolveAccess(loop, view, h, p->width, access))
    return nullptr;
  return writeWord<Four>(
      p, data, readStateWord(loop->context, access, access.at, p->width));
}

template <bool Four>
inline Cursor loadWide(Cursor p, uint8_t *data, Loop *loop) {
  const auto &w = p->wide;
  FastHandle h = fastHandle(data, w.handle);
  Access access;
  if (!loop->plainReads ||
      !resolveAccess(loop, loop->views[w.cache], h, w.bits, access))
    return nullptr;
  uint64_t plane = limbCount(w.bits) * 8;
  for (uint64_t bit = 0; bit < w.bits; bit += 64) {
    Word word = readStateWord(loop->context, access, access.at + bit,
                              std::min<uint64_t>(64, w.bits - bit));
    auto offset = p->destination + bit / 8;
    fastStoreWord(data, offset, Four ? word.value : word.value & ~word.unknown);
    if constexpr (Four)
      fastStoreWord(data, offset + plane, word.unknown);
  }
  return p + 1;
}

// The mirror can be stale even on an equal write. A shared plane with
// neither schedule nor unknown summary already contains the stored value.
inline bool needsMirror(const talos_rt_context *c) {
  return c->nativeStateValue &&
         (c->nativeSchedulePlan || c->nativeUnknownSummary ||
          reinterpret_cast<const uint8_t *>(c->stateValue.data()) !=
              c->nativeStateValue ||
          reinterpret_cast<const uint8_t *>(c->stateUnknown.data()) !=
              c->nativeStateUnknown);
}

inline void checkPlanes(Loop *loop) {
  auto *c = loop->context;
  loop->plainReads =
      !(c->observerForcesCanonicalPlane && c->conditionPublication);
  loop->plainWrites = c->activeExecRegion != TALOS_RT_REGION_POSTPONED &&
                      !talos_rt_has_conditional_signal_waiters(c) &&
                      c->forceMask.empty() && c->assignMask.empty();
  loop->mirror = needsMirror(c);
  loop->values = c->stateValue.data();
  loop->unknown = c->stateUnknown.data();
  loop->fullPlanes =
      loop->values && c->execution &&
      c->execution->state_bit_count <= c->stateValue.size() * 64 &&
      c->execution->state_bit_count <= c->stateUnknown.size() * 64;
  loop->checkBindings();
}

inline void recordEdges(PackedSignalTransitionBuffer &edges, unsigned bit,
                        unsigned bits, Word old, Word value, uint64_t differs) {
  uint64_t oldZero = ~old.unknown & ~old.value;
  uint64_t oldOne = ~old.unknown & old.value;
  uint64_t newZero = ~value.unknown & ~value.value;
  uint64_t newOne = ~value.unknown & value.value;
  storePackedBytes(edges.changed(), bit, bits, differs);
  storePackedBytes(edges.bitsChanged(), bit, bits, oldOne ^ newOne);
  storePackedBytes(edges.posedge(), bit, bits,
                   differs & ((oldZero & ~newZero) | (old.unknown & newOne)));
  storePackedBytes(edges.negedge(), bit, bits,
                   differs & ((oldOne & ~newOne) | (old.unknown & newZero)));
}

static void publishEdges(Loop *loop, uint64_t published, unsigned width,
                         const uint8_t *changed, const uint8_t *posedge,
                         const uint8_t *negedge, const uint8_t *converted) {
  auto *c = loop->context;
  uint64_t sequence = 0;
  if (!talos_rt_publish_signal_transition_batch_unlocked(
          c, published, width, changed, posedge, negedge, 0, &sequence, nullptr,
          nullptr, nullptr, nullptr, converted)) {
    loop->status = c->schedulerStatus;
    return;
  }
  talos_rt_invalidate_signal_snapshots_unlocked(c, published, width);
  if (!talos_rt_notify_observer_signal_unlocked(c, published, width)) {
    loop->status = c->schedulerStatus;
    return;
  }
  checkPlanes(loop);
  if (++c->schedulerEpoch == 0)
    c->schedulerEpoch = 1;
}

// All words belong to one assignment. Compute the complete transition
// before notifying observers. This bound keeps all three masks inline.
template <bool Four, bool Continuous>
inline Cursor storeWide(Cursor p, uint8_t *data, Loop *loop) {
  auto *c = loop->context;
  auto &s = p->state;
  FastHandle h = fastHandle(data, s.handle);
  Access access;
  if (!loop->plainWrites ||
      (h.kind & ~kAutomaticHandleKind) != TALOS_RT_DESCRIPTOR_STORAGE ||
      !resolveAccess(loop, loop->views[s.cache], h, p->width, access))
    return nullptr;
  if constexpr (Continuous)
    if (!access.automatic && c->continuousMask.empty())
      return nullptr;
  PackedSignalTransitionBuffer edges(p->width);
  uint32_t plane = limbCount(p->width) * 8;
  bool changed = false;
  for (uint32_t bit = 0; bit < p->width; bit += 64) {
    unsigned bits = std::min<unsigned>(64, p->width - bit);
    uint64_t mask = fastMask(bits);
    uint64_t at = access.at + bit;
    uint32_t offset = s.value + bit / 8;
    Word value = {fastLoad(data, offset) & mask,
                  Four ? fastLoad(data, offset + plane) & mask : 0};
    Word old = readStateWord(c, access, at, bits);
    if constexpr (Continuous)
      if (!access.automatic) {
        storePackedBits(c->continuousValue, at, bits, value.value);
        storePackedBits(c->continuousUnknown, at, bits, value.unknown);
        storePackedBits(c->continuousMask, at, bits, mask);
      }
    uint64_t differs =
        (old.value ^ value.value) | (old.unknown ^ value.unknown);
    if (!differs)
      continue;
    if (auto *a = access.automatic) {
      storePackedBytes(a->value.data(), at, bits, value.value);
      if (!a->unknown.empty())
        storePackedBytes(a->unknown.data(), at, bits, value.unknown);
    } else {
      storePackedBits(c->stateValue, at, bits, value.value);
      storePackedBits(c->stateUnknown, at, bits, value.unknown);
    }
    changed = true;
    recordEdges(edges, bit, bits, old, value, differs);
  }
  if (!access.automatic && loop->mirror)
    talos_rt_sync_native_state_range_unlocked(c, access.at, p->width);
  if (changed) {
    publishEdges(loop, access.published, p->width, edges.changed(),
                 edges.posedge(), edges.negedge(), edges.bitsChanged());
    if (loop->status != TALOS_RT_OK)
      return nullptr;
  }
  return p + 1;
}

// Fast wide store for real-bearing aggregates whose real leaves are all
// ordinary non-zero, non-NaN values (where IEEE 754 numeric equality matches
// bitwise equality). Any +/-0.0 or NaN leaf declines before writing and falls
// back to the general interpreter's real-span reconciliation.
template <bool Four, bool Continuous>
inline Cursor storeWideReal(Cursor p, uint8_t *data, Loop *loop) {
  auto *c = loop->context;
  // When nothing in the context can observe transitions, bitwise storage
  // already writes the exact IEEE 754 bit pattern of every real leaf.
  bool unwatched = !c->liveSignalSubscriptions && !c->nativeSchedulePlan &&
                   !c->signalDiagnosticsEnabled && !c->wakeupCheck &&
                   staticOnlyPublicationEnvironment(c);
  if (!unwatched) {
    const uint8_t *entry = loop->constants + p->destination;
    const uint8_t *valueBytes = data + p->state.value;
    for (uint32_t i = 0, n = p->sourceWidth; i != n; ++i, entry += 24) {
      uint64_t offset = 0, stride = 0;
      uint32_t repeat = 0;
      uint16_t width = 0;
      std::memcpy(&offset, entry, 8);
      std::memcpy(&stride, entry + 8, 8);
      std::memcpy(&repeat, entry + 16, 4);
      std::memcpy(&width, entry + 20, 2);
      for (uint32_t r = 0; r < repeat; ++r) {
        uint64_t bit = offset + uint64_t{r} * stride;
        uint64_t bits = 0;
        if ((bit & 7) == 0) {
          if (width == 64) {
            std::memcpy(&bits, valueBytes + bit / 8, 8);
          } else {
            uint32_t v = 0;
            std::memcpy(&v, valueBytes + bit / 8, 4);
            bits = v;
          }
        } else {
          bits = loadPackedBytes(valueBytes, bit, width);
        }
        if (realBitsSpecial(bits, width))
          return nullptr;
      }
    }
  }
  return storeWide<Four, Continuous>(p, data, loop);
}

template <bool Four, bool Publish, bool Continuous, bool Bound = false,
          bool Slice = false>
inline __attribute__((always_inline)) Cursor storeState(Cursor p, uint8_t *data,
                                                        Loop *loop,
                                                        FastHandle h) {
  auto *c = loop->context;
  if constexpr (Bound) {
    if (!loop->boundWrites)
      return nullptr;
  } else if (!loop->plainWrites ||
             (h.kind & ~kAutomaticHandleKind) != TALOS_RT_DESCRIPTOR_STORAGE)
    return nullptr;
  uint64_t at = 0;
  uint64_t mask = Bound ? p->boundStore.mask : fastMask(p->width);
  Word value =
      readWord<Four>(data, Bound ? p->storeValue : p->state.value, mask);
  Word old;
  uint64_t differs, published;
  auto &view = loop->views[Bound ? p->boundStore.cache : p->state.cache];
  if (Bound || (h.kind == TALOS_RT_DESCRIPTOR_STORAGE &&
                directWord(loop, view, h, p->width, at))) {
    if constexpr (Bound)
      at = p->boundStore.bit;
    old = directRead(loop, at, Bound ? p->shift : at % 64, mask);
    differs = (value.value ^ old.value) | (value.unknown ^ old.unknown);
    if constexpr (Continuous) {
      if (c->continuousMask.empty())
        return nullptr;
      directWrite(c->continuousValue.data(), at, mask, value.value);
      if (auto *x = c->continuousUnknown.data())
        directWrite(x, at, mask, value.unknown);
      c->continuousMask[at / 64] |= mask << (at % 64);
    }
    if (differs) {
      directWrite(loop->values, at, mask, value.value);
      if (loop->unknown)
        directWrite(loop->unknown, at, mask, value.unknown);
    }
    published = encodeStaticHandle(
        view.id, Bound ? static_cast<int64_t>(at - view.offset) : h.start);
  } else {
    Access access;
    if (!resolveAccess(loop, view, h, p->width, access))
      return nullptr;
    at = access.at;
    old = readStateWord(c, access, at, p->width);
    differs = (value.value ^ old.value) | (value.unknown ^ old.unknown);
    if (auto *a = access.automatic) {
      if (differs) {
        storePackedBytes(a->value.data(), at, p->width, value.value);
        if (!a->unknown.empty())
          storePackedBytes(a->unknown.data(), at, p->width, value.unknown);
      }
    } else {
      if constexpr (Continuous) {
        if (c->continuousMask.empty())
          return nullptr;
        storePackedBits(c->continuousValue, at, p->width, value.value);
        storePackedBits(c->continuousUnknown, at, p->width, value.unknown);
        storePackedBits(c->continuousMask, at, p->width, mask);
      }
      if (differs) {
        storePackedBits(c->stateValue, at, p->width, value.value);
        storePackedBits(c->stateUnknown, at, p->width, value.unknown);
      }
    }
    published = access.published;
  }
  if (loop->mirror && (Bound || h.kind == TALOS_RT_DESCRIPTOR_STORAGE)) {
    if (!c->nativeSchedulePlan && !c->nativeUnknownSummary &&
        (c->nativeStateUnknown || c->twoState()) &&
        at + p->width <= c->nativeStateBitCount) {
      storePackedBytes(c->nativeStateValue, at, p->width,
                       loop->values ? value.value : 0);
      storePackedBytes(c->nativeStateUnknown, at, p->width,
                       loop->unknown ? value.unknown : 0);
    } else
      talos_rt_sync_native_state_range_unlocked(c, at, p->width);
  }

  if (differs && !c->nativeSchedulePlan && !c->signalDiagnosticsEnabled &&
      talos_rt_transition_unconsumed_unlocked(c, published)) {
    if (++c->schedulerEpoch == 0)
      c->schedulerEpoch = 1;
  } else if (differs) {
    // All four masks fit in words. Keep their original coordinates, even
    // for an unaligned store (6.11.2, 9.4.2).
    uint64_t oldZero = ~old.unknown & ~old.value;
    uint64_t oldOne = ~old.unknown & old.value;
    uint64_t newZero = ~value.unknown & ~value.value;
    uint64_t newOne = ~value.unknown & value.value;
    uint64_t rise = differs & ((oldZero & ~newZero) | (old.unknown & newOne));
    uint64_t fall = differs & ((oldOne & ~newOne) | (old.unknown & newZero));
    uint64_t converted = oldOne ^ newOne;
    auto bytes = [](const uint64_t &word) {
      return reinterpret_cast<const uint8_t *>(&word);
    };
    publishEdges(loop, published, p->width, bytes(differs), bytes(rise),
                 bytes(fall), bytes(converted));
    if (loop->status != TALOS_RT_OK)
      return nullptr;
  }
  if (!Bound && (p->state.flags & TALOS_RT_DB_STORE_STATE_CHANGED)) {
    const auto &s = p->state;
    bool reported =
        differs && !(s.flags & TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION);
    fastStoreWord(data, p->destination, reported);
    if (s.changeFour)
      fastStoreWord(data, p->destination + 8, 0);
  }
  if (Publish || (Bound && loop->publicationFences))
    if (talos_rt_v1_scheduler_termination_requested(c)) {
      loop->status = kFinishedPublication;
      return nullptr;
    }
  return p + (Slice ? 2 : 1);
}

inline bool containsFrame(const Loop *loop, uint32_t offset, uint32_t size) {
  return loop->frame && uint64_t{offset} + size <= loop->frameSize;
}

template <bool Load, bool Partial = false>
inline Cursor frameCopy(Cursor p, uint8_t *data, Loop *loop) {
  auto &f = p->frame;
  if (!containsFrame(loop, f.offset, f.size))
    return nullptr;
  uint8_t *slot = loop->frame + f.offset;
  uint8_t *value = data + p->destination;
  if constexpr (Partial)
    std::memset(value + f.size, 0, f.registerSize - f.size);
  std::memcpy(Load ? value : slot, Load ? slot : value, f.size);
  return p + 1;
}

template <bool Load>
inline Cursor splitFrame(Cursor p, uint8_t *data, Loop *loop) {
  auto &f = p->frame;
  if (!containsFrame(loop, f.offset, f.size))
    return nullptr;
  uint8_t *slot = loop->frame + f.offset;
  uint8_t *value = data + p->destination;
  if constexpr (Load)
    std::memset(value, 0, f.registerSize);
  for (unsigned plane = 0; plane != 2; ++plane) {
    auto *to = value + plane * (f.registerSize / 2);
    auto *from = slot + static_cast<uint64_t>(plane) * f.displacement;
    std::memcpy(Load ? to : from, Load ? from : to, f.size / 2);
  }
  return p + 1;
}

inline Cursor makeHandle(Cursor p, uint8_t *data, Loop *loop) {
  const auto &i = loop->instructions[p - loop->base];
  auto *c = loop->context;
  auto &view = loop->views[p->handle.cache];
  // The canonical id for these fixed coordinates can change only when a
  // new registration overlaps them. Registration is append-only under the
  // context lock. Before the first one the global coordinates are exact.
  if (view.registrations != c->nativeStaticStates.size()) {
    uint64_t canonical =
        talos_rt_canonical_state_handle_unlocked(c, i.immediate, i.source1);
    uint32_t id;
    int64_t offset;
    if (decodeStaticHandle(canonical, id, offset) && offset == 0) {
      if (!fastStaticState(view, c, id) || view.width != i.source1)
        return nullptr;
    } else {
      view.id = 0;
    }
    view.registrations = static_cast<uint32_t>(c->nativeStaticStates.size());
  }
  uint64_t base = view.id ? encodeStaticHandle(view.id, 0) : i.immediate;
  uint64_t start = view.id ? 0 : i.immediate;
  fastStoreWord(data, p->destination, i.source0);
  fastStoreWord(data, p->destination + 8, base);
  fastStoreWord(data, p->destination + 16, start);
  fastStoreWord(data, p->destination + 24, start + i.source1);
  return p + 1;
}

// Keep the cache hit in the threaded handler. An out-of-line call here
// would spill the cursor, frame, loop and dispatch table on every restore.
inline __attribute__((always_inline)) Cursor loadHandle(Cursor p, uint8_t *data,
                                                        Loop *loop) {
  auto &op = p->handle;
  if (!containsFrame(loop, op.offset, 8))
    return nullptr;
  uint64_t stable = fastLoad(loop->frame, op.offset);
  uint32_t kind = op.descriptor;
  uint32_t id;
  int64_t start;
  uint64_t base;
  int64_t end;
  StaticView &view = loop->views[op.cache];
  if (view.id && stable == encodeStaticHandle(view.id, 0) &&
      op.bits <= view.width && view.width <= INT64_MAX) {
    base = stable;
    start = 0;
    end = op.bits;
  } else if (decodeStaticHandle(stable, id, start)) {
    if (kind > TALOS_RT_DESCRIPTOR_DRIVER)
      return nullptr;
    if (view.id != id) {
      auto it = loop->context->nativeStaticStates.find(id);
      if (it == loop->context->nativeStaticStates.end())
        return nullptr;
      view = {id, 0, it->second.bitOffset, it->second.bitWidth};
    }
    if (start < 0 || view.width > INT64_MAX ||
        start + op.bits > static_cast<int64_t>(view.width))
      return nullptr;
    base = stable;
    end = start + op.bits;
  } else if (!isDynamicEventHandle(kind, stable) &&
             decodeGlobalHandle(stable, start)) {
    base = stable;
    end = start + (kind <= TALOS_RT_DESCRIPTOR_DRIVER ? op.bits : 1);
    if (kind <= TALOS_RT_DESCRIPTOR_DRIVER &&
        (!loop->context->execution ||
         static_cast<uint64_t>(end) >
             loop->context->execution->state_bit_count))
      return nullptr;
  } else {
    return nullptr;
  }
  fastStoreWord(data, p->destination, kind);
  fastStoreWord(data, p->destination + 8, base);
  fastStoreWord(data, p->destination + 16, start);
  fastStoreWord(data, p->destination + 24, end);
  return p + 1;
}

// Canonical frames store one word per handle, scratch stores four.
// A run owns an immutable expansion followed by the exact input words
// which produced it. A miss resumes at the original LOAD_FRAME.
constexpr unsigned handleBytes = 4 * sizeof(uint64_t);
inline Cursor loadHandles(Cursor p, uint8_t *data, Loop *loop) {
  auto offset = loop->instructions[p - loop->base].immediate;
  unsigned count = p->bytes.size / handleBytes;
  unsigned size = count * sizeof(uint64_t);
  if (!containsFrame(loop, offset, size) ||
      std::memcmp(loop->frame + offset, p->bytes.data + p->bytes.size, size))
    return nullptr;
  std::memcpy(data + p->destination, p->bytes.data, p->bytes.size);
  return p + count;
}

// The expansion and key are immutable. A miss resumes the original frame
// loads and disables all consumers until another whole restore succeeds.
inline Cursor restoreBindings(Cursor p, uint8_t *data, Loop *loop) {
  Cursor next = loadHandles(p, data, loop);
  loop->restored = next != nullptr;
  loop->checkBindings();
  return next;
}

template <bool Slice, bool Four>
inline Cursor boundLoad(Cursor p, uint8_t *data, Loop *loop) {
  if (!loop->boundReads)
    return nullptr;
  auto index = p->boundLoad.limb;
  Word value{loop->values[index] >> p->shift,
             loop->unknown ? loop->unknown[index] >> p->shift : 0};
  return writeWord<Four>(p, data, value, p->boundLoad.mask) + Slice;
}

inline Cursor storeHandle(Cursor p, uint8_t *data, Loop *loop) {
  uint64_t stable;
  if (!containsFrame(loop, p->handle.offset, 8) ||
      !encodeCanonicalHandle(data + p->destination, stable))
    return nullptr;
  fastStoreWord(loop->frame, p->handle.offset, stable);
  return p + 1;
}

template <bool Dynamic, bool IndexFour>
inline __attribute__((always_inline)) Cursor offsetHandle(Cursor p,
                                                          uint8_t *data) {
  auto &s = p->slice;
  FastHandle handle = fastHandle(data, s.base);
  uint64_t offset = s.low;
  if constexpr (Dynamic) {
    Word index = readWord<IndexFour>(data, s.index, fastMask(p->sourceWidth));
    if (index.unknown || (index.value >> (p->sourceWidth - 1)))
      return nullptr;
    offset = index.value;
  }
  if (handle.start < 0 || handle.start >= handle.end)
    return nullptr;
  uint64_t available = handle.end - handle.start;
  if (offset >= available || s.bits > available - offset)
    return nullptr;
  int64_t start = handle.start + static_cast<int64_t>(offset);
  int64_t begin = 0;
  uint32_t id;
  uint64_t base;
  if (handle.kind & kAutomaticHandleKind) {
    if (!decodeAutomaticHandle(handle.base, id, begin))
      return nullptr;
    base = encodeAutomaticHandle(id, start);
  } else if (decodeStaticHandle(handle.base, id, begin)) {
    base = encodeStaticHandle(id, start);
  } else {
    begin = static_cast<int64_t>(handle.base);
    base = static_cast<uint64_t>(start);
  }
  if (start < begin || base == UINT64_MAX)
    return nullptr;
  fastStoreWord(data, p->destination, fastLoad(data, s.base));
  fastStoreWord(data, p->destination + 8, base);
  fastStoreWord(data, p->destination + 16, start);
  fastStoreWord(data, p->destination + 24, start + s.bits);
  return p + 1;
}

template <bool Four, bool Export>
inline __attribute__((always_inline)) Cursor handleID(Cursor p, uint8_t *data,
                                                      Loop *loop) {
  FastHandle h = fastHandle(data, p->words.lhs);
  uint64_t stable;
  if (h.start == kInvalidHandleStart ||
      !encodeCanonicalHandle(data + p->words.lhs, stable))
    return nullptr;
  if constexpr (Export) {
    const auto &slot = p[1].frame;
    if (!containsFrame(loop, slot.offset, slot.size))
      return nullptr;
    auto *address = loop->frame + slot.offset;
    fastStoreWord(address, 0, stable);
    if constexpr (Four)
      fastStoreWord(address, 8, 0);
    return p + 2;
  }
  return writeWord<Four>(p, data, {stable, 0});
}

template <bool Slice, bool Load, bool Four, bool Publish = false,
          bool Continuous = false>
inline __attribute__((always_inline)) Cursor stateWord(Cursor p, uint8_t *data,
                                                       Loop *loop) {
  FastHandle h;
  if constexpr (Slice) {
    const auto &s = p->slice;
    h = fastHandle(data, s.base);
    if (h.start < 0 || h.start > h.end ||
        uint64_t{s.low} + s.bits > static_cast<uint64_t>(h.end - h.start))
      return nullptr;
    h.start += s.low;
    if (h.start > INT32_MAX)
      return nullptr;
    // A complete slice has the same storage coordinates as the parent.
    // Failure leaves both instructions to the reference path, in order.
    ++p;
  } else {
    h = fastHandle(data, p->state.handle);
  }
  if constexpr (Load)
    return loadState<Four>(p, data, loop, h);
  else
    return storeState<Four, Publish, Continuous>(p, data, loop, h);
}

template <bool Load>
inline Cursor frameRun(Cursor p, uint8_t *data, Loop *loop) {
  if (!containsFrame(loop, p->run.offset, p->run.size))
    return nullptr;
  uint8_t *reg = data + p->destination;
  uint8_t *slot = loop->frame + p->run.offset;
  std::memcpy(Load ? reg : slot, Load ? slot : reg, p->run.size);
  return p + p->run.count;
}

// The wide signed index sequence from Encoder::encodeArrayOffset. A packed
// array inserts a constant and reverse subtraction before the common tail.
namespace array_index {
enum Step : unsigned {
  Narrow,
  Extend,
  Fits,
  Left,
  Right,
  Lower,
  Upper,
  Distance,
  Inside,
  Valid,
  Scale,
  Multiply,
  Invalid,
  Select,
  Length
};
constexpr unsigned reverseSteps = 2;

template <bool Four> inline Cursor execute(Cursor p, uint8_t *data) {
  const auto &index = p->index;
  auto input = index.input;
  uint64_t coordinate = fastLoad(data, input);
  uint64_t high = fastLoad(data, input + 8);
  uint64_t sign = uint64_t{0} - (coordinate >> 63);
  bool fits = !((sign ^ high) & index.highMask);
  if constexpr (Four)
    fits &= !(fastLoad(data, input + 16) |
              (fastLoad(data, input + 24) & index.highMask));

  // With ordered signed bounds the unsigned distance rejects both sides,
  // even across zero. SUB and MUL on a 64-bit register wrap.
  uint64_t left = p[Left].literal.value;
  uint64_t right = p[Right].literal.value;
  uint64_t ordinal = index.descending ? left - coordinate : coordinate - left;
  uint64_t span = index.descending ? left - right : right - left;
  bool valid = fits && ordinal <= span;
  unsigned extra = index.packed ? reverseSteps : 0;
  if (index.packed)
    ordinal = p[Scale].literal.value - ordinal;
  uint64_t result = valid ? ordinal * p[Scale + extra].literal.value
                          : p[Invalid + extra].literal.value;
  writeWord<Four>(p, data, {result, 0});
  return p + Length + extra;
}
} // namespace array_index

template <bool Limited>
static Cursor runSwitch(Cursor p, uint8_t *data, Loop *loop,
                        StepBudget &budget) {
  do {
    Cursor next = nullptr;
    switch (p->kind) {
#define OP(Name, ...)                                                          \
  case Kind::Name:                                                             \
    next = __VA_ARGS__;                                                        \
    break;
#include "DesignBytecodeOps.def"
#undef OP
    case Kind::Count:
      __builtin_unreachable();
    }
    if (!next)
      return p;
    p = next;
  } while (!Limited || budget.consume());
  loop->status = TALOS_RT_STEP_LIMIT;
  return p;
}

// Clang guarantees a true tail jump here, including in unoptimized builds.
// Keep the switch on targets without a tail-call ABI, including baseline
// WebAssembly. Limited execution uses the same table one instruction at a
// time, so a decline never consumes a second step.
#if defined(__clang__) && !defined(__wasm__) && !defined(_WIN32) &&            \
    (defined(__aarch64__) || defined(__x86_64__))
struct Handlers;
using Handler = Cursor (*)(Cursor, uint8_t *, Loop *, const Handlers *);
struct Handlers {
  Handler entries[static_cast<size_t>(Kind::Count)];
  Handler get(Cursor p) const { return entries[static_cast<size_t>(p->kind)]; }
};

#define OP(Name, ...)                                                          \
  static Cursor run##Name(Cursor p, uint8_t *data, Loop *loop,                 \
                          const Handlers *table) {                             \
    Cursor next = __VA_ARGS__;                                                 \
    if (!next)                                                                 \
      return p;                                                                \
    [[clang::musttail]] return table->get(next)(next, data, loop, table);      \
  }
#include "DesignBytecodeOps.def"
#undef OP
static constexpr Handlers handlers = {{
#define OP(Name, ...) run##Name,
#include "DesignBytecodeOps.def"
#undef OP
}};
#define TALOS_BYTECODE_TAIL_DISPATCH 1
#else
#define TALOS_BYTECODE_TAIL_DISPATCH 0
#endif

static Cursor runFast(Cursor p, uint8_t *data, Loop *loop, StepBudget &budget) {
  std::unique_lock<TalosContextMutex> lock;
  if (loop->views) {
    lock = std::unique_lock<TalosContextMutex>(loop->context->mutex);
    checkPlanes(loop);
  }
  if (budget.limit)
    return runSwitch<true>(p, data, loop, budget);
#if TALOS_BYTECODE_TAIL_DISPATCH
  return handlers.get(p)(p, data, loop, &handlers);
#else
  return runSwitch<false>(p, data, loop, budget);
#endif
}
#undef TALOS_BYTECODE_TAIL_DISPATCH

/// Decode validated operands against the already expanded layout table.
FastOp decodeFastOp(const Image &image, const Function &function,
                    const Layout *layouts, const Instruction &i, FastPlan &plan,
                    bool publish) {
  FastOp op{};
  auto layout = [&](uint32_t reg) {
    return validRegister(function, reg) ? layouts[reg] : Layout{};
  };
  auto numeric = [](Layout r) {
    return (r.kind == TALOS_RT_DBREG_BITS || r.kind == TALOS_RT_DBREG_LOGIC) &&
           r.width && r.size <= UINT32_MAX && r.offset <= UINT32_MAX - r.size &&
           r.size ==
               limbCount(r.width) * (r.kind == TALOS_RT_DBREG_LOGIC ? 16 : 8);
  };
  auto scalar = [&](Layout r) { return numeric(r) && r.width <= 64; };
  // The handle of a managed object is one word.
  auto managed = [](Layout r) {
    return r.kind == TALOS_RT_DBREG_MANAGED && r.width == 64 && r.size == 8 &&
           r.offset <= UINT32_MAX - 8;
  };
  auto handle = [](Layout r) {
    return r.kind == TALOS_RT_DBREG_HANDLE && r.size == 32 &&
           r.offset <= UINT32_MAX - 32;
  };
  auto cache = [&]() {
    plan.views.emplace_back();
    return static_cast<uint32_t>(plan.views.size() - 1);
  };
  Layout dst = layout(i.destination), a = layout(i.source0),
         b = layout(i.source1);
  bool four = dst.kind == TALOS_RT_DBREG_LOGIC;
  bool leftFour = a.kind == TALOS_RT_DBREG_LOGIC;
  bool rightFour = b.kind == TALOS_RT_DBREG_LOGIC;
  uint32_t lhs = static_cast<uint32_t>(a.offset);
  uint32_t rhs = static_cast<uint32_t>(b.offset);
  op.destination = static_cast<uint32_t>(dst.offset);
  op.width = static_cast<uint8_t>(dst.width);
  op.sourceWidth = static_cast<uint8_t>(a.width);
  auto words = [&](Kind kind, uint64_t mask) {
    op.kind = kind;
    op.words = {lhs, rhs, mask};
  };
#define PLANES(Name, Source, Result)                                           \
  ((Source) ? ((Result) ? Kind::Name##44 : Kind::Name##42)                     \
            : ((Result) ? Kind::Name##24 : Kind::Name##22))
  switch (i.opcode) {
  case TALOS_RT_DB_CONSTANT: {
    auto *bytes = image.data + image.constants + i.immediate;
    if (scalar(dst)) {
      op.kind = four ? Kind::Constant4 : Kind::Constant2;
      Word w = readWord<false>(bytes, 0, fastMask(dst.width));
      op.literal = {w.value,
                    four ? fastLoad(bytes, 8) & fastMask(dst.width) : 0};
    } else if (dst.size <= UINT32_MAX && dst.offset <= UINT32_MAX - dst.size) {
      if ((dst.kind == TALOS_RT_DBREG_BITS || four) && dst.width % 64) {
        if (!numeric(dst))
          break;
        uint32_t plane = limbCount(dst.width) * 8;
        uint64_t top = fastLoad(bytes, plane - 8);
        if (four)
          top |= fastLoad(bytes, 2 * plane - 8);
        if (top & ~finalMask(dst.width))
          break;
      }
      op.kind = Kind::Bytes;
      op.bytes = {bytes, static_cast<uint32_t>(dst.size)};
    }
    break;
  }
  case TALOS_RT_DB_MOVE:
    if (scalar(dst) && scalar(a))
      words(four ? Kind::Move4 : Kind::Move2, UINT64_MAX);
    break;
  case TALOS_RT_DB_JUMP:
  case TALOS_RT_DB_BRANCH:
    if ((i.opcode == TALOS_RT_DB_JUMP || scalar(dst)) &&
        i.immediate - function.firstInstruction <= UINT32_MAX) {
      op.kind = i.opcode == TALOS_RT_DB_JUMP ? Kind::Jump
                : four                       ? Kind::Branch4
                                             : Kind::Branch2;
      op.jump = {op.destination,
                 static_cast<uint32_t>(i.immediate - function.firstInstruction),
                 i.source1, i.source0};
    }
    break;
#define BINARY(Name)                                                           \
  case TALOS_RT_DB_##Name:                                                     \
    if (scalar(dst) && scalar(a) &&                                            \
        (i.opcode == TALOS_RT_DB_NOT || scalar(b)))                            \
      words(four ? (dst.width == 64 ? Kind::Name##4 : Kind::Name##4Mask)       \
                 : (dst.width == 64 ? Kind::Name##2 : Kind::Name##2Mask),      \
            fastMask(dst.width));                                              \
    break
    BINARY(NOT);
    BINARY(AND);
    BINARY(OR);
    BINARY(XOR);
    BINARY(ADD);
    BINARY(SUB);
    BINARY(MUL);
#undef BINARY
  case TALOS_RT_DB_SHL:
  case TALOS_RT_DB_LSHR:
  case TALOS_RT_DB_ASHR:
    if (scalar(dst) && scalar(a) && scalar(b)) {
      op.sourceWidth = b.width;
      words(i.opcode == TALOS_RT_DB_SHL    ? PLANES(Shl, four, rightFour)
            : i.opcode == TALOS_RT_DB_LSHR ? PLANES(Lshr, four, rightFour)
                                           : PLANES(Ashr, four, rightFour),
            fastMask(dst.width));
    }
    break;
  case TALOS_RT_DB_COMPARE:
    if (!scalar(dst))
      break;
    if (!i.immediate && managed(a) && managed(b)) {
      if (i.flags == TALOS_RT_DB_CMP_EQ)
        words(PLANES(CmpEQ, leftFour, four), fastMask(64));
      break;
    }
    if (!numeric(a) || !numeric(b))
      break;
    if (a.width <= 64) {
      uint64_t mask = fastMask(a.width);
      // A comparison of padded array elements masks out the bits between them
      // once at decode time so small arrays keep the scalar fast path.
      if (i.immediate) {
        if (i.flags != TALOS_RT_DB_CMP_EQ &&
            i.flags != TALOS_RT_DB_CMP_CASE_EQ)
          break;
        mask = 0;
        uint64_t lane = fastMask(i.auxiliary);
        for (uint64_t bit = 0; bit < a.width; bit += i.immediate)
          mask |= lane << bit;
        mask &= fastMask(a.width);
      }
#define CMP(Name)                                                              \
  case TALOS_RT_DB_CMP_##Name:                                                 \
    words(PLANES(Cmp##Name, leftFour, four), mask);                            \
    break
      switch (i.flags) {
        CMP(EQ);
        CMP(NE);
        CMP(ULT);
        CMP(ULE);
        CMP(UGT);
        CMP(UGE);
        CMP(SLT);
        CMP(SLE);
        CMP(SGT);
        CMP(SGE);
        CMP(CASE_EQ);
        CMP(CASE_NE);
        CMP(WILD_EQ);
        CMP(WILD_NE);
        CMP(CASEZ_EQ);
        CMP(CASEXZ_EQ);
      }
#undef CMP
    } else if (!i.immediate && a.width <= 128 &&
               (i.flags == TALOS_RT_DB_CMP_EQ ||
                i.flags == TALOS_RT_DB_CMP_NE)) {
      words(i.flags == TALOS_RT_DB_CMP_EQ ? PLANES(EqualPair, leftFour, four)
                                          : PLANES(UnequalPair, leftFour, four),
            finalMask(a.width));
    }
    break;
  case TALOS_RT_DB_REDUCE:
    if (scalar(dst) && scalar(a)) {
#define REDUCE(Name)                                                           \
  case TALOS_RT_DB_REDUCE_##Name:                                              \
    words(PLANES(Reduce##Name, leftFour, four), fastMask(a.width));            \
    break
      switch (i.flags) {
        REDUCE(AND);
        REDUCE(OR);
        REDUCE(XOR);
        REDUCE(NAND);
        REDUCE(NOR);
        REDUCE(XNOR);
        REDUCE(IS_TRUE);
        REDUCE(LOGICAL_NOT);
        REDUCE(LOGICAL_VALUE);
      }
#undef REDUCE
    }
    break;
  case TALOS_RT_DB_EXTRACT: {
    if (!numeric(dst) || !numeric(a) ||
        i.flags == TALOS_RT_DB_AGGREGATE_MANAGED)
      break;
    bool sign = i.flags == TALOS_RT_DB_EXTRACT_SIGN_EXTEND;
    if (i.source1 == kInvalidRegister && scalar(a) && dst.width <= 128) {
      if (dst.width > 64)
        op.kind = sign ? PLANES(SignPair, leftFour, four)
                       : PLANES(ExtendPair, leftFour, four);
      else
        op.kind = sign ? PLANES(Sign, leftFour, four)
                       : PLANES(Extract, leftFour, four);
      uint32_t low =
          i.immediate < a.width ? static_cast<uint32_t>(i.immediate) : 0;
      uint32_t count =
          i.immediate < a.width ? std::min(dst.width, a.width - low) : 0;
      op.extract = {lhs, low, fastMask(count)};
    } else if (scalar(dst)) {
      uint32_t plane = limbCount(a.width) * 8;
      if (i.source1 == kInvalidRegister && i.immediate < a.width &&
          dst.width <= a.width - i.immediate) {
        op.kind = PLANES(Window, leftFour, four);
        op.window = {lhs + static_cast<uint32_t>(i.immediate / 64 * 8), 0,
                     a.width, plane};
        op.shift = static_cast<uint8_t>(i.immediate % 64);
      } else if (scalar(b)) {
        op.kind = rightFour ? PLANES(Index4, leftFour, four)
                            : PLANES(Index2, leftFour, four);
        op.window = {lhs, rhs, a.width, plane};
        op.sourceWidth = b.width;
      }
    }
    break;
  }
  case TALOS_RT_DB_CONCAT:
    if (scalar(dst) && scalar(a) && scalar(b)) {
      op.sourceWidth = b.width;
      words(four ? Kind::Concat4 : Kind::Concat2, fastMask(dst.width));
    }
    break;
  case TALOS_RT_DB_SELECT: {
    Layout c = layout(i.source2);
    if (!scalar(dst) || !scalar(a) || !scalar(b) || !scalar(c))
      break;
    bool conditionFour = c.kind == TALOS_RT_DBREG_LOGIC;
    op.kind = i.flags == TALOS_RT_DB_SELECT_FOUR_STATE ? Kind::Merge
              : i.flags == TALOS_RT_DB_SELECT_BITWISE
                  ? PLANES(Bitwise, conditionFour, four)
                  : PLANES(Select, conditionFour, four);
    op.select = {lhs, rhs, static_cast<uint32_t>(c.offset)};
    break;
  }
  case TALOS_RT_DB_INSERT: {
    if (!scalar(dst) || !scalar(a) || !scalar(b) || four != rightFour)
      break;
    op.sourceWidth = b.width;
    if (i.flags == TALOS_RT_DB_INSERT_DYNAMIC) {
      Layout c = layout(i.source2);
      if (!scalar(c))
        break;
      op.kind = PLANES(InsertIndex, c.kind == TALOS_RT_DBREG_LOGIC, four);
      op.insert = {lhs, rhs, static_cast<uint32_t>(c.offset), 0,
                   static_cast<uint8_t>(c.width)};
    } else if (!i.flags) {
      op.kind = four ? Kind::Insert4 : Kind::Insert2;
      op.insert = {lhs, rhs, 0, static_cast<uint8_t>(i.immediate), 0};
    }
    break;
  }
  case TALOS_RT_DB_LOAD_FRAME:
  case TALOS_RT_DB_STORE_FRAME: {
    bool load = i.opcode == TALOS_RT_DB_LOAD_FRAME;
    Layout r = load ? dst : a;
    if (i.immediate > UINT32_MAX || r.size > UINT32_MAX ||
        r.offset > UINT32_MAX - r.size)
      break;
    op.destination = static_cast<uint32_t>(r.offset);
    uint32_t offset = static_cast<uint32_t>(i.immediate);
    if (handle(r)) {
      op.kind = load ? Kind::LoadHandle : Kind::StoreHandle;
      op.handle = {offset, i.flags, i.auxiliary, load ? cache() : 0};
      break;
    }
    uint32_t size = i.auxiliary ? i.auxiliary : static_cast<uint32_t>(r.size);
    bool split = r.kind == TALOS_RT_DBREG_LOGIC;
    uint32_t displacement = split ? (i.source1 ? i.source1 : size / 2) : 0;
    if (split && (!numeric(r) || size % 2))
      break;
    if (size == r.size && (!split || displacement == size / 2))
      op.kind = load ? Kind::LoadFrame : Kind::StoreFrame;
    else if (split)
      op.kind = load ? Kind::LoadSplit : Kind::StoreSplit;
    else
      op.kind = load ? Kind::LoadPartial : Kind::StoreFrame;
    op.frame = {offset, size, displacement, static_cast<uint32_t>(r.size)};
    break;
  }
  case TALOS_RT_DB_MAKE_HANDLE:
    if (handle(dst) && i.source0 <= TALOS_RT_DESCRIPTOR_DRIVER &&
        i.immediate < TALOS_RT_STABLE_HANDLE_DYNAMIC_EVENT_TAG) {
      op.kind = Kind::MakeHandle;
      op.handle = {0, i.source0, i.source1, cache()};
    }
    break;
  case TALOS_RT_DB_HANDLE_OFFSET:
    if (handle(dst) && handle(a)) {
      if (i.source1 == kInvalidRegister && i.immediate <= UINT32_MAX) {
        op.kind = Kind::Offset;
        op.slice = {lhs, i.auxiliary, static_cast<uint32_t>(i.immediate), 0};
      } else if (scalar(b)) {
        op.kind = rightFour ? Kind::Offset4 : Kind::Offset2;
        op.slice = {lhs, i.auxiliary, 0, rhs};
        op.sourceWidth = b.width;
      }
    }
    break;
  case TALOS_RT_DB_HANDLE_ID:
    if (scalar(dst) && handle(a))
      words(four ? Kind::HandleID4 : Kind::HandleID2, UINT64_MAX);
    break;
  case TALOS_RT_DB_LOAD_STATE:
    if (scalar(dst) && handle(a)) {
      op.kind = four ? Kind::LoadState4 : Kind::LoadState2;
      op.state = {lhs, 0, cache(), 0, false};
    } else if (numeric(dst) && handle(a)) {
      op.kind = four ? Kind::LoadWide4 : Kind::LoadWide2;
      op.wide = {lhs, dst.width, cache()};
    }
    break;
  case TALOS_RT_DB_STORE_STATE:
    if (i.auxiliary) {
      if (!publish && handle(a) && numeric(b) && b.width > 64 &&
          b.width <= UINT8_MAX && i.auxiliary <= UINT8_MAX &&
          i.immediate <= UINT32_MAX &&
          !(i.flags & ~TALOS_RT_DB_STORE_STATE_CONTINUOUS)) {
        const uint8_t *entry = image.data + image.constants + i.immediate;
        bool flatSpans = true;
        for (uint32_t s = 0; s != i.auxiliary; ++s, entry += 24) {
          uint16_t spanWidth = read16(entry + 20);
          if (spanWidth != 32 && spanWidth != 64) {
            flatSpans = false;
            break;
          }
        }
        if (flatSpans) {
          op.width = b.width;
          op.sourceWidth = static_cast<uint8_t>(i.auxiliary);
          op.destination = static_cast<uint32_t>(i.immediate);
          op.state = {lhs, rhs, cache(), i.flags, false};
          op.kind = i.flags ? (rightFour ? Kind::ContinuousWideReal4
                                         : Kind::ContinuousWideReal2)
                            : (rightFour ? Kind::StoreWideReal4
                                         : Kind::StoreWideReal2);
        }
      }
      break;
    }
    if (handle(a) && scalar(b) &&
        (!(i.flags & TALOS_RT_DB_STORE_STATE_CHANGED) || scalar(dst)) &&
        !(i.flags & ~(TALOS_RT_DB_STORE_STATE_CHANGED |
                      TALOS_RT_DB_STORE_STATE_CONTINUOUS |
                      TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION))) {
      op.kind = publish ? (rightFour ? Kind::Publish4 : Kind::Publish2)
                        : (rightFour ? Kind::StoreState4 : Kind::StoreState2);
      if (i.flags & TALOS_RT_DB_STORE_STATE_CONTINUOUS)
        op.kind = publish ? (rightFour ? Kind::PublishContinuous4
                                       : Kind::PublishContinuous2)
                          : (rightFour ? Kind::Continuous4 : Kind::Continuous2);
      op.width = b.width;
      op.state = {lhs, rhs, cache(), i.flags, four};
    } else if (!publish && handle(a) && numeric(b) && b.width > 64 &&
               b.width <= UINT8_MAX &&
               !(i.flags & ~TALOS_RT_DB_STORE_STATE_CONTINUOUS)) {
      op.width = b.width;
      op.state = {lhs, rhs, cache(), i.flags, false};
      op.kind =
          i.flags ? (rightFour ? Kind::ContinuousWide4 : Kind::ContinuousWide2)
                  : (rightFour ? Kind::StoreWide4 : Kind::StoreWide2);
    }
    break;
  }
#undef PLANES
  return op;
}

/// Resolve parallel block arguments once. Validated registers are disjoint.
/// A run can copy directly if no earlier destination is a later source.
void resolveFastCopyRuns(const Image &image, const Function &function,
                         std::vector<FastOp> &plan,
                         std::vector<uint32_t> &runs) {
  std::vector<size_t> lastWrite;
  for (size_t index = 0; index != plan.size(); ++index) {
    FastOp &op = plan[index];
    if ((op.kind != Kind::Jump && op.kind != Kind::Branch2 &&
         op.kind != Kind::Branch4) ||
        !op.jump.count)
      continue;
    uint64_t first = op.jump.first, count = op.jump.count;
    bool valid =
        first <= image.operandCount && count <= image.operandCount - first;
    size_t start = runs.size();
    runs.push_back(0);
    if (count > 1 && lastWrite.empty())
      lastWrite.resize(function.layoutCount, SIZE_MAX);
    bool snapshot = false;
    uint64_t total = 0, kept = 0;
    for (uint64_t copy = 0; valid && copy != count; ++copy) {
      auto [destinationRegister, sourceRegister] =
          operandAt(image, first + copy);
      if (!validRegister(function, destinationRegister) ||
          !validRegister(function, sourceRegister)) {
        valid = false;
        break;
      }
      Layout destination = layoutAt(image, function, destinationRegister);
      Layout source = layoutAt(image, function, sourceRegister);
      if (destination.size != source.size || source.size > UINT32_MAX ||
          destination.offset > UINT32_MAX || source.offset > UINT32_MAX) {
        valid = false;
        break;
      }
      // A self-copy after a write restores the original source.
      bool overwritten = count > 1 && lastWrite[sourceRegister] == index;
      if (destinationRegister == sourceRegister && !overwritten)
        continue;
      if (count > 1)
        lastWrite[destinationRegister] = index;
      snapshot |= overwritten;
      total += source.size;
      if (kept) {
        uint32_t *previous = runs.data() + runs.size() - 3;
        uint64_t length = previous[2];
        if (previous[0] + length == destination.offset &&
            previous[1] + length == source.offset &&
            length + source.size <= UINT32_MAX) {
          previous[2] += static_cast<uint32_t>(source.size);
          continue;
        }
      }
      runs.push_back(static_cast<uint32_t>(destination.offset));
      runs.push_back(static_cast<uint32_t>(source.offset));
      runs.push_back(static_cast<uint32_t>(source.size));
      ++kept;
    }
    // One memmove already snapshots its whole source, even for a shift.
    if (snapshot && kept > 1 && total <= kFastWideBytes)
      runs[start] = static_cast<uint32_t>(total);
    if (!valid || (snapshot && kept > 1 && total > kFastWideBytes)) {
      runs.resize(start);
      op = FastOp{};
      continue;
    }
    if (!kept) {
      runs.resize(start);
      continue;
    }
    if (start > UINT32_MAX) {
      runs.resize(start);
      op = FastOp{};
      continue;
    }
    op.jump.first = static_cast<uint32_t>(start);
    op.jump.count = static_cast<uint32_t>(kept);
    op.kind = op.kind == Kind::Jump      ? Kind::JumpMap
              : op.kind == Kind::Branch2 ? Kind::BranchMap2
                                         : Kind::BranchMap4;
  }
}

static Kind sliceKind(Kind kind) {
  switch (kind) {
#define SLICE(Name)                                                            \
  case Kind::Name:                                                             \
    return Kind::Slice##Name
    SLICE(LoadState2);
    SLICE(LoadState4);
    SLICE(StoreState2);
    SLICE(StoreState4);
    SLICE(Continuous2);
    SLICE(Continuous4);
    SLICE(Publish2);
    SLICE(Publish4);
    SLICE(PublishContinuous2);
    SLICE(PublishContinuous4);
#undef SLICE
  default:
    return Kind::General;
  }
}

static Kind binaryKind(Kind kind, bool immediate) {
  switch (kind) {
#define FOLD(Name)                                                             \
  case Kind::Name:                                                             \
  case Kind::Name##Mask:                                                       \
    return immediate ? Kind::Imm##Name : Kind::Forward##Name
    FOLD(AND2);
    FOLD(AND4);
    FOLD(OR2);
    FOLD(OR4);
    FOLD(XOR2);
    FOLD(XOR4);
    FOLD(ADD2);
    FOLD(ADD4);
    FOLD(SUB2);
    FOLD(SUB4);
    FOLD(MUL2);
    FOLD(MUL4);
#undef FOLD
  default:
    return Kind::General;
  }
}

static Kind branchKind(Kind kind) {
  switch (kind) {
#define BRANCH(Name)                                                           \
  case Kind::Cmp##Name:                                                        \
    return Kind::BranchCmp##Name
#define PREDICATE(Name)                                                        \
  BRANCH(Name##22);                                                            \
  BRANCH(Name##24);                                                            \
  BRANCH(Name##42);                                                            \
  BRANCH(Name##44)
    PREDICATE(EQ);
    PREDICATE(NE);
    PREDICATE(ULT);
    PREDICATE(ULE);
    PREDICATE(UGT);
    PREDICATE(UGE);
    PREDICATE(SLT);
    PREDICATE(SLE);
    PREDICATE(SGT);
    PREDICATE(SGE);
    PREDICATE(CASE_EQ);
    PREDICATE(CASE_NE);
    PREDICATE(WILD_EQ);
    PREDICATE(WILD_NE);
    PREDICATE(CASEZ_EQ);
    PREDICATE(CASEXZ_EQ);
#undef PREDICATE
#undef BRANCH
  default:
    return Kind::General;
  }
}

// Build immutable copies for adjacent handle restores. The same decoder
// checks each input as for a single restore. Automatic, clipped, invalid
// and dynamic handles cannot enter the cache. Bind pointers after the
// last growth of the copy-run storage.
static void cacheHandleRuns(Loop &loop, FastPlan &plan,
                            const std::vector<uint8_t> &entry,
                            std::vector<uint32_t> &runs) {
  auto &ops = plan.code;
  std::vector<std::pair<size_t, size_t>> batches;
  for (size_t pc = 0; pc + 1 < ops.size();) {
    const auto &first = ops[pc];
    if (first.kind != Kind::LoadHandle) {
      ++pc;
      continue;
    }
    size_t end = pc + 1;
    while (end < ops.size() && !entry[end] &&
           ops[end].kind == Kind::LoadHandle &&
           first.handle.offset + (end - pc) * sizeof(uint64_t) ==
               ops[end].handle.offset &&
           first.destination + (end - pc) * handleBytes == ops[end].destination)
      ++end;
    size_t count = end - pc;
    if (count > 1 && count <= UINT32_MAX / handleBytes &&
        containsFrame(&loop, first.handle.offset, count * sizeof(uint64_t))) {
      size_t start = runs.size();
      size_t size = count * handleBytes;
      size_t keys = count * sizeof(uint64_t);
      runs.resize(start + (size + keys) / sizeof(uint32_t));
      auto *bytes = reinterpret_cast<uint8_t *>(runs.data() + start);
      bool valid = true;
      for (size_t k = 0; k < count; ++k) {
        FastOp op = ops[pc + k];
        op.destination = static_cast<uint32_t>(k * handleBytes);
        if (!loadHandle(&op, bytes, &loop)) {
          valid = false;
          break;
        }
      }
      if (valid) {
        std::memcpy(bytes + size, loop.frame + first.handle.offset, keys);
        batches.emplace_back(pc, start);
        ops[pc].kind = Kind::LoadHandles;
        ops[pc].bytes = {nullptr, static_cast<uint32_t>(size)};
        plan.folded = true;
      } else {
        runs.resize(start);
      }
    }
    pc = end;
  }
  for (auto [pc, start] : batches)
    ops[pc].bytes.data = reinterpret_cast<const uint8_t *>(runs.data() + start);
}

struct RegisterUse {
  uint32_t block = 0;
  uint8_t count = 0;
  bool liveIn = false;
  uint64_t writes = 0;
};

// Match only decoded, nontrapping scalar operations. The fixed use counts
// below account for every reader of each intermediate, including map inputs.
// Only the final index escapes. Other encodings use the ordinary handlers.
static unsigned foldArrayIndex(FastOp *p, const Instruction *code,
                               const uint8_t *entry, size_t remaining,
                               const std::vector<RegisterUse> &uses) {
  using namespace array_index;
  bool four = p->kind == Kind::Window44;
  if ((!four && p->kind != Kind::Window22) || remaining < Length ||
      p->width != 64 || code[Narrow].immediate ||
      p[Extend].kind != (four ? Kind::SignPair44 : Kind::SignPair22) ||
      code[Extend].immediate ||
      p[Fits].kind != (four ? Kind::EqualPair42 : Kind::EqualPair22))
    return 0;

  auto literal = [&](unsigned n) {
    return p[n].kind == (four ? Kind::Constant4 : Kind::Constant2) &&
           p[n].width == 64 && !p[n].literal.unknown;
  };
  Kind le = four ? Kind::CmpSLE42 : Kind::CmpSLE22;
  Kind ge = four ? Kind::CmpSGE42 : Kind::CmpSGE22;
  Kind sub = four ? Kind::SUB4 : Kind::SUB2;
  bool descending = p[Lower].kind == le;
  if (!literal(Left) || !literal(Right) ||
      p[Lower].kind != (descending ? le : ge) ||
      p[Upper].kind != (descending ? ge : le) || p[Distance].kind != sub ||
      p[Inside].kind != Kind::AND2Mask || p[Valid].kind != Kind::AND2Mask ||
      !literal(Scale))
    return 0;
  uint64_t left = p[Left].literal.value, right = p[Right].literal.value;
  if (descending != (static_cast<int64_t>(left) >= static_cast<int64_t>(right)))
    return 0;
  bool packed = p[Scale + 1].kind == sub;
  unsigned extra = packed ? reverseSteps : 0;
  if (remaining < Length + extra || !literal(Scale + extra) ||
      p[Multiply + extra].kind != (four ? Kind::MUL4 : Kind::MUL2) ||
      !literal(Invalid + extra) ||
      p[Select + extra].kind != (four ? Kind::Select24 : Kind::Select22) ||
      std::any_of(
          entry + 1, entry + Length + extra, [](uint8_t b) { return b != 0; }))
    return 0;

  auto dst = [&](unsigned n) { return code[n].destination; };
  auto inputs = [&](unsigned n, unsigned a, unsigned b) {
    return code[n].source0 == dst(a) && code[n].source1 == dst(b);
  };
  if (code[Extend].source0 != dst(Narrow) ||
      code[Fits].source0 != code[Narrow].source0 ||
      code[Fits].source1 != dst(Extend) || !inputs(Lower, Narrow, Left) ||
      !inputs(Upper, Narrow, Right) ||
      !inputs(Distance, descending ? Left : Narrow,
              descending ? Narrow : Left) ||
      !inputs(Inside, Lower, Upper) || !inputs(Valid, Inside, Fits) ||
      dst(Valid) != dst(Inside) ||
      (packed &&
       (!inputs(Scale + 1, Scale, Distance) ||
        dst(Scale + 1) != dst(Distance) || dst(Scale + extra) != dst(Scale))) ||
      !inputs(Multiply + extra, Distance, Scale) ||
      !inputs(Select + extra, Multiply + extra, Invalid + extra) ||
      code[Select + extra].source2 != dst(Valid) ||
      dst(Select + extra) != dst(Multiply + extra))
    return 0;
  auto reads = [&](unsigned n) { return uses[dst(n)].count; };
  if (reads(Narrow) != 4 || reads(Extend) != 1 || reads(Fits) != 1 ||
      reads(Left) != 2 || reads(Right) != 1 || reads(Lower) != 1 ||
      reads(Upper) != 1 || reads(Distance) != 1 + packed ||
      reads(Inside) != 2 || reads(Scale) != 1 + packed ||
      reads(Invalid + extra) != 1)
    return 0;
  p->kind = four ? Kind::ArrayIndex4 : Kind::ArrayIndex2;
  p->destination = p[Select + extra].destination;
  p->index = {p->window.input, descending, packed, finalMask(p[Extend].width)};
  return Length + extra;
}

// Track possible reads including operand maps and continuation entries. This
// is a straight-line proof: after a join even a previously defined register
// is treated as a live-in until it is written again. Never discard storage
// that could be observed indirectly through a local reference or a GC scan.
static void foldRuns(const Image &image, const Function &fn,
                     const std::vector<Instruction> &code,
                     const std::vector<Layout> &layouts, FastPlan &plan,
                     Loop &loop, std::vector<uint32_t> &runs) {
  if (!(fn.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) ||
      fn.scratchSize > UINT32_MAX || code.size() > UINT32_MAX)
    return;
  for (auto &l : layouts)
    if (l.kind != TALOS_RT_DBREG_BITS && l.kind != TALOS_RT_DBREG_LOGIC &&
        l.kind != TALOS_RT_DBREG_BYTES && l.kind != TALOS_RT_DBREG_HANDLE)
      return;
  std::vector<RegisterUse> uses(layouts.size());
  std::vector<uint8_t> entry(code.size());
  for (uint64_t k = 0; k < fn.continuationCount; ++k)
    entry[continuationAt(image, fn.firstContinuation + k).instruction -
          fn.firstInstruction] = 1;
  for (auto &i : code)
    if (i.opcode == TALOS_RT_DB_JUMP || i.opcode == TALOS_RT_DB_BRANCH)
      entry[i.immediate - fn.firstInstruction] = 1;
  uint32_t block = 0;
  auto read = [&](uint32_t reg) {
    if (reg == kInvalidRegister)
      return;
    auto &u = uses[reg];
    u.liveIn |= u.block != block;
    if (u.count != UINT8_MAX)
      ++u.count;
  };
  auto outputs = [&](uint64_t first, uint32_t count) {
    for (uint32_t j = 0; j < count; ++j)
      ++uses[operandAt(image, first + j).first].writes;
  };
  auto map = [&](uint64_t first, uint32_t count) {
    for (uint32_t j = 0; j < count; ++j)
      read(operandAt(image, first + j).second);
  };
  for (size_t pc = 0; pc < code.size(); ++pc) {
    if (!pc || entry[pc])
      block = static_cast<uint32_t>(pc + 1);
    auto &i = code[pc];
    bool define = true;
    switch (i.opcode) {
    case TALOS_RT_DB_CONSTANT:
    case TALOS_RT_DB_LOAD_FRAME:
    case TALOS_RT_DB_MAKE_HANDLE:
      break;
    case TALOS_RT_DB_MOVE:
    case TALOS_RT_DB_NOT:
    case TALOS_RT_DB_REDUCE:
    case TALOS_RT_DB_REPLICATE:
    case TALOS_RT_DB_POPCOUNT:
    case TALOS_RT_DB_HANDLE_ID:
    case TALOS_RT_DB_LOAD_STATE:
      read(i.source0);
      break;
    case TALOS_RT_DB_STORE_STATE:
      define = i.flags & TALOS_RT_DB_STORE_STATE_CHANGED;
      [[fallthrough]];
    case TALOS_RT_DB_HANDLE_OFFSET:
    case TALOS_RT_DB_EXTRACT:
    case TALOS_RT_DB_AND:
    case TALOS_RT_DB_OR:
    case TALOS_RT_DB_XOR:
    case TALOS_RT_DB_ADD:
    case TALOS_RT_DB_SUB:
    case TALOS_RT_DB_MUL:
    case TALOS_RT_DB_UDIV:
    case TALOS_RT_DB_SDIV:
    case TALOS_RT_DB_UREM:
    case TALOS_RT_DB_SREM:
    case TALOS_RT_DB_POWER:
    case TALOS_RT_DB_SHL:
    case TALOS_RT_DB_LSHR:
    case TALOS_RT_DB_ASHR:
    case TALOS_RT_DB_CONCAT:
    case TALOS_RT_DB_COMPARE:
    case TALOS_RT_DB_SELECT:
    case TALOS_RT_DB_INSERT:
      read(i.source0);
      read(i.source1);
      if (i.opcode == TALOS_RT_DB_SELECT ||
          (i.opcode == TALOS_RT_DB_INSERT &&
           (i.flags & TALOS_RT_DB_INSERT_DYNAMIC)))
        read(i.source2);
      break;
    case TALOS_RT_DB_BRANCH:
      read(i.destination);
      [[fallthrough]];
    case TALOS_RT_DB_JUMP:
      map(i.source0, i.source1);
      outputs(i.source0, i.source1);
      if (pc + 1 < entry.size())
        entry[pc + 1] = 1;
      continue;
    case TALOS_RT_DB_CALL:
      map(i.source1, i.source2);
      outputs(i.auxiliary, i.immediate);
      continue;
    case TALOS_RT_DB_INTRINSIC: {
      auto site = siteAt(image, i.immediate);
      map(site.firstOperand, site.inputCount);
      outputs(site.firstOperand + site.inputCount, site.outputCount);
      continue;
    }
    case TALOS_RT_DB_STORE_FRAME:
    case TALOS_RT_DB_SUSPEND:
    case TALOS_RT_DB_FAIL:
      read(i.source0);
      continue;
    case TALOS_RT_DB_NOP:
    case TALOS_RT_DB_TERMINATE:
    case TALOS_RT_DB_CONTINUE:
    case TALOS_RT_DB_VPI_PUBLICATION_FENCE:
      continue;
    default:
      return;
    }
    if (define) {
      ++uses[i.destination].writes;
      uses[i.destination].block = block;
    }
  }
  cacheHandleRuns(loop, plan, entry, runs);
  plan.privateScratch = true;
  for (size_t i = 0; i < uses.size(); ++i) {
    if (!uses[i].liveIn)
      continue;
    auto &l = layouts[i];
    if (!plan.clear.empty() &&
        plan.clear.back().first + plan.clear.back().second == l.offset)
      plan.clear.back().second += l.size;
    else
      plan.clear.emplace_back(l.offset, l.size);
  }

  // Keep original PC indices for fallbacks. No branch or continuation
  // enters the interior of a folded run. With a limit, use the reference
  // instructions so an early exit can expose every intermediate result.
  auto &ops = plan.code;
  auto dead = [&](size_t pc) {
    const auto &i = code[pc];
    if (ops[pc].kind == Kind::General)
      return false;
    bool pure =
        (i.opcode >= TALOS_RT_DB_CONSTANT && i.opcode <= TALOS_RT_DB_INSERT);
    return pure && !uses[i.destination].count;
  };
  for (size_t pc = 0; pc + 1 < ops.size();) {
    auto &op = ops[pc];
    const auto &i = code[pc];
    const auto &j = code[pc + 1];
    auto &next = ops[pc + 1];
    if (unsigned steps =
            foldArrayIndex(&op, &i, entry.data() + pc, ops.size() - pc, uses)) {
      plan.folded = true;
      pc += steps;
      continue;
    }
    if (dead(pc)) {
      size_t end = pc + 1;
      while (end + 1 < ops.size() && !entry[end] && dead(end))
        ++end;
      op.kind = Kind::Skip;
      op.skip = {static_cast<uint32_t>(end - pc)};
      pc = end;
      plan.folded = true;
      continue;
    }
    if (entry[pc + 1] || op.kind == Kind::General ||
        next.kind == Kind::General) {
      ++pc;
      continue;
    }
    if (op.kind == Kind::LoadFrame || op.kind == Kind::StoreFrame) {
      size_t end = pc + 1;
      uint64_t size = op.frame.size;
      while (end < ops.size() && !entry[end] && ops[end].kind == op.kind &&
             op.destination + size == ops[end].destination &&
             op.frame.offset + size == ops[end].frame.offset &&
             size + ops[end].frame.size <= UINT32_MAX) {
        size += ops[end].frame.size;
        ++end;
      }
      if (end != pc + 1) {
        op.kind = op.kind == Kind::LoadFrame ? Kind::LoadRun : Kind::StoreRun;
        op.run = {op.frame.offset, static_cast<uint32_t>(size),
                  static_cast<uint32_t>(end - pc)};
        plan.folded = true;
      }
      pc = end;
      continue;
    }
    if (i.destination >= uses.size() || uses[i.destination].count != 1) {
      ++pc;
      continue;
    }
    if ((op.kind == Kind::HandleID2 || op.kind == Kind::HandleID4) &&
        next.kind == Kind::StoreFrame && j.source0 == i.destination &&
        next.frame.size == next.frame.registerSize) {
      op.kind = op.kind == Kind::HandleID2 ? Kind::Export2 : Kind::Export4;
    } else if (i.opcode == TALOS_RT_DB_COMPARE &&
               j.opcode == TALOS_RT_DB_BRANCH &&
               j.destination == i.destination && !j.source1 &&
               op.sourceWidth <= 64 && branchKind(op.kind) != Kind::General) {
      op.kind = branchKind(op.kind);
    } else if (i.opcode == TALOS_RT_DB_HANDLE_OFFSET &&
               i.destination == j.source0 && op.kind == Kind::Offset &&
               sliceKind(next.kind) != Kind::General &&
               i.auxiliary >= next.width &&
               (j.opcode == TALOS_RT_DB_LOAD_STATE ||
                j.opcode == TALOS_RT_DB_STORE_STATE)) {
      op.kind = sliceKind(next.kind);
    } else if ((op.kind == Kind::Constant2 || op.kind == Kind::Constant4) &&
               !op.literal.unknown &&
               (i.destination == j.source1 ||
                (i.destination == j.source0 && j.opcode != TALOS_RT_DB_SUB))) {
      Kind kind = binaryKind(next.kind, true);
      if (kind != Kind::General) {
        op.kind = kind;
        op.immediate = {i.destination == j.source1 ? next.words.lhs
                                                   : next.words.rhs,
                        op.literal.value};
      } else {
        ++pc;
        continue;
      }
    } else if ((op.kind == Kind::Move2 || op.kind == Kind::Move4 ||
                ((op.kind == Kind::Extract22 || op.kind == Kind::Extract44) &&
                 !i.immediate && op.sourceWidth <= op.width)) &&
               (i.destination == j.source0 ||
                (i.destination == j.source1 && j.opcode != TALOS_RT_DB_SUB)) &&
               binaryKind(next.kind, true) != Kind::General) {
      // Read through the move or zero-extension. A raw frame load can
      // carry nonzero padding, so retain the width of the original input.
      uint32_t input = static_cast<uint32_t>(layouts[i.source0].offset);
      op.kind = binaryKind(next.kind, false);
      op.words = next.words;
      if (i.destination == j.source0)
        op.words.lhs = input;
      else
        op.words.rhs = input;
      if (i.destination == j.source1)
        std::swap(op.words.lhs, op.words.rhs);
    } else {
      ++pc;
      continue;
    }
    plan.folded = true;
    pc += 2;
  }

  // The same captured handles can be restored at several continuations.
  // Bind the largest contiguous batch. A consumer is eligible only when
  // every writer of its register belongs to an identical expansion, including
  // writes through block arguments, call results and intrinsic output maps.
  // No dominance assumption is needed: restored starts false on each entry.
  FastOp *batch = nullptr;
  for (auto &op : ops)
    if (op.kind == Kind::LoadHandles &&
        (!batch || op.bytes.size > batch->bytes.size))
      batch = &op;
  if (!batch)
    return;
  size_t restores = 0;
  for (auto &op : ops)
    if (op.kind == Kind::LoadHandles && op.destination == batch->destination &&
        op.bytes.size == batch->bytes.size &&
        !std::memcmp(op.bytes.data, batch->bytes.data, op.bytes.size)) {
      op.kind = Kind::RestoreBindings;
      ++restores;
    }
  // Register layouts are disjoint and ordered. An aligned handle within
  // the selected byte range is one of its consecutive 32-byte registers.
  for (size_t pc = 0; pc < ops.size(); ++pc) {
    auto &op = ops[pc];
    const auto &i = code[pc];
    bool slice = i.opcode == TALOS_RT_DB_HANDLE_OFFSET;
    if (slice &&
        (pc + 1 == ops.size() || sliceKind(ops[pc + 1].kind) != op.kind ||
         op.kind == Kind::General))
      continue;
    auto &word = ops[pc + slice];
    auto &access = code[pc + slice];
    bool load = access.opcode == TALOS_RT_DB_LOAD_STATE;
    if ((!load && access.opcode != TALOS_RT_DB_STORE_STATE) ||
        sliceKind(word.kind) == Kind::General ||
        (access.flags & TALOS_RT_DB_STORE_STATE_CHANGED))
      continue;
    uint32_t reg = i.source0;
    if (uses[reg].writes != restores)
      continue;
    if (layouts[reg].offset < batch->destination)
      continue;
    uint64_t offset = layouts[reg].offset - batch->destination;
    if (offset >= batch->bytes.size || offset % handleBytes)
      continue;
    auto handle = fastHandle(batch->bytes.data, offset);
    uint32_t id;
    int64_t start;
    if (handle.kind < TALOS_RT_DESCRIPTOR_STORAGE ||
        handle.kind >
            (load ? TALOS_RT_DESCRIPTOR_DRIVER : TALOS_RT_DESCRIPTOR_STORAGE) ||
        !decodeStaticHandle(handle.base, id, start) || start < 0)
      continue;
    uint64_t low = slice ? op.slice.low : 0;
    uint64_t size = slice ? op.slice.bits : word.width;
    if (low + size > static_cast<uint64_t>(handle.end - start) ||
        start + low > INT32_MAX)
      continue;
    auto &view = plan.views[word.state.cache];
    if (!fastStaticState(view, loop.context, id))
      continue;
    uint64_t at = view.offset + start + low;
    if (at > UINT32_MAX || at % 64 + word.width > 64)
      continue;
    op.width = word.width;
    op.shift = at % 64;
    if (load) {
      op.kind = word.kind == Kind::LoadState4
                    ? (slice ? Kind::BoundSliceLoad4 : Kind::BoundLoad4)
                    : (slice ? Kind::BoundSliceLoad2 : Kind::BoundLoad2);
      op.destination = word.destination;
      op.boundLoad = {static_cast<uint32_t>(at / 64), fastMask(op.width)};
    } else {
      bool four = layouts[access.source1].kind == TALOS_RT_DBREG_LOGIC;
      if (access.flags & TALOS_RT_DB_STORE_STATE_CONTINUOUS)
        op.kind = four ? (slice ? Kind::BoundSliceContinuous4
                                : Kind::BoundContinuous4)
                       : (slice ? Kind::BoundSliceContinuous2
                                : Kind::BoundContinuous2);
      else
        op.kind = four ? (slice ? Kind::BoundSliceStore4 : Kind::BoundStore4)
                       : (slice ? Kind::BoundSliceStore2 : Kind::BoundStore2);
      op.storeValue = word.state.value;
      op.boundStore = {static_cast<uint32_t>(at), word.state.cache,
                       fastMask(op.width)};
      // On a failed restore the second instruction can run by itself on a
      // different handle. Its mutable cache must not change this binding.
      if (slice) {
        word.state.cache = static_cast<uint32_t>(plan.views.size());
        plan.views.emplace_back();
      }
    }
    pc += slice;
  }
}

/// The fast-path plan of `frame`'s function, decoded on its first execution,
/// or null when the image is not the context's validated image. A context
/// validates its image without instructions (validateImage), so the first
/// execution of a function also validates its instructions; `invalid` then
/// reports malformed code before any of it runs. Standalone images were
/// validated whole when loaded.
FastPlan *fastPlan(const Image &image, const Frame &frame,
                   talos_rt_context *context, bool &invalid, bool scheduled,
                   uint8_t *canonicalFrame, uint64_t canonicalFrameSize,
                   int *managedFrame = nullptr,
                   const Layout **decodedLayouts = nullptr,
                   const Instruction **decodedInstructions = nullptr) {
  invalid = false;
  if (!context || !context->designBytecodeImageValidated ||
      context->designBytecodeImage.data != image.data)
    return nullptr;
  if (frame.functionIndex >= image.functionCount ||
      frame.function.instructionCount == 0) {
    invalid = true;
    return nullptr;
  }
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto &states = context->designBytecodeFunctionState;
  if (states.size() != image.functionCount)
    states.assign(static_cast<size_t>(image.functionCount), 0);
  uint8_t &state = states[frame.functionIndex];
  auto &instructions = context->designBytecodeInstructions;
  if (instructions.size() != image.functionCount)
    instructions.resize(static_cast<size_t>(image.functionCount));
  auto &decodedCode = instructions[frame.functionIndex];
  if (state == 0) {
    std::vector<Instruction> checked;
    state = validateFunctionCode(image, frame.functionIndex, &checked) ? 1 : 2;
    if (state == 1)
      decodedCode = std::move(checked);
  }
  if (state != 1) {
    invalid = true;
    return nullptr;
  }
  auto &plans = context->designBytecodePlans;
  if (plans.size() != image.functionCount)
    plans.assign(static_cast<size_t>(image.functionCount), {});
  auto &compiled = plans[frame.functionIndex];
  if (compiled.code.empty()) {
    // Install a complete plan only after all allocations have succeeded.
    FastPlan building;
    auto &plan = building.code;
    // Some callers validate code ahead of the first activation.
    if (decodedCode.empty()) {
      decodedCode.reserve(frame.function.instructionCount);
      for (uint64_t index = 0; index != frame.function.instructionCount;
           ++index)
        decodedCode.push_back(
            instructionAt(image, frame.function.firstInstruction + index));
    }
    auto &layouts = context->designBytecodeLayouts;
    if (layouts.size() != image.functionCount)
      layouts.resize(static_cast<size_t>(image.functionCount));
    std::vector<Layout> decoded;
    decoded.reserve(frame.function.layoutCount);
    for (uint32_t index = 0; index != frame.function.layoutCount; ++index)
      decoded.push_back(layoutAt(image, frame.function, index));
    plan.reserve(decodedCode.size());
    const bool publish = canPublishToVPI(context);
    for (const Instruction &i : decodedCode)
      plan.push_back(decodeFastOp(image, frame.function, decoded.data(), i,
                                  building, publish));
    auto &copyRuns = context->designBytecodeCopyRuns;
    if (copyRuns.size() != image.functionCount)
      copyRuns.assign(static_cast<size_t>(image.functionCount), {});
    std::vector<uint32_t> runs;
    resolveFastCopyRuns(image, frame.function, plan, runs);
    // Validation bounds every jump target. Only an unconditional jump
    // cannot fall through. Leave any other final instruction (including a
    // branch) to the general loop, which checks for a fall off the end.
    if (plan.back().kind != Kind::Jump && plan.back().kind != Kind::JumpMap)
      plan.back() = FastOp{};
    if (scheduled) {
      Loop loop{
          plan.data(),           context, canonicalFrame,    canonicalFrameSize,
          building.views.data(), nullptr, decodedCode.data()};
      foldRuns(image, frame.function, decodedCode, decoded, building, loop,
               runs);
    }
    copyRuns[frame.functionIndex] = std::move(runs);
    layouts[frame.functionIndex] = std::move(decoded);
    compiled = std::move(building);
  }
  // Answer the frame-roots question under the lock this lookup already
  // holds, so the activation's ScopedBytecodeFrameRoots need not take it
  // again (two-tier B2 Q7).
  if (managedFrame) {
    auto &flags = context->designBytecodeManagedFrames;
    if (flags.size() != image.functionCount)
      flags.assign(static_cast<size_t>(image.functionCount), 0);
    uint8_t &flag = flags[frame.functionIndex];
    if (flag == 0)
      flag = frameCanHoldManaged(image, frame.function) ? 2 : 1;
    *managedFrame = flag == 2;
  }
  // The function's decoded layouts and instructions exist with its plan; hand
  // them out under the same lock (two-tier B3).
  if (decodedLayouts) {
    const std::vector<Layout> &decoded =
        context->designBytecodeLayouts[frame.functionIndex];
    *decodedLayouts =
        decoded.size() == frame.function.layoutCount && !decoded.empty()
            ? decoded.data()
            : nullptr;
  }
  if (decodedInstructions) {
    const std::vector<Instruction> &decoded =
        context->designBytecodeInstructions[frame.functionIndex];
    *decodedInstructions =
        decoded.size() == frame.function.instructionCount && !decoded.empty()
            ? decoded.data()
            : nullptr;
  }
  return &compiled;
}

std::optional<uint64_t> continuationPC(const Image &image,
                                       const Function &function,
                                       uint32_t continuation);

/// A real math function (IEEE 1800-2023 20.8.2).
static double realMath(talos_rt_design_float_math_kind function, double x,
                       double y) {
  switch (function) {
  case TALOS_RT_DB_FMATH_LOG:
    return std::log(x);
  case TALOS_RT_DB_FMATH_LOG10:
    return std::log10(x);
  case TALOS_RT_DB_FMATH_EXP:
    return std::exp(x);
  case TALOS_RT_DB_FMATH_SQRT:
    return std::sqrt(x);
  case TALOS_RT_DB_FMATH_FLOOR:
    return std::floor(x);
  case TALOS_RT_DB_FMATH_CEIL:
    return std::ceil(x);
  case TALOS_RT_DB_FMATH_SIN:
    return std::sin(x);
  case TALOS_RT_DB_FMATH_COS:
    return std::cos(x);
  case TALOS_RT_DB_FMATH_TAN:
    return std::tan(x);
  case TALOS_RT_DB_FMATH_ASIN:
    return std::asin(x);
  case TALOS_RT_DB_FMATH_ACOS:
    return std::acos(x);
  case TALOS_RT_DB_FMATH_ATAN:
    return std::atan(x);
  case TALOS_RT_DB_FMATH_SINH:
    return std::sinh(x);
  case TALOS_RT_DB_FMATH_COSH:
    return std::cosh(x);
  case TALOS_RT_DB_FMATH_TANH:
    return std::tanh(x);
  case TALOS_RT_DB_FMATH_ASINH:
    return std::asinh(x);
  case TALOS_RT_DB_FMATH_ACOSH:
    return std::acosh(x);
  case TALOS_RT_DB_FMATH_ATANH:
    return std::atanh(x);
  case TALOS_RT_DB_FMATH_ATAN2:
    return std::atan2(x, y);
  case TALOS_RT_DB_FMATH_HYPOT:
    return std::hypot(x, y);
  }
  __builtin_unreachable();
}

struct StorePendingTransition {
  uint64_t bitIndex;
  uint64_t handle;
  bool oldValue;
  bool oldUnknown;
  bool newValue;
  bool newUnknown;
};

[[gnu::noinline]] static talos_rt_status
publishBytecodeRealAggregateStoreUnlocked(
    const Image &image, talos_rt_context *context,
    const Instruction &instruction, uint64_t handle, const Logic &value,
    bool packedStore, PackedSignalTransitionBuffer &packedTransitions,
    std::vector<StorePendingTransition> &transitions, bool &packedTransition,
    bool &changed) {
  const void *spanKeyPtr = image.data + image.constants + instruction.immediate;
  auto &spans =
      context->bytecodeRealSpans[{spanKeyPtr, instruction.auxiliary}];
  if (spans.empty()) {
    std::vector<talos_rt_real_span_v1> decoded;
    if (!decodeStoreRealSpans(image, instruction, value.width, decoded))
      return TALOS_RT_INVALID_BYTECODE;
    spans = std::move(decoded);
  }
  auto readNew = [&](uint64_t b, uint32_t w) {
    return loadPackedBits(value.value, b, w);
  };
  RealSpanAdjustment realAdj;
  bool needsReconcile =
      !packedStore || packedTransition ||
      realSpansHaveNaN(spans.data(), instruction.auxiliary, readNew);
  if (needsReconcile) {
    std::vector<uint8_t> stored;
    if (!packedStore) {
      // A partial override leaves holes in the assignment. Keep their
      // positions relative to the entire aggregate.
      stored.resize((uint64_t{value.width} + 7) / 8);
      for (const auto &t : transitions) {
        setByteBit(stored.data(), t.bitIndex, true);
        auto edges =
            transitionEdges(t.oldValue, t.oldUnknown, t.newValue, t.newUnknown);
        if (edges)
          packedTransitions.record(t.bitIndex, edges);
      }
      transitions.clear();
      packedTransition = changed;
    }
    realAdj = reconcileRealTransitionSpans(
        spans.data(), instruction.auxiliary, readNew,
        stored.empty() ? nullptr : stored.data(), packedTransitions.changed(),
        packedTransitions.posedge(), packedTransitions.negedge());
    if (realAdj.clearedSignZero)
      packedTransition =
          anyPackedBits(packedTransitions.changed(), 0, value.width);
    else
      packedTransition |= realAdj.addedNaN;
    if (realAdj.hasExtras()) {
      if (!publishRealSpanExtrasUnlocked(
              context, handle, spans.data(), instruction.auxiliary, readNew,
              stored.empty() ? nullptr : stored.data(),
              packedTransitions.changed(), realAdj))
        return context->schedulerStatus;
    }
    changed |= packedTransition || realAdj.hasExtras();
  }
  if (packedTransition) {
    uint64_t sequence = 0;
    if (!talos_rt_publish_signal_transition_batch_unlocked(
            context, handle, value.width, packedTransitions.changed(),
            packedTransitions.posedge(), packedTransitions.negedge(), 0,
            &sequence))
      return context->schedulerStatus;
    talos_rt_invalidate_signal_snapshots_unlocked(context, handle, value.width);
    if (!talos_rt_notify_observer_signal_unlocked(context, handle, value.width))
      return context->schedulerStatus;
  } else if (realAdj.hasExtras()) {
    talos_rt_invalidate_signal_snapshots_unlocked(context, handle, value.width);
    if (!talos_rt_notify_observer_signal_unlocked(context, handle, value.width))
      return context->schedulerStatus;
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
  }
  return TALOS_RT_OK;
}

/// The context's validated image when `entry` names one of its functions,
/// without validatedImage's consistency checks: context creation validated
/// that image against this same, immutable execution descriptor. Otherwise
/// the checked lookup (two-tier B2 Q7).
static inline const Image *
activationImage(const talos_rt_design_bytecode_entry_v1 &entry,
                talos_rt_context *context, Image &storage) {
  if (context && context->designBytecodeImageValidated &&
      context->execution == entry.execution && entry.reserved == 0 &&
      entry.function < context->designBytecodeImage.functionCount)
    return &context->designBytecodeImage;
  return validatedImage(entry, context, storage);
}

/// The continuation id an instruction names by its ordinal among `function`'s
/// continuation records (two-tier B4: ordinals keep bodies position
/// independent, so instances with equal bodies share one; ids are the
/// cross-tier ABI). Code validation proves the ordinal in range.
static uint32_t continuationIdAt(const Image &image, const Function &function,
                                 uint64_t ordinal) {
  return continuationAt(image, function.firstContinuation + ordinal).id;
}

talos_rt_status
executeFunction(const Image &image, Frame &frame, talos_rt_context *context,
                uint8_t *canonicalFrame, uint64_t canonicalFrameSize,
                uint64_t startPC, StepBudget &budget,
                talos_rt_fragment_action_v1 *action, ExecutionState &state,
                std::unique_ptr<PendingDesignActivation> *pendingActivation,
                uint64_t returnFirst = 0, uint64_t returnCount = 0,
                Frame *caller = nullptr) {
  bool invalidCode = false;
  int managedFrame = -1;
  const Layout *layouts = nullptr;
  const Instruction *instructions = nullptr;
  const bool scheduled = pendingActivation && !budget.limit && !caller;
  FastPlan *compiled =
      fastPlan(image, frame, context, invalidCode, scheduled, canonicalFrame,
               canonicalFrameSize, &managedFrame, &layouts, &instructions);
  if (pendingActivation && !caller) {
    if (scheduled && compiled && compiled->privateScratch) {
      for (auto [offset, size] : compiled->clear)
        if (size == sizeof(uint64_t))
          fastStoreWord(frame.data, offset, 0);
        else
          std::memset(frame.data + offset, 0, size);
    } else {
      std::memset(frame.data, 0,
                  static_cast<size_t>(frame.function.scratchSize));
    }
  }
  // A public caller can inspect scratch, and a limit can stop inside a pair.
  if (!scheduled && compiled && compiled->folded)
    compiled = nullptr;
  ScopedBytecodeFrameRoots managedRoots(image, frame, context, managedFrame);
  if (managedRoots.getStatus() != TALOS_RT_OK)
    return managedRoots.getStatus();
  uint64_t begin = frame.function.firstInstruction;
  uint64_t end = begin + frame.function.instructionCount;
  uint64_t pc = startPC;
  const bool publicationFences = canPublishToVPI(context);
  auto finishPublication = [&]() {
    *action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
    return TALOS_RT_OK;
  };
  if (invalidCode)
    return TALOS_RT_INVALID_BYTECODE;
  Cursor plan = compiled ? compiled->code.data() : nullptr;
  Loop loop{plan,
            context,
            canonicalFrame,
            canonicalFrameSize,
            compiled ? compiled->views.data() : nullptr,
            compiled
                ? context->designBytecodeCopyRuns[frame.functionIndex].data()
                : nullptr,
            instructions, image.data + image.constants};
  loop.publicationFences = publicationFences;
  while (pc >= begin && pc < end) {
    if (!budget.consume())
      return TALOS_RT_STEP_LIMIT;
    if (plan && plan[pc - begin].kind != Kind::General) {
      Cursor next = runFast(plan + (pc - begin), frame.data, &loop, budget);
      if (loop.status == kFinishedPublication)
        return finishPublication();
      if (loop.status != TALOS_RT_OK)
        return loop.status;
      pc = begin + (next - plan);
    }
    Instruction instruction =
        instructions ? instructions[pc - begin] : instructionAt(image, pc);
    ++pc;
    auto layout = [&](uint32_t reg) {
      return layouts ? layouts[reg] : layoutAt(image, frame.function, reg);
    };
    auto read = [&](uint32_t reg) {
      return readLogic(frame.data, layout(reg));
    };
    auto write = [&](uint32_t reg, const Logic &value) {
      writeLogic(frame.data, layout(reg), value);
    };
    auto readFloat = [&](uint32_t reg) {
      float value = 0.0f;
      Layout valueLayout = layout(reg);
      std::memcpy(&value, frame.data + valueLayout.offset, sizeof(value));
      return value;
    };
    auto readDouble = [&](uint32_t reg) {
      double value = 0.0;
      Layout valueLayout = layout(reg);
      std::memcpy(&value, frame.data + valueLayout.offset, sizeof(value));
      return value;
    };
    auto writeFloat = [&](uint32_t reg, float value) {
      Layout valueLayout = layout(reg);
      std::memcpy(frame.data + valueLayout.offset, &value, sizeof(value));
    };
    auto writeDouble = [&](uint32_t reg, double value) {
      Layout valueLayout = layout(reg);
      std::memcpy(frame.data + valueLayout.offset, &value, sizeof(value));
    };
    switch (instruction.opcode) {
    case TALOS_RT_DB_NOP:
      break;
    case TALOS_RT_DB_CONSTANT: {
      Layout destination = layout(instruction.destination);
      copyRegisterBytes(frame.data + destination.offset,
                        image.data + image.constants + instruction.immediate,
                        destination.size);
      if ((destination.kind == TALOS_RT_DBREG_BITS ||
           destination.kind == TALOS_RT_DBREG_LOGIC) &&
          destination.width % 64 != 0) {
        uint64_t limbs = limbCount(destination.width);
        uint64_t last = 0;
        uint64_t lastOffset = destination.offset + (limbs - 1) * 8;
        std::memcpy(&last, frame.data + lastOffset, sizeof(last));
        last &= finalMask(destination.width);
        std::memcpy(frame.data + lastOffset, &last, sizeof(last));
        if (destination.kind == TALOS_RT_DBREG_LOGIC) {
          uint64_t unknownOffset = destination.offset + limbs * 8;
          std::memcpy(&last, frame.data + unknownOffset + (limbs - 1) * 8,
                      sizeof(last));
          last &= finalMask(destination.width);
          std::memcpy(frame.data + unknownOffset + (limbs - 1) * 8, &last,
                      sizeof(last));
        }
      }
      break;
    }
    case TALOS_RT_DB_MOVE:
      if (!copyRegister(image, frame, instruction.source0, frame,
                        instruction.destination))
        return TALOS_RT_INVALID_BYTECODE;
      break;
    case TALOS_RT_DB_BITCAST: {
      Layout source = layout(instruction.source0);
      Layout destination = layout(instruction.destination);
      if (!bitcastCompatible(destination, source))
        return TALOS_RT_INVALID_BYTECODE;
      if (source.kind == TALOS_RT_DBREG_MANAGED) {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, frame.data + source.offset, sizeof(word));
        auto *object = talos_rt_object_from_managed_word(word);
        BuiltinClassKind expected = destination.flags == TALOS_RT_DBREG_MAILBOX
                                        ? BuiltinClassKind::Mailbox
                                        : BuiltinClassKind::Semaphore;
        if (word != talos_rt_managed_word_from_object(object) ||
            (object &&
             (!talos_rt_managed_object_belongs_to(context, object) ||
              talos_rt_managed_object_kind(object) != TALOS_RT_MANAGED_CLASS ||
              talos_rt_builtin_class_kind_unlocked(object) != expected)))
          return TALOS_RT_INVALID_BYTECODE;
        std::memcpy(frame.data + destination.offset, &word, sizeof(word));
        break;
      }
      std::memset(frame.data + destination.offset, 0, destination.size);
      std::memcpy(frame.data + destination.offset, frame.data + source.offset,
                  std::min(source.size, destination.size));
      break;
    }
    case TALOS_RT_DB_NOT: {
      Logic input = read(instruction.source0);
      for (size_t index = 0; index != input.value.size(); ++index)
        input.value[index] = ~input.value[index] & ~input.unknown[index];
      mask(input);
      write(instruction.destination, input);
      break;
    }
    case TALOS_RT_DB_POPCOUNT: {
      Logic input = read(instruction.source0);
      uint64_t count = 0;
      for (uint64_t limb : input.value)
        count += static_cast<uint64_t>(__builtin_popcountll(limb));
      Logic result{input.width, false, LimbVector(input.value.size()),
                   LimbVector(input.value.size())};
      result.value[0] = count;
      mask(result);
      write(instruction.destination, result);
      break;
    }
    case TALOS_RT_DB_REDUCE: {
      Logic input = read(instruction.source0);
      Layout destination = layout(instruction.destination);
      Logic result{1, destination.kind == TALOS_RT_DBREG_LOGIC, {0}, {0}};
      bool anyKnownOne = false, anyKnownZero = false, unknown = false;
      bool parity = false;
      for (size_t index = 0; index != input.value.size(); ++index) {
        uint64_t valid = index + 1 == input.value.size()
                             ? finalMask(input.width)
                             : UINT64_MAX;
        uint64_t u = input.unknown[index] & valid;
        uint64_t v = input.value[index] & valid;
        unknown |= u != 0;
        anyKnownOne |= (v & ~u) != 0;
        anyKnownZero |= (~v & ~u & valid) != 0;
        parity ^= (__builtin_popcountll(v & ~u) & 1) != 0;
      }
      bool value = false, resultUnknown = false;
      switch (instruction.flags) {
      case TALOS_RT_DB_REDUCE_AND:
        value = !anyKnownZero && !unknown;
        resultUnknown = !anyKnownZero && unknown;
        break;
      case TALOS_RT_DB_REDUCE_OR:
        value = anyKnownOne;
        resultUnknown = !anyKnownOne && unknown;
        break;
      case TALOS_RT_DB_REDUCE_XOR:
        value = parity && !unknown;
        resultUnknown = unknown;
        break;
      case TALOS_RT_DB_REDUCE_NAND:
        value = anyKnownZero;
        resultUnknown = !anyKnownZero && unknown;
        break;
      case TALOS_RT_DB_REDUCE_NOR:
        value = !anyKnownOne && !unknown;
        resultUnknown = !anyKnownOne && unknown;
        break;
      case TALOS_RT_DB_REDUCE_XNOR:
        value = !parity && !unknown;
        resultUnknown = unknown;
        break;
      case TALOS_RT_DB_REDUCE_IS_TRUE:
        value = anyKnownOne;
        resultUnknown = false;
        break;
      case TALOS_RT_DB_REDUCE_LOGICAL_NOT:
        value = !anyKnownOne && !unknown;
        resultUnknown = !anyKnownOne && unknown;
        break;
      case TALOS_RT_DB_REDUCE_LOGICAL_VALUE:
        value = anyKnownOne;
        resultUnknown = !anyKnownOne && unknown;
        break;
      default:
        return TALOS_RT_INVALID_BYTECODE;
      }
      result.value[0] = value;
      result.unknown[0] = resultUnknown;
      write(instruction.destination, result);
      break;
    }
    case TALOS_RT_DB_AND:
    case TALOS_RT_DB_OR:
    case TALOS_RT_DB_XOR: {
      uint64_t left = 0, right = 0;
      if (readKnownScalar(image, frame, instruction.source0, left) &&
          readKnownScalar(image, frame, instruction.source1, right)) {
        uint64_t result = instruction.opcode == TALOS_RT_DB_AND  ? left & right
                          : instruction.opcode == TALOS_RT_DB_OR ? left | right
                                                                 : left ^ right;
        if (writeKnownScalar(image, frame, instruction.destination, result))
          break;
      }
      write(instruction.destination,
            bitwise(read(instruction.source0), read(instruction.source1),
                    instruction.opcode));
      break;
    }
    case TALOS_RT_DB_ADD:
    case TALOS_RT_DB_SUB: {
      uint64_t left = 0, right = 0;
      if (readKnownScalar(image, frame, instruction.source0, left) &&
          readKnownScalar(image, frame, instruction.source1, right) &&
          writeKnownScalar(image, frame, instruction.destination,
                           instruction.opcode == TALOS_RT_DB_SUB
                               ? left - right
                               : left + right))
        break;
      write(instruction.destination,
            add(read(instruction.source0), read(instruction.source1),
                instruction.opcode == TALOS_RT_DB_SUB));
      break;
    }
    case TALOS_RT_DB_MUL: {
      uint64_t left = 0, right = 0;
      if (readKnownScalar(image, frame, instruction.source0, left) &&
          readKnownScalar(image, frame, instruction.source1, right) &&
          writeKnownScalar(image, frame, instruction.destination, left * right))
        break;
      write(instruction.destination,
            multiply(read(instruction.source0), read(instruction.source1)));
      break;
    }
    case TALOS_RT_DB_POWER:
      write(instruction.destination,
            power(read(instruction.source0), read(instruction.source1)));
      break;
    case TALOS_RT_DB_REPLICATE: {
      Layout destination = layout(instruction.destination);
      write(instruction.destination,
            replicate(read(instruction.source0), destination.width,
                      instruction.immediate));
      break;
    }
    case TALOS_RT_DB_FADD:
    case TALOS_RT_DB_FSUB:
    case TALOS_RT_DB_FMUL:
    case TALOS_RT_DB_FDIV:
    case TALOS_RT_DB_FPOW: {
      Layout destination = layout(instruction.destination);
      if (destination.kind == TALOS_RT_DBREG_REAL32) {
        float lhs = readFloat(instruction.source0);
        float rhs = readFloat(instruction.source1);
        float result = 0.0f;
        switch (instruction.opcode) {
        case TALOS_RT_DB_FADD:
          result = lhs + rhs;
          break;
        case TALOS_RT_DB_FSUB:
          result = lhs - rhs;
          break;
        case TALOS_RT_DB_FMUL:
          result = lhs * rhs;
          break;
        case TALOS_RT_DB_FDIV:
          result = lhs / rhs;
          break;
        default:
          result = std::pow(lhs, rhs);
          break;
        }
        writeFloat(instruction.destination, result);
      } else {
        double lhs = readDouble(instruction.source0);
        double rhs = readDouble(instruction.source1);
        double result = 0.0;
        switch (instruction.opcode) {
        case TALOS_RT_DB_FADD:
          result = lhs + rhs;
          break;
        case TALOS_RT_DB_FSUB:
          result = lhs - rhs;
          break;
        case TALOS_RT_DB_FMUL:
          result = lhs * rhs;
          break;
        case TALOS_RT_DB_FDIV:
          result = lhs / rhs;
          break;
        default:
          result = std::pow(lhs, rhs);
          break;
        }
        writeDouble(instruction.destination, result);
      }
      break;
    }
    case TALOS_RT_DB_FMATH:
      writeDouble(instruction.destination,
                  realMath(instruction.flags, readDouble(instruction.source0),
                           instruction.flags < TALOS_RT_DB_FMATH_ATAN2
                               ? 0.0
                               : readDouble(instruction.source1)));
      break;
    case TALOS_RT_DB_FNEG: {
      Layout destination = layout(instruction.destination);
      if (destination.kind == TALOS_RT_DBREG_REAL32)
        writeFloat(instruction.destination, -readFloat(instruction.source0));
      else
        writeDouble(instruction.destination, -readDouble(instruction.source0));
      break;
    }
    case TALOS_RT_DB_FCOMPARE: {
      Layout source = layout(instruction.source0);
      bool result = false;
      auto compare = [&](auto lhs, auto rhs) {
        switch (instruction.flags) {
        case TALOS_RT_DB_FCMP_EQ:
          return lhs == rhs;
        case TALOS_RT_DB_FCMP_NE:
          return lhs != rhs;
        case TALOS_RT_DB_FCMP_LT:
          return lhs < rhs;
        case TALOS_RT_DB_FCMP_LE:
          return lhs <= rhs;
        case TALOS_RT_DB_FCMP_GT:
          return lhs > rhs;
        case TALOS_RT_DB_FCMP_GE:
          return lhs >= rhs;
        default:
          return false;
        }
      };
      if (source.kind == TALOS_RT_DBREG_REAL32)
        result = compare(readFloat(instruction.source0),
                         readFloat(instruction.source1));
      else
        result = compare(readDouble(instruction.source0),
                         readDouble(instruction.source1));
      Logic encoded{1, false, {result ? uint64_t{1} : uint64_t{0}}, {0}};
      write(instruction.destination, encoded);
      break;
    }
    case TALOS_RT_DB_FEXT:
      writeDouble(instruction.destination,
                  static_cast<double>(readFloat(instruction.source0)));
      break;
    case TALOS_RT_DB_FTRUNC:
      writeFloat(instruction.destination,
                 static_cast<float>(readDouble(instruction.source0)));
      break;
    case TALOS_RT_DB_UDIV:
    case TALOS_RT_DB_SDIV:
    case TALOS_RT_DB_UREM:
    case TALOS_RT_DB_SREM: {
      bool signedDivision = instruction.opcode == TALOS_RT_DB_SDIV ||
                            instruction.opcode == TALOS_RT_DB_SREM;
      auto result = divide(read(instruction.source0), read(instruction.source1),
                           signedDivision);
      write(instruction.destination,
            instruction.opcode == TALOS_RT_DB_UREM ||
                    instruction.opcode == TALOS_RT_DB_SREM
                ? result.second
                : result.first);
      break;
    }
    case TALOS_RT_DB_SHL:
    case TALOS_RT_DB_LSHR:
    case TALOS_RT_DB_ASHR: {
      uint64_t input = 0, amount = 0;
      Layout inputLayout = layout(instruction.source0);
      if (readKnownScalar(image, frame, instruction.source0, input) &&
          readKnownScalar(image, frame, instruction.source1, amount)) {
        uint64_t result = 0;
        if (instruction.opcode == TALOS_RT_DB_SHL) {
          result = amount < inputLayout.width ? input << amount : 0;
        } else if (instruction.opcode == TALOS_RT_DB_LSHR) {
          result = amount < inputLayout.width ? input >> amount : 0;
        } else {
          bool sign = ((input >> (inputLayout.width - 1)) & 1) != 0;
          if (amount >= inputLayout.width) {
            result = sign ? finalMask(inputLayout.width) : 0;
          } else {
            result = input >> amount;
            if (sign && amount != 0)
              result |= UINT64_MAX << (inputLayout.width - amount);
          }
        }
        if (writeKnownScalar(image, frame, instruction.destination, result))
          break;
      }
      write(instruction.destination,
            shift(read(instruction.source0), read(instruction.source1),
                  instruction.opcode));
      break;
    }
    case TALOS_RT_DB_COMPARE: {
      Logic left = read(instruction.source0), right = read(instruction.source1);
      if (instruction.immediate)
        for (LimbVector *plane :
             {&left.value, &left.unknown, &right.value, &right.unknown})
          clearElementPadding(*plane, instruction.auxiliary,
                              instruction.immediate);
      bool deterministic = instruction.flags == TALOS_RT_DB_CMP_CASE_EQ ||
                           instruction.flags == TALOS_RT_DB_CMP_CASE_NE ||
                           instruction.flags == TALOS_RT_DB_CMP_CASEZ_EQ ||
                           instruction.flags == TALOS_RT_DB_CMP_CASEXZ_EQ;
      bool wildcardEquality = instruction.flags == TALOS_RT_DB_CMP_WILD_EQ ||
                              instruction.flags == TALOS_RT_DB_CMP_WILD_NE;
      Logic result{1,
                   layout(instruction.destination).kind == TALOS_RT_DBREG_LOGIC,
                   {0},
                   {0}};
      if (!deterministic && !wildcardEquality &&
          (anyUnknown(left) || anyUnknown(right))) {
        bool logicalEquality = instruction.flags == TALOS_RT_DB_CMP_EQ ||
                               instruction.flags == TALOS_RT_DB_CMP_NE;
        bool knownMismatch = false;
        if (logicalEquality) {
          for (size_t index = 0; index < left.value.size(); ++index) {
            uint64_t known = ~(left.unknown[index] | right.unknown[index]);
            if (((left.value[index] ^ right.value[index]) & known) != 0) {
              knownMismatch = true;
              break;
            }
          }
        }
        if (logicalEquality && knownMismatch)
          result.value[0] = instruction.flags == TALOS_RT_DB_CMP_NE;
        else
          result = allX(1, result.fourState);
      } else {
        int compared = compareUnsigned(left.value, right.value);
        bool signedOperands = instruction.flags >= TALOS_RT_DB_CMP_SLT &&
                              instruction.flags <= TALOS_RT_DB_CMP_SGE;
        if (signedOperands) {
          bool ls = bit(left.value, left.width - 1);
          bool rs = bit(right.value, right.width - 1);
          if (ls != rs)
            compared = ls ? -1 : 1;
        }
        bool value = false;
        switch (instruction.flags) {
        case TALOS_RT_DB_CMP_EQ:
          value = compared == 0;
          break;
        case TALOS_RT_DB_CMP_NE:
          value = compared != 0;
          break;
        case TALOS_RT_DB_CMP_ULT:
        case TALOS_RT_DB_CMP_SLT:
          value = compared < 0;
          break;
        case TALOS_RT_DB_CMP_ULE:
        case TALOS_RT_DB_CMP_SLE:
          value = compared <= 0;
          break;
        case TALOS_RT_DB_CMP_UGT:
        case TALOS_RT_DB_CMP_SGT:
          value = compared > 0;
          break;
        case TALOS_RT_DB_CMP_UGE:
        case TALOS_RT_DB_CMP_SGE:
          value = compared >= 0;
          break;
        case TALOS_RT_DB_CMP_CASE_EQ:
        case TALOS_RT_DB_CMP_CASE_NE: {
          value = left.value == right.value && left.unknown == right.unknown;
          if (instruction.flags == TALOS_RT_DB_CMP_CASE_NE)
            value = !value;
          break;
        }
        case TALOS_RT_DB_CMP_CASEZ_EQ:
        case TALOS_RT_DB_CMP_CASEXZ_EQ: {
          if (right.width != left.width)
            return TALOS_RT_INVALID_BYTECODE;
          bool equal = true;
          for (size_t index = 0; equal && index != left.value.size(); ++index) {
            uint64_t lu = left.unknown[index], ru = right.unknown[index];
            uint64_t lv = left.value[index], rv = right.value[index];
            uint64_t wildcard = instruction.flags == TALOS_RT_DB_CMP_CASEZ_EQ
                                    ? (lu & lv) | (ru & rv)
                                    : lu | ru;
            equal = (~wildcard & ((lu ^ ru) | (lv ^ rv))) == 0;
          }
          value = equal;
          break;
        }
        case TALOS_RT_DB_CMP_WILD_EQ:
        case TALOS_RT_DB_CMP_WILD_NE: {
          if (right.width != left.width)
            return TALOS_RT_INVALID_BYTECODE;
          bool knownMismatch = false;
          bool relevantUnknown = false;
          // X/Z bits of the right operand are wildcards.
          for (size_t index = 0; index != left.value.size(); ++index) {
            uint64_t compared = ~right.unknown[index];
            relevantUnknown |= (left.unknown[index] & compared) != 0;
            knownMismatch |= ((left.value[index] ^ right.value[index]) &
                              ~left.unknown[index] & compared) != 0;
          }
          if (!knownMismatch && relevantUnknown) {
            result = allX(1, result.fourState);
            break;
          }
          value = !knownMismatch;
          if (instruction.flags == TALOS_RT_DB_CMP_WILD_NE)
            value = !value;
          break;
        }
        default:
          return TALOS_RT_INVALID_BYTECODE;
        }
        result.value[0] = value;
      }
      write(instruction.destination, result);
      break;
    }
    case TALOS_RT_DB_SELECT: {
      Logic condition = read(instruction.source2);
      if (instruction.flags == TALOS_RT_DB_SELECT_BITWISE) {
        // Each known condition bit takes both planes of the selected
        // operand's bit; an X/Z one keeps a common known bit, else X.
        Logic left = read(instruction.source0);
        Logic right = read(instruction.source1);
        if (left.width != right.width || condition.width != left.width)
          return TALOS_RT_INVALID_BYTECODE;
        Logic result{left.width, true, LimbVector(limbCount(left.width)),
                     LimbVector(limbCount(left.width))};
        for (size_t index = 0; index != result.value.size(); ++index) {
          uint64_t cv = condition.value[index], cu = condition.unknown[index];
          uint64_t mismatch = left.unknown[index] | right.unknown[index] |
                              (left.value[index] ^ right.value[index]);
          uint64_t pick = cv & ~cu, other = ~cv & ~cu;
          result.value[index] = (pick & left.value[index]) |
                                (other & right.value[index]) |
                                (cu & left.value[index] & ~mismatch);
          result.unknown[index] = (pick & left.unknown[index]) |
                                  (other & right.unknown[index]) |
                                  (cu & mismatch);
        }
        mask(result);
        write(instruction.destination, result);
        break;
      }
      if (anyUnknown(condition)) {
        if (instruction.flags == TALOS_RT_DB_SELECT_FOUR_STATE) {
          Logic left = read(instruction.source0);
          Logic right = read(instruction.source1);
          Logic result{left.width, true, LimbVector(limbCount(left.width)),
                       LimbVector(limbCount(left.width))};
          if (right.width != left.width)
            return TALOS_RT_INVALID_BYTECODE;
          for (size_t index = 0; index != result.value.size(); ++index) {
            uint64_t mismatch = left.unknown[index] | right.unknown[index] |
                                (left.value[index] ^ right.value[index]);
            result.value[index] = ~mismatch & left.value[index];
            result.unknown[index] = mismatch;
          }
          mask(result);
          write(instruction.destination, result);
        } else {
          write(instruction.destination,
                allX(layout(instruction.destination).width,
                     layout(instruction.destination).kind ==
                         TALOS_RT_DBREG_LOGIC));
        }
      } else if (!copyRegister(image, frame,
                               isZero(condition) ? instruction.source1
                                                 : instruction.source0,
                               frame, instruction.destination))
        return TALOS_RT_INVALID_BYTECODE;
      break;
    }
    case TALOS_RT_DB_EXTRACT: {
      Logic input = read(instruction.source0);
      Layout destination = layout(instruction.destination);
      if (destination.kind == TALOS_RT_DBREG_HANDLE) {
        // An event lane holds the event's stable identity. An unknown,
        // negative or otherwise invalid index reads null (IEEE 1800-2023
        // Table 7-1).
        uint64_t low = instruction.immediate;
        if (instruction.source1 != kInvalidRegister) {
          Logic dynamic = read(instruction.source1);
          bool valid = !anyUnknown(dynamic) &&
                       !bit(dynamic.value, dynamic.width - 1) &&
                       !dynamic.value.empty();
          for (size_t index = 1; valid && index < dynamic.value.size(); ++index)
            valid = dynamic.value[index] == 0;
          low = valid ? dynamic.value[0] : UINT64_MAX;
        }
        uint64_t stable = UINT64_MAX;
        if (low != UINT64_MAX && (low & 63) == 0 && low <= input.width &&
            uint64_t{64} <= input.width - low)
          stable = input.value[low / 64];
        if (!decodeCanonicalEventHandle(stable,
                                        frame.data + destination.offset))
          return TALOS_RT_INVALID_HANDLE;
        break;
      }
      Logic result{destination.width, destination.kind == TALOS_RT_DBREG_LOGIC,
                   LimbVector(limbCount(destination.width)),
                   LimbVector(limbCount(destination.width))};
      uint64_t low = instruction.immediate;
      bool negative = false;
      uint64_t negativeMagnitude = 0;
      if (instruction.source1 != kInvalidRegister) {
        Logic dynamic = read(instruction.source1);
        if (anyUnknown(dynamic)) {
          write(instruction.destination,
                allX(destination.width, result.fourState));
          break;
        }
        negative = bit(dynamic.value, dynamic.width - 1);
        if (negative) {
          Logic magnitude = negate(dynamic);
          bool fits = !magnitude.value.empty();
          for (size_t index = 1; index < magnitude.value.size(); ++index)
            fits &= magnitude.value[index] == 0;
          if (!fits) {
            write(instruction.destination,
                  allX(destination.width, result.fourState));
            break;
          }
          negativeMagnitude = magnitude.value[0];
        } else {
          bool fits = !dynamic.value.empty();
          for (size_t index = 1; index < dynamic.value.size(); ++index)
            fits &= dynamic.value[index] == 0;
          low = fits ? dynamic.value[0] : UINT64_MAX;
        }
      }
      if (instruction.flags == TALOS_RT_DB_AGGREGATE_MANAGED &&
          (destination.kind == TALOS_RT_DBREG_MANAGED ||
           destination.kind == TALOS_RT_DBREG_STRING) &&
          instruction.source1 != kInvalidRegister &&
          (negative || low == UINT64_MAX || (low & 63) != 0 ||
           low > input.width || uint64_t{64} > input.width - low)) {
        // A dynamic class-handle extraction may only select a complete,
        // naturally aligned handle word. Invalid array indices yield the
        // two-state default (null), never a forged host pointer assembled from
        // adjacent aggregate bits.
        write(instruction.destination, result);
        break;
      }
      // Result bits [first, first + count) come from input bits [source,
      // source + count); every other result bit is out of range.
      uint64_t width = destination.width;
      uint64_t first = 0, source = 0, count = 0;
      if (negative) {
        first = std::min<uint64_t>(negativeMagnitude, width);
        count = std::min<uint64_t>(width - first, input.width);
      } else if (low < input.width) {
        source = low;
        count = std::min<uint64_t>(width, input.width - low);
      }
      // Static resize operations use source1 == invalid and may sign extend.
      // Dynamic selections instead pad every out-of-range bit with X (or zero
      // for a two-state result).
      bool signExtend = instruction.source1 == kInvalidRegister &&
                        (instruction.flags & 1) != 0 && input.width != 0;
      bool padValue = signExtend && bit(input.value, input.width - 1);
      bool padUnknown = signExtend ? bit(input.unknown, input.width - 1)
                                   : (instruction.source1 != kInvalidRegister &&
                                      result.fourState);
      fillBits(result.value, 0, first, padValue);
      fillBits(result.unknown, 0, first, padUnknown);
      copyBits(result.value, first, input.value, source, count);
      copyBits(result.unknown, first, input.unknown, source, count);
      fillBits(result.value, first + count, width - first - count, padValue);
      fillBits(result.unknown, first + count, width - first - count,
               padUnknown);
      write(instruction.destination, result);
      break;
    }
    case TALOS_RT_DB_MAKE_HANDLE: {
      Layout destination = layout(instruction.destination);
      if (destination.kind != TALOS_RT_DBREG_HANDLE)
        return TALOS_RT_INVALID_BYTECODE;
      uint8_t *address = frame.data + destination.offset;
      std::memset(address, 0, destination.size);
      uint32_t kind = instruction.source0;
      uint64_t width = instruction.source1;
      // The compiler-reserved Preponed event is deliberately not a decodable
      // state handle. Admit it only when constructing an exact zero-width
      // event descriptor; every storage/net/driver path below retains the
      // ordinary stable-state validation.
      bool preponedEvent =
          kind == TALOS_RT_DESCRIPTOR_EVENT && width == 0 &&
          talos_rt_stable_handle_is_preponed_event(instruction.immediate);
      talos_rt_stable_handle_v1 decoded;
      if (!preponedEvent &&
          (!talos_rt_stable_handle_decode(instruction.immediate, &decoded) ||
           decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC ||
           decoded.offset < 0 ||
           width > uint64_t{INT64_MAX} - static_cast<uint64_t>(decoded.offset)))
        return TALOS_RT_INVALID_HANDLE;
      int64_t begin = preponedEvent
                          ? static_cast<int64_t>(instruction.immediate)
                          : decoded.offset;
      int64_t end = begin + static_cast<int64_t>(width);
      uint64_t base = static_cast<uint64_t>(begin);
      if (!preponedEvent && decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
        if (!context || kind > TALOS_RT_DESCRIPTOR_DRIVER)
          return TALOS_RT_INVALID_HANDLE;
        std::lock_guard<TalosContextMutex> lock(context->mutex);
        auto state = context->nativeStaticStates.find(decoded.id);
        if (state == context->nativeStaticStates.end() ||
            static_cast<uint64_t>(begin) > state->second.bitWidth ||
            width > state->second.bitWidth - static_cast<uint64_t>(begin))
          return TALOS_RT_INVALID_HANDLE;
        base = encodeStaticHandle(decoded.id, 0);
        if (base == UINT64_MAX)
          return TALOS_RT_INVALID_HANDLE;
      } else if (!preponedEvent && context &&
                 kind <= TALOS_RT_DESCRIPTOR_DRIVER) {
        // Bytecode encodes canonical plane offsets so a process can execute
        // directly without scheduler-main registration. Once native static
        // state is registered, use its stable identity so mixed-tier waits and
        // publications name the same object.
        std::lock_guard<TalosContextMutex> lock(context->mutex);
        uint64_t canonical = talos_rt_canonical_state_handle_unlocked(
            context, static_cast<uint64_t>(begin), width);
        uint32_t id = 0;
        int64_t offset = 0;
        if (decodeStaticHandle(canonical, id, offset) && offset == 0) {
          auto state = context->nativeStaticStates.find(id);
          if (state == context->nativeStaticStates.end() ||
              state->second.bitWidth != width)
            return TALOS_RT_INVALID_HANDLE;
          base = canonical;
          begin = 0;
          end = static_cast<int64_t>(width);
        }
      }
      std::memcpy(address, &kind, sizeof(kind));
      std::memcpy(address + 8, &base, sizeof(base));
      std::memcpy(address + 16, &begin, sizeof(begin));
      std::memcpy(address + 24, &end, sizeof(end));
      break;
    }
    case TALOS_RT_DB_MAKE_LOCAL_HANDLE: {
      Layout destination = layout(instruction.destination);
      Layout storage = layout(instruction.source0);
      if (destination.kind != TALOS_RT_DBREG_HANDLE ||
          (storage.kind != TALOS_RT_DBREG_BITS &&
           storage.kind != TALOS_RT_DBREG_LOGIC &&
           storage.kind != TALOS_RT_DBREG_REAL32 &&
           storage.kind != TALOS_RT_DBREG_REAL64) ||
          frame.id == 0 || frame.id > UINT32_C(0x7fff) ||
          instruction.source0 > UINT16_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      uint8_t *address = frame.data + destination.offset;
      std::memset(address, 0, destination.size);
      uint32_t kind = kLocalHandleKind | (frame.id << 16) | instruction.source0;
      int64_t begin = 0;
      int64_t end = storage.width;
      std::memcpy(address, &kind, sizeof(kind));
      std::memcpy(address + 8, &begin, 8);
      std::memcpy(address + 16, &begin, 8);
      std::memcpy(address + 24, &end, 8);
      break;
    }
    case TALOS_RT_DB_HANDLE_OFFSET: {
      Layout source = layout(instruction.source0);
      Layout destination = layout(instruction.destination);
      if (source.kind != TALOS_RT_DBREG_HANDLE ||
          destination.kind != TALOS_RT_DBREG_HANDLE)
        return TALOS_RT_INVALID_BYTECODE;
      std::memcpy(frame.data + destination.offset, frame.data + source.offset,
                  32);
      int64_t offset = 0;
      bool invalid = false;
      if (instruction.source1 != kInvalidRegister) {
        Logic dynamic = read(instruction.source1);
        invalid = anyUnknown(dynamic);
        if (!invalid) {
          bool negative = bit(dynamic.value, dynamic.width - 1);
          Logic magnitude = negative ? negate(dynamic) : dynamic;
          for (size_t index = 1; index < magnitude.value.size(); ++index)
            invalid |= magnitude.value[index] != 0;
          if (!invalid && magnitude.value[0] > uint64_t{INT64_MAX})
            invalid = true;
          if (!invalid)
            offset = negative ? -static_cast<int64_t>(magnitude.value[0])
                              : static_cast<int64_t>(magnitude.value[0]);
        }
      } else if (instruction.immediate > uint64_t{INT64_MAX}) {
        invalid = true;
      } else {
        offset = static_cast<int64_t>(instruction.immediate);
      }
      uint8_t *address = frame.data + destination.offset;
      uint32_t handleKind = 0;
      int64_t begin, start, end;
      std::memcpy(&handleKind, address, 4);
      std::memcpy(&start, address + 16, 8);
      std::memcpy(&end, address + 24, 8);
      bool automatic = (handleKind & kAutomaticHandleKind) != 0;
      uint64_t base = 0;
      std::memcpy(&base, address + 8, 8);
      uint32_t objectID = 0;
      int64_t sourceBegin = 0;
      bool boundedStatic =
          !automatic && decodeStaticHandle(base, objectID, sourceBegin);
      if (automatic || boundedStatic) {
        int64_t nextStart = 0, nextEnd = 0;
        bool decoded =
            boundedStatic || decodeAutomaticHandle(base, objectID, sourceBegin);
        bool failed = invalid || !decoded || start == kInvalidHandleStart ||
                      end < sourceBegin ||
                      (offset > 0 && start > INT64_MAX - offset) ||
                      (offset < 0 && start < INT64_MIN - offset);
        if (!failed)
          nextStart = start + offset;
        failed |= !failed && nextStart > INT64_MAX - static_cast<int64_t>(
                                                         instruction.auxiliary);
        if (!failed)
          nextEnd = nextStart + static_cast<int64_t>(instruction.auxiliary);
        // IEEE 1800-2023 11.5.1: a disjoint select is an invalid view, not
        // an address to encode. Its endpoint can be far outside the stable
        // handle's offset range even though the signed index is valid.
        failed |= !failed && (nextStart >= end || nextEnd <= sourceBegin);
        if (failed) {
          start = kInvalidHandleStart;
          end = 0;
          base = decoded ? (automatic ? encodeAutomaticHandle(objectID, 0)
                                      : encodeStaticHandle(objectID, 0))
                         : UINT64_MAX;
        } else {
          int64_t clippedBegin = std::max(sourceBegin, nextStart);
          start = nextStart;
          end = std::min(end, nextEnd);
          if (clippedBegin > end)
            clippedBegin = end;
          base = automatic ? encodeAutomaticHandle(objectID, clippedBegin)
                           : encodeStaticHandle(objectID, clippedBegin);
        }
        std::memcpy(address + 8, &base, 8);
        std::memcpy(address + 16, &start, 8);
        std::memcpy(address + 24, &end, 8);
        break;
      }
      std::memcpy(&begin, address + 8, 8);
      int64_t nextStart = 0, nextEnd = 0;
      if (invalid || start == kInvalidHandleStart ||
          (offset > 0 && start > INT64_MAX - offset) ||
          (offset < 0 && start < INT64_MIN - offset)) {
        begin = end = 0;
        start = kInvalidHandleStart;
      } else {
        nextStart = start + offset;
        if (nextStart >
            INT64_MAX - static_cast<int64_t>(instruction.auxiliary)) {
          begin = end = 0;
          start = kInvalidHandleStart;
        } else {
          nextEnd = nextStart + static_cast<int64_t>(instruction.auxiliary);
          if (nextStart >= end || nextEnd <= begin) {
            begin = end = 0;
            start = kInvalidHandleStart;
          } else {
            begin = std::max(begin, nextStart);
            end = std::min(end, nextEnd);
            start = nextStart;
          }
        }
      }
      std::memcpy(address + 8, &begin, 8);
      std::memcpy(address + 16, &start, 8);
      std::memcpy(address + 24, &end, 8);
      break;
    }
    case TALOS_RT_DB_HANDLE_ID: {
      Layout handle = layout(instruction.source0);
      uint32_t kind = 0;
      int64_t start = kInvalidHandleStart;
      std::memcpy(&kind, frame.data + handle.offset, 4);
      std::memcpy(&start, frame.data + handle.offset + 16, 8);
      uint32_t descriptorKind =
          kind & ~(kLocalHandleKind | kAutomaticHandleKind);
      bool nullHandle = (kind == TALOS_RT_DESCRIPTOR_EVENT && start == -1) ||
                        ((descriptorKind == TALOS_RT_DESCRIPTOR_STORAGE ||
                          descriptorKind == TALOS_RT_DESCRIPTOR_NET) &&
                         start == kInvalidHandleStart);
      if (!nullHandle && start == kInvalidHandleStart)
        return TALOS_RT_INVALID_HANDLE;
      uint64_t raw = nullHandle ? UINT64_MAX : static_cast<uint64_t>(start);
      bool dynamicEvent = isDynamicEventHandle(descriptorKind, raw);
      uint64_t stable = nullHandle
                            ? UINT64_MAX
                            : (dynamicEvent ? raw : encodeGlobalHandle(start));
      if (!nullHandle && !dynamicEvent && (kind & kAutomaticHandleKind) != 0) {
        uint64_t base = 0;
        std::memcpy(&base, frame.data + handle.offset + 8, 8);
        uint32_t id = 0;
        int64_t begin = 0;
        if (!decodeAutomaticHandle(base, id, begin))
          return TALOS_RT_INVALID_HANDLE;
        stable = encodeAutomaticHandle(id, start);
      } else if (!nullHandle && !dynamicEvent) {
        uint64_t base = 0;
        std::memcpy(&base, frame.data + handle.offset + 8, 8);
        uint32_t id = 0;
        int64_t begin = 0;
        if (decodeStaticHandle(base, id, begin))
          stable = encodeStaticHandle(id, start);
      }
      if (stable == UINT64_MAX && !nullHandle)
        return TALOS_RT_INVALID_HANDLE;
      Logic value{64, false, {stable}, {0}};
      write(instruction.destination, value);
      break;
    }
    case TALOS_RT_DB_CONCAT: {
      Logic left = read(instruction.source0), right = read(instruction.source1);
      Layout destination = layout(instruction.destination);
      Logic result{destination.width, destination.kind == TALOS_RT_DBREG_LOGIC,
                   LimbVector(limbCount(destination.width)),
                   LimbVector(limbCount(destination.width))};
      if (uint64_t{left.width} + right.width != destination.width)
        return TALOS_RT_INVALID_BYTECODE;
      copyBits(result.value, 0, right.value, 0, right.width);
      copyBits(result.unknown, 0, right.unknown, 0, right.width);
      copyBits(result.value, right.width, left.value, 0, left.width);
      copyBits(result.unknown, right.width, left.unknown, 0, left.width);
      write(instruction.destination, result);
      break;
    }
    case TALOS_RT_DB_INSERT: {
      Logic base = read(instruction.source0), inserted;
      if (Layout lane = layout(instruction.source1);
          lane.kind == TALOS_RT_DBREG_HANDLE) {
        // An event enters its aggregate lane as its stable identity.
        uint32_t laneKind = 0;
        std::memcpy(&laneKind, frame.data + lane.offset, sizeof(laneKind));
        uint64_t stable = UINT64_MAX;
        if ((laneKind & ~(kLocalHandleKind | kAutomaticHandleKind)) !=
                TALOS_RT_DESCRIPTOR_EVENT ||
            !encodeCanonicalHandle(frame.data + lane.offset, stable))
          return TALOS_RT_INVALID_HANDLE;
        inserted = Logic{64, false, LimbVector(1), LimbVector(1)};
        inserted.value[0] = stable;
      } else {
        inserted = read(instruction.source1);
      }
      bool negative = false;
      uint64_t low = instruction.immediate;
      uint64_t negativeMagnitude = 0;
      if ((instruction.flags & TALOS_RT_DB_INSERT_DYNAMIC) != 0) {
        Logic dynamic = read(instruction.source2);
        if (anyUnknown(dynamic)) {
          write(instruction.destination, base);
          break;
        }
        negative = bit(dynamic.value, dynamic.width - 1);
        if (negative) {
          Logic magnitude = negate(dynamic);
          bool fits = !magnitude.value.empty();
          for (size_t index = 1; index < magnitude.value.size(); ++index)
            fits &= magnitude.value[index] == 0;
          if (!fits) {
            write(instruction.destination, base);
            break;
          }
          negativeMagnitude = magnitude.value[0];
        } else {
          bool fits = !dynamic.value.empty();
          for (size_t index = 1; index < dynamic.value.size(); ++index)
            fits &= dynamic.value[index] == 0;
          if (!fits) {
            write(instruction.destination, base);
            break;
          }
          low = dynamic.value[0];
        }
      }
      // Inserted bits [source, source + count) replace base bits
      // [first, first + count); bits falling outside the base are dropped.
      uint64_t first = 0, source = 0, count = 0;
      if (negative) {
        if (negativeMagnitude < inserted.width) {
          source = negativeMagnitude;
          count = std::min<uint64_t>(inserted.width - negativeMagnitude,
                                     base.width);
        }
      } else if (low < base.width) {
        first = low;
        count = std::min<uint64_t>(inserted.width, base.width - low);
      }
      copyBits(base.value, first, inserted.value, source, count);
      copyBits(base.unknown, first, inserted.unknown, source, count);
      write(instruction.destination, base);
      break;
    }
    case TALOS_RT_DB_LOAD_FRAME:
    case TALOS_RT_DB_STORE_FRAME: {
      uint32_t reg = instruction.opcode == TALOS_RT_DB_LOAD_FRAME
                         ? instruction.destination
                         : instruction.source0;
      Layout value = layout(reg);
      uint64_t transferSize = value.kind == TALOS_RT_DBREG_HANDLE ? 8
                              : instruction.auxiliary != 0
                                  ? instruction.auxiliary
                                  : value.size;
      if (!canonicalFrame || instruction.immediate > canonicalFrameSize ||
          transferSize > canonicalFrameSize - instruction.immediate)
        return TALOS_RT_INVALID_FRAME;
      if (value.kind != TALOS_RT_DBREG_HANDLE) {
        // A four-state register keeps its value and unknown planes one limb
        // stride apart, while the canonical frame packs the two planes at the
        // target ABI size of the value type. Transfer each plane on its own
        // instead of copying one contiguous run: for every logic value
        // narrower than a limb the planes do not line up, and a single copy
        // silently drops the unknown plane, turning x and z into 0 across a
        // suspension.
        uint64_t registerPlane = value.kind == TALOS_RT_DBREG_LOGIC
                                     ? limbCount(value.width) * sizeof(uint64_t)
                                     : 0;
        uint64_t framePlane =
            registerPlane != 0 ? transferSize / 2 : transferSize;
        uint64_t unknownDisplacement =
            instruction.source1 != 0 ? instruction.source1 : framePlane;
        if (registerPlane != 0 &&
            (transferSize % 2 != 0 || framePlane > registerPlane))
          return TALOS_RT_INVALID_FRAME;
        if (instruction.opcode == TALOS_RT_DB_LOAD_FRAME) {
          if (transferSize != value.size)
            std::memset(frame.data + value.offset, 0, value.size);
          std::memcpy(frame.data + value.offset,
                      canonicalFrame + instruction.immediate, framePlane);
          if (registerPlane != 0)
            std::memcpy(frame.data + value.offset + registerPlane,
                        canonicalFrame + instruction.immediate +
                            unknownDisplacement,
                        framePlane);
        } else {
          std::memcpy(canonicalFrame + instruction.immediate,
                      frame.data + value.offset, framePlane);
          if (registerPlane != 0)
            std::memcpy(canonicalFrame + instruction.immediate +
                            unknownDisplacement,
                        frame.data + value.offset + registerPlane, framePlane);
        }
        break;
      }
      if (instruction.opcode == TALOS_RT_DB_LOAD_FRAME) {
        uint64_t stable = 0;
        std::memcpy(&stable, canonicalFrame + instruction.immediate, 8);
        uint8_t *address = frame.data + value.offset;
        std::memset(address, 0, value.size);
        uint32_t kind = instruction.flags;
        int64_t begin = 0, start = kInvalidHandleStart, end = 0;
        uint32_t automaticID = 0;
        int64_t automaticOffset = 0;
        bool boundedStatic = false;
        bool nullEvent =
            kind == TALOS_RT_DESCRIPTOR_EVENT && stable == UINT64_MAX;
        bool dynamicEvent = isDynamicEventHandle(kind, stable);
        if (nullEvent) {
          start = end = -1;
        } else if (dynamicEvent) {
          start = static_cast<int64_t>(stable);
          begin = start;
          end = start == INT64_MAX ? start : start + 1;
        } else if (decodeAutomaticHandle(stable, automaticID,
                                         automaticOffset)) {
          if (!context || kind != TALOS_RT_DESCRIPTOR_STORAGE)
            return TALOS_RT_INVALID_HANDLE;
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          auto found = context->nativeAutomaticStates.find(automaticID);
          int64_t width = static_cast<int64_t>(instruction.auxiliary);
          if (found == context->nativeAutomaticStates.end() || width <= 0 ||
              found->second.bitWidth > uint64_t{INT64_MAX} ||
              automaticOffset > INT64_MAX - width)
            return TALOS_RT_INVALID_HANDLE;
          kind |= kAutomaticHandleKind;
          start = automaticOffset;
          int64_t available = static_cast<int64_t>(found->second.bitWidth);
          int64_t requestedEnd = start + width;
          if (requestedEnd <= 0) {
            begin = end = 0;
          } else if (start >= available) {
            begin = end = available;
          } else {
            begin = std::max<int64_t>(0, start);
            end = std::min<int64_t>(available, requestedEnd);
          }
          uint64_t base = encodeAutomaticHandle(automaticID, begin);
          if (base == UINT64_MAX)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(address + 8, &base, 8);
        } else if (decodeStaticHandle(stable, automaticID, automaticOffset)) {
          if (!context || kind > TALOS_RT_DESCRIPTOR_DRIVER)
            return TALOS_RT_INVALID_HANDLE;
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          auto found = context->nativeStaticStates.find(automaticID);
          int64_t width = static_cast<int64_t>(instruction.auxiliary);
          if (found == context->nativeStaticStates.end() || width <= 0 ||
              found->second.bitWidth > uint64_t{INT64_MAX} ||
              automaticOffset > INT64_MAX - width)
            return TALOS_RT_INVALID_HANDLE;
          boundedStatic = true;
          start = automaticOffset;
          int64_t available = static_cast<int64_t>(found->second.bitWidth);
          int64_t requestedEnd = start + width;
          if (requestedEnd <= 0) {
            begin = end = 0;
          } else if (start >= available) {
            begin = end = available;
          } else {
            begin = std::max<int64_t>(0, start);
            end = std::min<int64_t>(available, requestedEnd);
          }
          uint64_t base = encodeStaticHandle(automaticID, begin);
          if (base == UINT64_MAX)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(address + 8, &base, 8);
        } else if (decodeGlobalHandle(stable, start)) {
          if (kind <= TALOS_RT_DESCRIPTOR_DRIVER) {
            int64_t available =
                context && context->execution &&
                        context->execution->state_bit_count <=
                            uint64_t{INT64_MAX}
                    ? static_cast<int64_t>(context->execution->state_bit_count)
                    : 0;
            int64_t width = static_cast<int64_t>(instruction.auxiliary);
            if (width <= 0 || start > INT64_MAX - width)
              start = kInvalidHandleStart;
            else {
              begin = std::max<int64_t>(0, start);
              end = std::min<int64_t>(available, start + width);
              if (begin > end)
                begin = end;
            }
          } else {
            begin = start;
            end = start == INT64_MAX ? start : start + 1;
          }
        }
        std::memcpy(address, &kind, 4);
        if ((kind & kAutomaticHandleKind) == 0 && !boundedStatic)
          std::memcpy(address + 8, &begin, 8);
        std::memcpy(address + 16, &start, 8);
        std::memcpy(address + 24, &end, 8);
      } else {
        uint64_t stable = UINT64_MAX;
        if (!encodeCanonicalHandle(frame.data + value.offset, stable))
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(canonicalFrame + instruction.immediate, &stable, 8);
      }
      break;
    }
    case TALOS_RT_DB_CLEAR_FRAME_ROOT:
      if (!canonicalFrame || instruction.immediate > canonicalFrameSize ||
          sizeof(talos_rt_managed_word_v1) >
              canonicalFrameSize - instruction.immediate)
        return TALOS_RT_INVALID_FRAME;
      std::memset(canonicalFrame + instruction.immediate, 0,
                  sizeof(talos_rt_managed_word_v1));
      break;
    case TALOS_RT_DB_FRAME_ROOT:
      break;
    case TALOS_RT_DB_LOAD_STATE:
    case TALOS_RT_DB_STORE_STATE:
    case TALOS_RT_DB_OVERRIDE_STATE: {
      bool isLoad = instruction.opcode == TALOS_RT_DB_LOAD_STATE;
      bool isOverride = instruction.opcode == TALOS_RT_DB_OVERRIDE_STATE;
      if (isOverride)
        context->managedValueOverridePossible.store(true,
                                                    std::memory_order_relaxed);
      bool isAssignOverride =
          isOverride && (instruction.flags & TALOS_RT_DB_OVERRIDE_KIND_MASK) ==
                            TALOS_RT_DB_OVERRIDE_ASSIGN;
      bool dynamicOverride =
          isOverride && (instruction.flags & TALOS_RT_DB_OVERRIDE_DYNAMIC) != 0;
      bool overrideClaim = dynamicOverride && (instruction.flags &
                                               TALOS_RT_DB_OVERRIDE_CLAIM) != 0;
      uint64_t overrideOwner = 0;
      if (dynamicOverride) {
        Logic owner = read(instruction.source2);
        if (owner.width != 64 || anyUnknown(owner) || owner.value.empty())
          return TALOS_RT_INVALID_HANDLE;
        overrideOwner = owner.value[0];
        if (overrideOwner == 0)
          return TALOS_RT_INVALID_HANDLE;
      }
      bool isContinuous =
          !isLoad && !isOverride &&
          (instruction.flags & TALOS_RT_DB_STORE_STATE_CONTINUOUS) != 0;
      // IEEE 1800-2023 4.4.2.9: the Postponed region writes no net or variable
      // but those of the display's own activation.
      if (!isLoad && context &&
          context->activeExecRegion == TALOS_RT_REGION_POSTPONED) {
        Layout target = layout(instruction.source0);
        uint32_t targetKind = 0;
        if (target.kind == TALOS_RT_DBREG_HANDLE)
          std::memcpy(&targetKind, frame.data + target.offset, 4);
        if (!(targetKind & (kLocalHandleKind | kAutomaticHandleKind)))
          return talos_rt_refuse_postponed(context,
                                           "changes a variable or net");
      }
      bool gateSite =
          !isLoad && !isOverride &&
          (instruction.flags & TALOS_RT_DB_STORE_STATE_VPI_GATE_SITE) &&
          context;
      if (gateSite && !vpiGateSiteWritten(context, instruction.immediate)) {
        if (context->signalDiagnosticsEnabled)
          ++context->signalDiagnostics.vpiGateUnwrittenBytecodeStores;
      } else if (gateSite) {
        bool scheduled = false;
        talos_rt_status gateStatus = driveVPIGateSite(
            context, read(instruction.source1),
            frame.data + layout(instruction.source0).offset, instruction.flags,
            instruction.immediate, scheduled);
        if (gateStatus != TALOS_RT_OK)
          return gateStatus;
        if (scheduled) {
          // The driver changes when the transition matures.
          if (instruction.flags & TALOS_RT_DB_STORE_STATE_CHANGED)
            write(instruction.destination,
                  Logic{1, false, LimbVector(1), LimbVector(1)});
          break;
        }
      }
      uint32_t valueRegister =
          isLoad ? instruction.destination : instruction.source1;
      Layout valueLayout = layout(valueRegister);
      bool eventValue = valueLayout.kind == TALOS_RT_DBREG_HANDLE;
      Logic value;
      if (eventValue) {
        if (valueLayout.size != 32 || isOverride)
          return TALOS_RT_INVALID_HANDLE;
        value = Logic{64, false, LimbVector(1), LimbVector(1)};
        if (!isLoad) {
          uint32_t valueKind = 0;
          std::memcpy(&valueKind, frame.data + valueLayout.offset,
                      sizeof(valueKind));
          valueKind &= ~(kLocalHandleKind | kAutomaticHandleKind);
          uint64_t stable = UINT64_MAX;
          if (valueKind != TALOS_RT_DESCRIPTOR_EVENT ||
              !encodeCanonicalHandle(frame.data + valueLayout.offset, stable))
            return TALOS_RT_INVALID_HANDLE;
          value.value[0] = stable;
        }
      } else {
        value = !isLoad ? read(valueRegister)
                        : Logic{valueLayout.width,
                                valueLayout.kind == TALOS_RT_DBREG_LOGIC,
                                LimbVector(limbCount(valueLayout.width)),
                                LimbVector(limbCount(valueLayout.width))};
      }
      Layout handleLayout = layout(instruction.source0);
      if (handleLayout.kind != TALOS_RT_DBREG_HANDLE)
        return TALOS_RT_INVALID_HANDLE;
      uint32_t handleKind = 0;
      int64_t begin = 0, start = kInvalidHandleStart, end = 0;
      uint64_t automaticBase = 0;
      std::memcpy(&handleKind, frame.data + handleLayout.offset, 4);
      std::memcpy(&start, frame.data + handleLayout.offset + 16, 8);
      std::memcpy(&end, frame.data + handleLayout.offset + 24, 8);
      bool local = (handleKind & kLocalHandleKind) != 0;
      bool automatic = (handleKind & kAutomaticHandleKind) != 0;
      uint32_t descriptorKind =
          handleKind & ~(kLocalHandleKind | kAutomaticHandleKind);
      uint32_t staticID = 0;
      int64_t staticBegin = 0;
      std::memcpy(&automaticBase, frame.data + handleLayout.offset + 8, 8);
      bool boundedStatic =
          !local && !automatic &&
          decodeStaticHandle(automaticBase, staticID, staticBegin);
      if (automatic) {
        uint32_t id = 0;
        if (!decodeAutomaticHandle(automaticBase, id, begin))
          return TALOS_RT_INVALID_HANDLE;
      } else if (boundedStatic) {
        begin = staticBegin;
      } else {
        begin = static_cast<int64_t>(automaticBase);
      }
      if ((local && (automatic || boundedStatic)) ||
          (!local && (descriptorKind < TALOS_RT_DESCRIPTOR_STORAGE ||
                      descriptorKind > TALOS_RT_DESCRIPTOR_DRIVER)) ||
          (automatic && descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE) ||
          begin > end)
        return TALOS_RT_INVALID_HANDLE;
      if (eventValue && (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE ||
                         isContinuous || instruction.flags != 0))
        return TALOS_RT_INVALID_HANDLE;
      if (isOverride &&
          (local || automatic ||
           (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE &&
            descriptorKind != TALOS_RT_DESCRIPTOR_NET) ||
           (isAssignOverride && descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE)))
        return TALOS_RT_INVALID_HANDLE;
      std::vector<uint64_t> retiredOverrideOwners;
      if (isOverride && descriptorKind == TALOS_RT_DESCRIPTOR_NET) {
        if (start < 0 || value.width == 0 ||
            value.width > static_cast<uint64_t>(end - start))
          return TALOS_RT_INVALID_HANDLE;
        uint64_t absolute = static_cast<uint64_t>(start);
        if (boundedStatic) {
          auto found = context->nativeStaticStates.find(staticID);
          if (found == context->nativeStaticStates.end() ||
              static_cast<uint64_t>(start) > found->second.bitWidth ||
              value.width >
                  found->second.bitWidth - static_cast<uint64_t>(start))
            return TALOS_RT_INVALID_HANDLE;
          absolute = found->second.bitOffset + static_cast<uint64_t>(start);
        }
        talos_rt_status status = TALOS_RT_OK;
        uint64_t offset = 0;
        while (offset != value.width) {
          if (dynamicOverride && !overrideClaim) {
            std::lock_guard<TalosContextMutex> lock(context->mutex);
            while (offset != value.width &&
                   !talos_rt_override_owner_matches_unlocked(
                       context,
                       talos_rt_canonical_net_bit_unlocked(context,
                                                           absolute + offset),
                       false, overrideOwner))
              ++offset;
          }
          if (offset == value.width)
            break;
          uint64_t runBegin = offset;
          if (dynamicOverride && !overrideClaim) {
            std::lock_guard<TalosContextMutex> lock(context->mutex);
            while (offset != value.width &&
                   talos_rt_override_owner_matches_unlocked(
                       context,
                       talos_rt_canonical_net_bit_unlocked(context,
                                                           absolute + offset),
                       false, overrideOwner))
              ++offset;
          } else {
            offset = value.width;
          }
          uint64_t runWidth = offset - runBegin;
          std::vector<uint8_t> runValue(static_cast<size_t>((runWidth + 7) / 8),
                                        0);
          std::vector<uint8_t> runUnknown(
              static_cast<size_t>((runWidth + 7) / 8), 0);
          for (uint64_t bitIndex = 0; bitIndex != runWidth; ++bitIndex) {
            if (bit(value.value, runBegin + bitIndex))
              runValue[bitIndex / 8] |=
                  static_cast<uint8_t>(1u << (bitIndex % 8));
            if (value.fourState && bit(value.unknown, runBegin + bitIndex))
              runUnknown[bitIndex / 8] |=
                  static_cast<uint8_t>(1u << (bitIndex % 8));
          }
          status = talos_rt_force_design_nets(
              context, absolute + runBegin, runWidth, runValue.data(),
              value.fourState ? runUnknown.data() : nullptr);
          if (status != TALOS_RT_OK)
            break;
        }
        if (status == TALOS_RT_OK && (!dynamicOverride || overrideClaim)) {
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          for (uint64_t offset = 0; offset != value.width; ++offset)
            talos_rt_claim_override_range_unlocked(
                context,
                talos_rt_canonical_net_bit_unlocked(context, absolute + offset),
                1, false, dynamicOverride ? overrideOwner : 0,
                retiredOverrideOwners);
        }
        if (status != TALOS_RT_OK)
          return status;
        status = talos_rt_retire_override_owners(
            context, std::move(retiredOverrideOwners));
        if (status != TALOS_RT_OK)
          return status;
        break;
      }
      // The formal of an input port whose data type is a handle (a string,
      // class handle, queue, ...) is a net whose only driver is the port
      // connection. Native code keeps the handle word in the driver and net
      // state as plain bits, rooted like a variable's word; so does the
      // packed path below, for a drive of the word and a read of the net.
      bool handleNetWord =
          (valueLayout.kind == TALOS_RT_DBREG_MANAGED ||
           valueLayout.kind == TALOS_RT_DBREG_STRING) &&
          !isOverride && !local && valueLayout.width == 64 &&
          descriptorKind ==
              (isLoad ? TALOS_RT_DESCRIPTOR_NET : TALOS_RT_DESCRIPTOR_DRIVER);
      if (handleNetWord && !isLoad) {
        uint64_t word = value.value[0];
        if (valueLayout.kind == TALOS_RT_DBREG_STRING
                ? talos_rt_validate_string(context, word) != TALOS_RT_OK
                : word != talos_rt_managed_word_from_object(
                              talos_rt_object_from_managed_word(word)))
          return TALOS_RT_INVALID_HANDLE;
      }
      if (valueLayout.kind == TALOS_RT_DBREG_MANAGED && !isOverride &&
          !handleNetWord) {
        if (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE ||
            valueLayout.width != 64 || local)
          return TALOS_RT_INVALID_HANDLE;
        // A view whose window falls outside the storage denotes no storage --
        // an out-of-range dynamic array element, say. The load then yields the
        // element default and the store is dropped, which is what the packed
        // path below does per bit. Misalignment stays an error: no view can
        // produce it, so it would mean a malformed image.
        if (start == kInvalidHandleStart || start < 0 || end - start < 64) {
          if (isLoad) {
            talos_rt_managed_word_v1 none = 0;
            std::memcpy(frame.data + valueLayout.offset, &none, sizeof(none));
          }
          break;
        }
        if (start % 64 != 0)
          return TALOS_RT_INVALID_HANDLE;
        talos_rt_managed_word_v1 managed = 0;
        talos_rt_managed_word_v1 previous = 0;
        if (instruction.opcode != TALOS_RT_DB_LOAD_STATE) {
          std::memcpy(&managed, frame.data + valueLayout.offset,
                      sizeof(managed));
          if (managed != talos_rt_managed_word_from_object(
                             talos_rt_object_from_managed_word(managed)))
            return TALOS_RT_INVALID_HANDLE;
        }
        std::lock_guard<TalosContextMutex> lock(context->mutex);
        if (automatic) {
          uint32_t id = 0;
          int64_t baseOffset = 0;
          if (!decodeAutomaticHandle(automaticBase, id, baseOffset)) {
            return TALOS_RT_INVALID_HANDLE;
          }
          auto found = context->nativeAutomaticStates.find(id);
          if (found == context->nativeAutomaticStates.end())
            return TALOS_RT_INVALID_HANDLE;
          NativeAutomaticState &state = found->second;
          if (state.managedRootRegistered) {
            if (baseOffset != 0 || start != 0)
              return TALOS_RT_INVALID_HANDLE;
            if (instruction.opcode == TALOS_RT_DB_LOAD_STATE)
              managed = talos_rt_managed_word_from_object(state.managedValue);
            else {
              previous = talos_rt_managed_word_from_object(state.managedValue);
              state.managedValue = talos_rt_object_from_managed_word(managed);
            }
          } else {
            if (start < 0 || baseOffset != start ||
                (static_cast<uint64_t>(start) & 63) != 0)
              return TALOS_RT_INVALID_HANDLE;
            uint64_t byteOffset = static_cast<uint64_t>(start) / 8;
            if (byteOffset > state.value.size() ||
                sizeof(managed) > state.value.size() - byteOffset ||
                std::find(state.managedRootByteOffsets.begin(),
                          state.managedRootByteOffsets.end(),
                          byteOffset) == state.managedRootByteOffsets.end())
              return TALOS_RT_INVALID_HANDLE;
            if (instruction.opcode == TALOS_RT_DB_LOAD_STATE)
              std::memcpy(&managed, state.value.data() + byteOffset,
                          sizeof(managed));
            else {
              std::memcpy(&previous, state.value.data() + byteOffset,
                          sizeof(previous));
              std::memcpy(state.value.data() + byteOffset, &managed,
                          sizeof(managed));
            }
          }
        } else {
          uint64_t absolute = static_cast<uint64_t>(start);
          if (boundedStatic) {
            auto found = context->nativeStaticStates.find(staticID);
            if (found == context->nativeStaticStates.end())
              return TALOS_RT_INVALID_HANDLE;
            absolute = found->second.bitOffset + static_cast<uint64_t>(start);
          }
          if (absolute % 64 != 0 || absolute / 64 >= context->stateValue.size())
            return TALOS_RT_INVALID_HANDLE;
          auto slot = context->stateValue[absolute / 64];
          if (instruction.opcode == TALOS_RT_DB_LOAD_STATE)
            managed = slot;
          else {
            previous = slot;
            if (isContinuous) {
              context->ensureContinuousHistory();
              context->continuousValue[absolute / 64] = managed;
              context->continuousMask[absolute / 64] = UINT64_MAX;
            }
            uint64_t mask = uint64_t{1} << (absolute % 64);
            bool forced = absolute / 64 < context->forceMask.size() &&
                          (context->forceMask[absolute / 64] & mask) != 0;
            bool assigned = absolute / 64 < context->assignMask.size() &&
                            (context->assignMask[absolute / 64] & mask) != 0;
            if (forced || assigned) {
              managed = previous;
            } else {
              slot = managed;
              talos_rt_sync_native_state_range_unlocked(context, absolute, 64);
            }
          }
        }
        if (instruction.opcode == TALOS_RT_DB_LOAD_STATE)
          std::memcpy(frame.data + valueLayout.offset, &managed,
                      sizeof(managed));
        else if (previous != managed &&
                 !(automatic &&
                   context->activeExecRegion == TALOS_RT_REGION_POSTPONED)) {
          uint64_t changedHandle =
              automatic       ? (automaticBase & ~uint64_t{UINT32_MAX}) |
                                    static_cast<uint32_t>(start)
              : boundedStatic ? encodeStaticHandle(staticID, start)
                              : static_cast<uint64_t>(start);
          if (changedHandle == UINT64_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          if (!talos_rt_publish_signal_occurrence_unlocked(
                  context, changedHandle, 64, TALOS_RT_SIGNAL_CHANGE))
            return context->schedulerStatus;
          talos_rt_invalidate_signal_snapshots_unlocked(context, changedHandle,
                                                        64);
          if (!talos_rt_notify_observer_signal_unlocked(context, changedHandle,
                                                        64))
            return context->schedulerStatus;
          if (++context->schedulerEpoch == 0)
            context->schedulerEpoch = 1;
        }
        break;
      }
      Frame *localFrame = nullptr;
      Layout localLayout;
      Logic localValue;
      NativeAutomaticState *automaticState = nullptr;
      const NativeStaticState *staticState = nullptr;
      if (local) {
        uint32_t frameID = (handleKind >> 16) & UINT32_C(0x7fff);
        uint32_t registerIndex = handleKind & UINT32_C(0xffff);
        if (frameID == 0 || frameID > state.callDepth + 1 ||
            !validRegister(state.frames[frameID]->function, registerIndex))
          return TALOS_RT_INVALID_HANDLE;
        localFrame = state.frames[frameID];
        localLayout = layoutAt(image, localFrame->function, registerIndex);
        if (localLayout.kind != TALOS_RT_DBREG_BITS &&
            localLayout.kind != TALOS_RT_DBREG_LOGIC &&
            localLayout.kind != TALOS_RT_DBREG_REAL32 &&
            localLayout.kind != TALOS_RT_DBREG_REAL64)
          return TALOS_RT_INVALID_HANDLE;
        localValue = readLogic(localFrame->data, localLayout);
      } else if (!context) {
        return TALOS_RT_INVALID_ARGUMENT;
      }
      bool changed = false;
      {
        std::unique_lock<TalosContextMutex> lock;
        if (!local)
          lock = std::unique_lock<TalosContextMutex>(context->mutex);
        if (automatic) {
          uint32_t id = 0;
          int64_t baseOffset = 0;
          if (!decodeAutomaticHandle(automaticBase, id, baseOffset) ||
              baseOffset != begin)
            return TALOS_RT_INVALID_HANDLE;
          auto found = context->nativeAutomaticStates.find(id);
          if (found == context->nativeAutomaticStates.end())
            return TALOS_RT_INVALID_HANDLE;
          automaticState = &found->second;
        } else if (boundedStatic) {
          auto found = context->nativeStaticStates.find(staticID);
          if (found == context->nativeStaticStates.end() ||
              staticBegin != begin || !context->execution ||
              found->second.bitOffset > context->execution->state_bit_count ||
              found->second.bitWidth >
                  context->execution->state_bit_count - found->second.bitOffset)
            return TALOS_RT_INVALID_HANDLE;
          staticState = &found->second;
        }
        if (isOverride) {
          if (start < 0 || value.width == 0 ||
              value.width > static_cast<uint64_t>(end - start))
            return TALOS_RT_INVALID_HANDLE;
          uint64_t overrideBegin =
              boundedStatic
                  ? staticState->bitOffset + static_cast<uint64_t>(start)
                  : static_cast<uint64_t>(start);
          if (!dynamicOverride || overrideClaim) {
            talos_rt_claim_override_range_unlocked(
                context, overrideBegin, value.width, isAssignOverride,
                dynamicOverride ? overrideOwner : 0, retiredOverrideOwners);
            if (!local && !automatic && context->proceduralSpecifyPaths)
              context->cancelProceduralTarget(overrideBegin, value.width);
          }
        }
        auto automaticBit = [](const std::vector<uint8_t> &plane,
                               uint64_t index) {
          return index / 8 < plane.size() &&
                 ((plane[index / 8] >> (index % 8)) & 1) != 0;
        };
        auto setAutomaticBit = [](std::vector<uint8_t> &plane, uint64_t index,
                                  bool enabled) {
          if (index / 8 >= plane.size())
            return;
          uint8_t mask = static_cast<uint8_t>(1u << (index % 8));
          plane[index / 8] =
              enabled ? plane[index / 8] | mask
                      : plane[index / 8] & static_cast<uint8_t>(~mask);
        };
        using PendingTransition = StorePendingTransition;
        std::vector<PendingTransition> transitions;
        if (isOverride) {
          // A Tier-3 force/assign can be followed immediately by a native
          // fragment or foreign reentry. Revoke direct addressing before
          // publishing the new ownership, even without an AOT schedule.
          invalidateNativeStaticSpecializationFastUnlocked(context);
          size_t limbs = context->stateValue.size();
          if (isAssignOverride) {
            if (context->assignMask.empty()) {
              context->assignMask.assign(limbs, 0);
              context->assignValue.assign(limbs, 0);
              if (context->twoState())
                context->assignUnknown.assignZero(limbs);
              else
                context->assignUnknown.assign(limbs, 0);
            }
          } else if (context->forceMask.empty()) {
            context->forceMask.assign(limbs, 0);
          }
        }
        if (isContinuous && !local && !automatic &&
            context->continuousMask.empty()) {
          size_t limbs = context->stateValue.size();
          context->continuousMask.assign(limbs, 0);
          context->continuousValue.assign(limbs, 0);
          if (context->twoState())
            context->continuousUnknown.assignZero(limbs);
          else
            context->continuousUnknown.assign(limbs, 0);
        }
        // As in native code, a drive of the characters a string driver
        // already holds keeps the driver's word (IEEE 1800-2023 6.16, 9.4.2),
        // so the net does not change. An undriven (Z) slot holds no string.
        if (handleNetWord && !isLoad &&
            valueLayout.kind == TALOS_RT_DBREG_STRING && start >= 0) {
          uint64_t at = static_cast<uint64_t>(start) +
                        (boundedStatic ? staticState->bitOffset : 0);
          if (at % 64 != 0 || at / 64 >= context->stateValue.size() ||
              at / 64 >= context->stateUnknown.size())
            return TALOS_RT_INVALID_HANDLE;
          talos_rt_string_v1 held = context->stateValue[at / 64];
          if (context->stateUnknown[at / 64] == 0 &&
              talos_rt_validate_string(context, held) == TALOS_RT_OK &&
              talos_rt_v1_string_compare(held, value.value[0]) == 0)
            value.value[0] = held;
        }
        bool equalStringContents = false;
        if (valueLayout.kind == TALOS_RT_DBREG_STRING && !isLoad &&
            !handleNetWord) {
          // A view whose window falls outside the storage denotes no
          // element -- an invalid index of a fixed-size array (IEEE
          // 1800-2023 7.4.5) -- so the store is dropped, as for a managed
          // word above.
          if (!local && descriptorKind == TALOS_RT_DESCRIPTOR_STORAGE &&
              valueLayout.width == 64 &&
              (start == kInvalidHandleStart || start < 0 || end - start < 64))
            break;
          if (local || descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE ||
              valueLayout.width != 64 || start < 0 || start % 64 != 0 ||
              end - start < 64)
            return TALOS_RT_INVALID_HANDLE;
          talos_rt_string_v1 previous = 0;
          talos_rt_string_v1 next = 0;
          std::memcpy(&next, frame.data + valueLayout.offset, sizeof(next));
          if (automatic) {
            uint32_t id = 0;
            int64_t baseOffset = 0;
            if (!decodeAutomaticHandle(automaticBase, id, baseOffset) ||
                baseOffset != start)
              return TALOS_RT_INVALID_HANDLE;
            auto found = context->nativeAutomaticStates.find(id);
            if (found == context->nativeAutomaticStates.end())
              return TALOS_RT_INVALID_HANDLE;
            NativeAutomaticState &state = found->second;
            uint64_t byteOffset = static_cast<uint64_t>(start) / 8;
            if (state.managedRootRegistered) {
              if (start != 0)
                return TALOS_RT_INVALID_HANDLE;
              previous = talos_rt_managed_word_from_object(state.managedValue);
            } else {
              if (byteOffset > state.value.size() ||
                  sizeof(previous) > state.value.size() - byteOffset)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(&previous, state.value.data() + byteOffset,
                          sizeof(previous));
            }
          } else {
            uint64_t absolute = static_cast<uint64_t>(start);
            if (boundedStatic) {
              auto found = context->nativeStaticStates.find(staticID);
              if (found == context->nativeStaticStates.end())
                return TALOS_RT_INVALID_HANDLE;
              absolute = found->second.bitOffset + static_cast<uint64_t>(start);
            }
            if (absolute % 64 != 0 ||
                absolute / 64 >= context->stateValue.size())
              return TALOS_RT_INVALID_HANDLE;
            previous = context->stateValue[absolute / 64];
          }
          if (talos_rt_validate_string(context, previous) != TALOS_RT_OK ||
              talos_rt_validate_string(context, next) != TALOS_RT_OK)
            return TALOS_RT_INVALID_HANDLE;
          equalStringContents = talos_rt_v1_string_compare(previous, next) == 0;
        }
        bool realValue = valueLayout.kind == TALOS_RT_DBREG_REAL32 ||
                         valueLayout.kind == TALOS_RT_DBREG_REAL64;
        bool storesReal = false;
        Logic oldReal{value.width, false, LimbVector(limbCount(value.width)),
                      LimbVector(limbCount(value.width))};
        uint64_t mirroredBegin = UINT64_MAX;
        uint64_t mirroredEnd = 0;
        // Fully bounded canonical reads share the native packed-plane helper.
        // Keep partial/invalid views on the bitwise path for IEEE 1800-2023
        // 11.5.1's per-bit X/zero fill. Publication overlays still run below.
        bool packedLoad = isLoad && !local && !automatic && start >= 0 &&
                          start >= begin && start <= end &&
                          value.width <= static_cast<uint64_t>(end - start);
        if (packedLoad) {
          uint64_t absolute = static_cast<uint64_t>(start);
          uint64_t available = boundedStatic ? staticState->bitWidth
                                             : context->stateValue.size() * 64;
          if (absolute > available || value.width > available - absolute)
            return TALOS_RT_INVALID_HANDLE;
          uint64_t source =
              boundedStatic ? staticState->bitOffset + absolute : absolute;
          // Canonical value and unknown planes normally have identical size.
          // Retain the old zero-fill behavior if an unknown plane is shorter.
          packedLoad =
              source <= context->stateUnknown.size() * 64 &&
              value.width <= context->stateUnknown.size() * 64 - source;
          if (packedLoad) {
            for (uint64_t bitIndex = 0; bitIndex < value.width;
                 bitIndex += 64) {
              uint64_t width = std::min<uint64_t>(64, value.width - bitIndex);
              value.value[bitIndex / 64] =
                  loadPackedBits(context->stateValue, source + bitIndex, width);
              value.unknown[bitIndex / 64] = loadPackedBits(
                  context->stateUnknown, source + bitIndex, width);
            }
          }
        }
        // A two-state automatic has no unknown plane. The packed helpers
        // read zero and discard writes for nullptr, just as automaticBit
        // and setAutomaticBit do for an empty plane.
        uint8_t *automaticUnknown =
            automaticState && !automaticState->unknown.empty()
                ? automaticState->unknown.data()
                : nullptr;
        auto hasAutomaticBytes = [&](uint64_t bytes) {
          return bytes <= automaticState->value.size() &&
                 (!automaticUnknown || bytes <= automaticState->unknown.size());
        };
        bool packedAutomaticLoad =
            isLoad && automatic && start >= 0 && start >= begin &&
            start <= end && value.width <= static_cast<uint64_t>(end - start);
        if (packedAutomaticLoad) {
          uint64_t absolute = static_cast<uint64_t>(start);
          if (absolute > automaticState->bitWidth ||
              value.width > automaticState->bitWidth - absolute)
            return TALOS_RT_INVALID_HANDLE;
          uint64_t bytes = (absolute + value.width + 7) / 8;
          packedAutomaticLoad = hasAutomaticBytes(bytes);
          if (packedAutomaticLoad)
            for (uint64_t bitIndex = 0; bitIndex < value.width;
                 bitIndex += 64) {
              uint64_t width = std::min<uint64_t>(64, value.width - bitIndex);
              value.value[bitIndex / 64] = loadPackedBytes(
                  automaticState->value.data(), absolute + bitIndex, width);
              value.unknown[bitIndex / 64] =
                  loadPackedBytes(automaticUnknown, absolute + bitIndex, width);
            }
        }
        // Native drives leave a mirror driver's slot stale (IEEE 1800-2023
        // 6.6.1: it equals the net bits it drives). Refresh the bits this
        // store addresses so its old value and change test are exact.
        if (!isLoad && !local && !automatic && !isOverride &&
            descriptorKind == TALOS_RT_DESCRIPTOR_DRIVER && begin < end) {
          uint64_t base = boundedStatic ? staticState->bitOffset : 0;
          refreshMirrorDriverSlots(image, context,
                                   base + static_cast<uint64_t>(begin),
                                   base + static_cast<uint64_t>(end));
        }
        // A fully bounded canonical or automatic store that no force,
        // assignment, override or conditional waiter observes per bit updates
        // both planes (and a continuous driver's record) and computes its
        // edges a word at a time. Every other store keeps the per-bit path
        // below.
        bool packedStore = !isLoad && !local && !isOverride &&
                           !dynamicOverride && !realValue &&
                           !equalStringContents && start >= 0 &&
                           start >= begin && start <= end &&
                           value.width <= static_cast<uint64_t>(end - start) &&
                           !talos_rt_has_conditional_signal_waiters(context);
        uint64_t packedStoreBit = 0;
        if (packedStore && automatic) {
          uint64_t absolute = static_cast<uint64_t>(start);
          uint64_t bytes = (absolute + value.width + 7) / 8;
          packedStoreBit = absolute;
          packedStore = absolute <= automaticState->bitWidth &&
                        value.width <= automaticState->bitWidth - absolute &&
                        hasAutomaticBytes(bytes);
        } else if (packedStore) {
          uint64_t absolute = static_cast<uint64_t>(start);
          uint64_t available = boundedStatic ? staticState->bitWidth
                                             : context->stateValue.size() * 64;
          packedStoreBit =
              boundedStatic ? staticState->bitOffset + absolute : absolute;
          // Whether a force or procedural-assign mask claims any stored bit.
          auto overlaps = [&](const std::vector<uint64_t> &mask) {
            if (mask.empty())
              return false;
            if (mask.size() * 64 < packedStoreBit + value.width)
              return true;
            for (uint64_t bitIndex = 0; bitIndex < value.width; bitIndex += 64)
              if (loadPackedBits(
                      mask, packedStoreBit + bitIndex,
                      std::min<uint64_t>(64, value.width - bitIndex)) != 0)
                return true;
            return false;
          };
          packedStore =
              absolute <= available && value.width <= available - absolute &&
              packedStoreBit + value.width <= context->stateValue.size() * 64 &&
              packedStoreBit + value.width <=
                  context->stateUnknown.size() * 64 &&
              !overlaps(context->forceMask) && !overlaps(context->assignMask);
        }
        bool realAggregate = !isLoad && !isOverride && !local &&
                             instruction.auxiliary && start >= begin &&
                             start >= 0 && start <= end &&
                             value.width <= static_cast<uint64_t>(end - start);
        bool unwatchedStaticStore =
            realAggregate && packedStore && boundedStatic && !automatic &&
            !isOverride && descriptorKind == TALOS_RT_DESCRIPTOR_STORAGE &&
            !context->overridesActive() && !context->signalDiagnosticsEnabled &&
            !context->wakeupCheck &&
            staticOnlyPublicationEnvironment(context) &&
            !staticSignalObjectWatched(context, staticID) &&
            (!context->nativeSchedulePlan ||
             staticID >= context->nativeScheduleFanoutRanges.size() ||
             context->nativeScheduleFanoutRanges[staticID].first ==
                 context->nativeScheduleFanoutRanges[staticID].second);
        PackedSignalTransitionBuffer packedTransitions(
            !unwatchedStaticStore && (packedStore || realAggregate)
                ? value.width
                : 0);
        bool packedTransition = false;
        if (packedStore) {
          for (uint64_t bitIndex = 0; bitIndex < value.width; bitIndex += 64) {
            uint64_t width = std::min<uint64_t>(64, value.width - bitIndex);
            uint64_t at = packedStoreBit + bitIndex;
            uint64_t newValue =
                value.value[bitIndex / 64] & packedWidthMask(width);
            uint64_t newUnknown =
                value.unknown[bitIndex / 64] & packedWidthMask(width);
            uint64_t oldValue = 0, oldUnknown = 0;
            if (automatic) {
              oldValue =
                  loadPackedBytes(automaticState->value.data(), at, width);
              oldUnknown = loadPackedBytes(automaticUnknown, at, width);
              storePackedBytes(automaticState->value.data(), at, width,
                               newValue);
              storePackedBytes(automaticUnknown, at, width, newUnknown);
            } else {
              oldValue = loadPackedBits(context->stateValue, at, width);
              oldUnknown = loadPackedBits(context->stateUnknown, at, width);
              if (isContinuous) {
                storePackedBits(context->continuousValue, at, width, newValue);
                storePackedBits(context->continuousUnknown, at, width,
                                newUnknown);
                storePackedBits(context->continuousMask, at, width, UINT64_MAX);
              }
              storePackedBits(context->stateValue, at, width, newValue);
              storePackedBits(context->stateUnknown, at, width, newUnknown);
            }
            uint64_t differs =
                (oldValue ^ newValue) | (oldUnknown ^ newUnknown);
            if (differs == 0)
              continue;
            changed = true;
            if (unwatchedStaticStore)
              continue;
            packedTransition = true;
            // transitionEdges, a word at a time.
            uint64_t oldZero = ~oldUnknown & ~oldValue;
            uint64_t oldOne = ~oldUnknown & oldValue;
            uint64_t newZero = ~newUnknown & ~newValue;
            uint64_t newOne = ~newUnknown & newValue;
            storePackedBytes(packedTransitions.bitsChanged(), bitIndex, width,
                             oldOne ^ newOne);
            storePackedBytes(packedTransitions.changed(), bitIndex, width,
                             differs);
            storePackedBytes(
                packedTransitions.posedge(), bitIndex, width,
                differs & ((oldZero & ~newZero) | (oldUnknown & newOne)));
            storePackedBytes(packedTransitions.negedge(), bitIndex, width,
                             differs &
                                 ((oldOne & ~newOne) | (oldUnknown & newZero)));
          }
          if (value.width != 0 && !automatic) {
            mirroredBegin = packedStoreBit;
            mirroredEnd = packedStoreBit + value.width;
          }
        }
        if (!local && !isLoad && !packedStore)
          transitions.reserve(static_cast<size_t>(std::min<uint64_t>(
              value.width, std::numeric_limits<size_t>::max())));
        for (uint64_t bitIndex =
                 packedLoad || packedAutomaticLoad || packedStore ? value.width
                                                                  : 0;
             bitIndex != value.width; ++bitIndex) {
          bool valid = bitIndex <= uint64_t{INT64_MAX} &&
                       start <= INT64_MAX - static_cast<int64_t>(bitIndex);
          int64_t coordinate =
              valid ? start + static_cast<int64_t>(bitIndex) : -1;
          valid &= coordinate >= begin && coordinate < end && coordinate >= 0;
          uint64_t absolute = valid ? static_cast<uint64_t>(coordinate) : 0;
          uint64_t available = local       ? localValue.width
                               : automatic ? automaticState->bitWidth
                               : boundedStatic
                                   ? staticState->bitWidth
                                   : context->stateValue.size() * 64;
          if (valid && absolute >= available)
            return TALOS_RT_INVALID_HANDLE;
          uint64_t storageBit =
              boundedStatic ? staticState->bitOffset + absolute : absolute;
          if (!valid) {
            if (instruction.opcode == TALOS_RT_DB_LOAD_STATE) {
              setBit(value.value, bitIndex, false);
              setBit(value.unknown, bitIndex, value.fourState);
            }
            continue;
          }
          if (isLoad) {
            bool loadedValue =
                automatic ? automaticBit(automaticState->value, absolute)
                : local   ? bit(localValue.value, storageBit)
                          : bit(context->stateValue, storageBit);
            bool loadedUnknown =
                automatic ? automaticBit(automaticState->unknown, absolute)
                : local   ? bit(localValue.unknown, storageBit)
                          : bit(context->stateUnknown, storageBit);
            setBit(value.value, bitIndex, loadedValue);
            setBit(value.unknown, bitIndex, loadedUnknown);
          } else {
            uint64_t forceMask = uint64_t{1} << (storageBit % 64);
            bool forced =
                storageBit / 64 < context->forceMask.size() &&
                (context->forceMask[storageBit / 64] & forceMask) != 0;
            bool assigned =
                storageBit / 64 < context->assignMask.size() &&
                (context->assignMask[storageBit / 64] & forceMask) != 0;
            bool newValue = bit(value.value, bitIndex);
            bool newUnknown = bit(value.unknown, bitIndex);
            if (isContinuous && !local && !automatic) {
              setBit(context->continuousValue, storageBit, newValue);
              setBit(context->continuousUnknown, storageBit, newUnknown);
              context->continuousMask[storageBit / 64] |= forceMask;
            }
            if (!isOverride && !local && !automatic && (forced || assigned))
              continue;
            bool oldValue = automatic
                                ? automaticBit(automaticState->value, absolute)
                            : local ? bit(localValue.value, storageBit)
                                    : bit(context->stateValue, storageBit);
            bool oldUnknown =
                automatic ? automaticBit(automaticState->unknown, absolute)
                : local   ? bit(localValue.unknown, storageBit)
                          : bit(context->stateUnknown, storageBit);
            if (dynamicOverride && !overrideClaim &&
                !talos_rt_override_owner_matches_unlocked(
                    context, storageBit, isAssignOverride, overrideOwner))
              continue;
            if (realValue)
              setBit(oldReal.value, bitIndex, oldValue);
            if (isOverride) {
              uint64_t limb = storageBit / 64;
              // Reevaluation updates the value, but usually leaves the same
              // bits assigned or forced (10.6.1, 10.6.2).
              if (isAssignOverride) {
                if (!assigned)
                  context->setAssignBits(limb, forceMask);
                setBit(context->assignValue, storageBit, newValue);
                setBit(context->assignUnknown, storageBit, newUnknown);
                if (forced) {
                  newValue = oldValue;
                  newUnknown = oldUnknown;
                }
              } else if (!forced) {
                context->setForceBits(limb, forceMask);
              }
            }
            // An assign below a force changes nothing that is visible (10.6.2).
            storesReal |= realValue && !(isAssignOverride && forced);
            if (!realValue && !equalStringContents) {
              changed |= oldValue != newValue;
              changed |= oldUnknown != newUnknown;
            }
            if (automatic) {
              setAutomaticBit(automaticState->value, absolute, newValue);
              setAutomaticBit(automaticState->unknown, absolute, newUnknown);
            } else if (local) {
              setBit(localValue.value, storageBit, newValue);
              setBit(localValue.unknown, storageBit, newUnknown);
            } else {
              if (oldValue != newValue)
                setBit(context->stateValue, storageBit, newValue);
              if (oldUnknown != newUnknown)
                setBit(context->stateUnknown, storageBit, newUnknown);
              mirroredBegin = std::min(mirroredBegin, storageBit);
              mirroredEnd = std::max(mirroredEnd, storageBit + 1);
            }
            if (!local && !realValue && !equalStringContents)
              transitions.push_back(
                  {bitIndex,
                   automatic       ? (automaticBase & ~uint64_t{UINT32_MAX}) |
                                         static_cast<uint32_t>(absolute)
                   : boundedStatic ? encodeStaticHandle(staticID, coordinate)
                                   : absolute,
                   oldValue, oldUnknown, newValue, newUnknown});
          }
        }
        // Bytecode is the tier-three authority for the canonical vectors, but
        // a native schedule plan can remain bound while individual actors
        // fall back to bytecode.  Keep its flat planes coherent immediately:
        // Preponed sampling and a later native handover may read them before
        // another generated fragment happens to touch the same byte.
        if (mirroredBegin != UINT64_MAX) {
          talos_rt_sync_native_state_range_unlocked(
              context, mirroredBegin, mirroredEnd - mirroredBegin);
          // IEEE 1800-2023 10.6: the override holds until its release or
          // deassign. A generated process then has to leave its direct stores
          // to this variable, as after talos_rt_v1_native_override.
          if (isOverride)
            talos_rt_aot_external_write_range_unlocked(
                context, mirroredBegin, mirroredEnd - mirroredBegin,
                /*persistent=*/true);
        }
        if (isLoad && !eventValue && !local && !automatic &&
            context->observerForcesCanonicalPlane &&
            context->conditionPublication) {
          uint64_t stable = UINT64_MAX;
          if (!encodeCanonicalHandle(frame.data + handleLayout.offset, stable))
            return TALOS_RT_INVALID_HANDLE;
          for (uint64_t bit = 0; bit != value.width; ++bit) {
            bool publishedValue = false;
            bool publishedUnknown = false;
            if (!talos_rt_read_clock_condition_publication_bit_unlocked(
                    context, stable, bit, publishedValue, publishedUnknown))
              continue;
            setBit(value.value, bit, publishedValue);
            setBit(value.unknown, bit, publishedUnknown);
          }
        }
        bool realNotified = false;
        if (realValue && !isLoad && !local) {
          uint32_t rw = static_cast<uint32_t>(value.width);
          uint64_t oldBits = oldReal.value[0];
          uint64_t newBits = value.value[0];
          changed = storesReal && !equalInertialBits(oldBits, newBits, rw);
          if (changed &&
              !(automatic &&
                context->activeExecRegion == TALOS_RT_REGION_POSTPONED)) {
            uint64_t realHandle =
                automatic       ? (automaticBase & ~uint64_t{UINT32_MAX}) |
                                      static_cast<uint32_t>(start)
                : boundedStatic ? encodeStaticHandle(staticID, start)
                                : static_cast<uint64_t>(start);
            if (oldBits != newBits && realBitsBothZero(oldBits, newBits, rw)) {
              if (!talos_rt_publish_real_sign_change_unlocked(
                      context, realHandle, value.width))
                return context->schedulerStatus;
            } else {
              if (!talos_rt_publish_signal_occurrence_unlocked(
                      context, realHandle, value.width, TALOS_RT_SIGNAL_CHANGE))
                return context->schedulerStatus;
              talos_rt_invalidate_signal_snapshots_unlocked(context, realHandle,
                                                            value.width);
              if (!talos_rt_notify_observer_signal_unlocked(context, realHandle,
                                                            value.width))
                return context->schedulerStatus;
              if (++context->schedulerEpoch == 0)
                context->schedulerEpoch = 1;
            }
            realNotified = true;
          }
        }
        // A blocking assignment publishes its complete packed value before
        // any observer samples it. Preserve per-bit edges in one range batch
        // instead of repeating the subscription lookup for every packed bit.
        if (realAggregate && !unwatchedStaticStore &&
            (packedStore || !transitions.empty()) &&
            !(automatic &&
              context->activeExecRegion == TALOS_RT_REGION_POSTPONED))
            [[unlikely]] {
          uint64_t handle =
              automatic       ? (automaticBase & ~uint64_t{UINT32_MAX}) |
                                    static_cast<uint32_t>(start)
              : boundedStatic ? encodeStaticHandle(staticID, start)
                              : static_cast<uint64_t>(start);
          if (talos_rt_status st = publishBytecodeRealAggregateStoreUnlocked(
                  image, context, instruction, handle, value, packedStore,
                  packedTransitions, transitions, packedTransition, changed);
              st != TALOS_RT_OK)
            return st;
        } else if (packedTransition &&
                   !(automatic &&
                     context->activeExecRegion == TALOS_RT_REGION_POSTPONED)) {
          uint64_t handle =
              automatic       ? (automaticBase & ~uint64_t{UINT32_MAX}) |
                                    static_cast<uint32_t>(start)
              : boundedStatic ? encodeStaticHandle(staticID, start)
                              : static_cast<uint64_t>(start);
          uint64_t sequence = 0;
          if (!talos_rt_publish_signal_transition_batch_unlocked(
                  context, handle, value.width, packedTransitions.changed(),
                  packedTransitions.posedge(), packedTransitions.negedge(), 0,
                  &sequence, nullptr, nullptr, nullptr, nullptr,
                  packedTransitions.bitsChanged()))
            return context->schedulerStatus;
          talos_rt_invalidate_signal_snapshots_unlocked(context, handle,
                                                        value.width);
          if (!talos_rt_notify_observer_signal_unlocked(context, handle,
                                                        value.width))
            return context->schedulerStatus;
        }
        if (!transitions.empty() &&
            !(automatic &&
              context->activeExecRegion == TALOS_RT_REGION_POSTPONED)) {
          uint64_t firstBit = transitions.front().bitIndex;
          uint64_t publicationWidth =
              transitions.back().bitIndex - firstBit + 1;
          PackedSignalTransitionBuffer packed(publicationWidth);
          bool anyTransition = false;
          for (const PendingTransition &transition : transitions) {
            uint32_t edges =
                transitionEdges(transition.oldValue, transition.oldUnknown,
                                transition.newValue, transition.newUnknown);
            if (edges == 0)
              continue;
            packed.record(transition.bitIndex - firstBit, edges,
                          (transition.oldValue && !transition.oldUnknown) !=
                              (transition.newValue && !transition.newUnknown));
            anyTransition = true;
          }
          if (anyTransition) {
            uint64_t sequence = 0;
            if (!talos_rt_publish_signal_transition_batch_unlocked(
                    context, transitions.front().handle, publicationWidth,
                    packed.changed(), packed.posedge(), packed.negedge(), 0,
                    &sequence, nullptr, nullptr, nullptr, nullptr,
                    packed.bitsChanged()))
              return context->schedulerStatus;
            talos_rt_invalidate_signal_snapshots_unlocked(
                context, transitions.front().handle, publicationWidth);
            if (talos_rt_keeps_signal_snapshots(context)) {
              for (const PendingTransition &transition : transitions) {
                if (transition.oldValue == transition.newValue &&
                    transition.oldUnknown == transition.newUnknown)
                  continue;
                context->signalValueSnapshots[transition.handle] = {
                    sequence, transition.newValue, transition.newUnknown};
              }
            }
            if (!talos_rt_notify_observer_signal_unlocked(
                    context, transitions.front().handle, publicationWidth))
              return context->schedulerStatus;
          }
        }
        bool driverStoreChanged = changed;
        if (!local && !automatic && !isOverride &&
            instruction.opcode == TALOS_RT_DB_STORE_STATE &&
            descriptorKind == TALOS_RT_DESCRIPTOR_DRIVER && begin < end &&
            (instruction.flags &
             TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION) == 0 &&
            !resolveBytecodeDriverStore(
                image, context,
                boundedStatic
                    ? static_cast<int64_t>(staticState->bitOffset) + begin
                    : begin,
                boundedStatic
                    ? static_cast<int64_t>(staticState->bitOffset) + end
                    : end,
                changed, driverStoreChanged))
          return TALOS_RT_INVALID_HANDLE;
        if (!local && changed && !realNotified &&
            ++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
        if (!local && !automatic && !isOverride &&
            instruction.opcode == TALOS_RT_DB_STORE_STATE &&
            descriptorKind == TALOS_RT_DESCRIPTOR_DRIVER && begin >= 0 &&
            begin < end &&
            (instruction.flags &
             TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION) != 0) {
          uint64_t defBegin = static_cast<uint64_t>(
              boundedStatic
                  ? static_cast<int64_t>(staticState->bitOffset) + begin
                  : begin);
          uint64_t defEnd = static_cast<uint64_t>(
              boundedStatic
                  ? static_cast<int64_t>(staticState->bitOffset) + end
                  : end);
          if (context->lastDeferredDriverBegin == defBegin &&
              context->lastDeferredDriverEnd == defEnd) {
            context->lastDeferredDriverChanged |= driverStoreChanged;
          } else {
            context->lastDeferredDriverBegin = defBegin;
            context->lastDeferredDriverEnd = defEnd;
            context->lastDeferredDriverChanged = driverStoreChanged;
          }
          context->lastDeferredDriverEpoch = context->schedulerEpoch;
        }
      }
      if (instruction.opcode == TALOS_RT_DB_STORE_STATE &&
          (instruction.flags & TALOS_RT_DB_STORE_STATE_CHANGED) != 0) {
        if ((instruction.flags &
             TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION) != 0)
          changed = false;
        Logic changedValue{1, false, LimbVector(1), LimbVector(1)};
        setBit(changedValue.value, 0, changed);
        write(instruction.destination, changedValue);
      }
      if (local && instruction.opcode == TALOS_RT_DB_STORE_STATE)
        writeLogic(localFrame->data, localLayout, localValue);
      if (isOverride) {
        talos_rt_status status = talos_rt_retire_override_owners(
            context, std::move(retiredOverrideOwners));
        if (status != TALOS_RT_OK)
          return status;
      }
      if (isLoad) {
        if (!eventValue) {
          write(valueRegister, value);
          break;
        }
        uint64_t stable = value.value[0];
        uint8_t *address = frame.data + valueLayout.offset;
        std::memset(address, 0, valueLayout.size);
        uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
        int64_t start = -1;
        int64_t end = -1;
        uint64_t base = 0;
        if (stable != UINT64_MAX) {
          if (isDynamicEventStableHandle(stable)) {
            start = static_cast<int64_t>(stable);
            end = start == INT64_MAX ? start : start + 1;
            base = stable;
          } else if (decodeGlobalHandle(stable, start)) {
            end = start == INT64_MAX ? start : start + 1;
            base = static_cast<uint64_t>(start);
          } else {
            return TALOS_RT_INVALID_HANDLE;
          }
        }
        std::memcpy(address, &kind, sizeof(kind));
        std::memcpy(address + 8, &base, sizeof(base));
        std::memcpy(address + 16, &start, sizeof(start));
        std::memcpy(address + 24, &end, sizeof(end));
      }
      break;
    }
    case TALOS_RT_DB_RELEASE_STATE: {
      if (context->activeExecRegion == TALOS_RT_REGION_POSTPONED)
        return TALOS_RT_INVALID_LIFECYCLE;
      Layout handleLayout = layout(instruction.source0);
      if (handleLayout.kind != TALOS_RT_DBREG_HANDLE)
        return TALOS_RT_INVALID_HANDLE;
      uint32_t handleKind = 0;
      int64_t start = kInvalidHandleStart, end = 0;
      uint64_t base = 0;
      std::memcpy(&handleKind, frame.data + handleLayout.offset, 4);
      std::memcpy(&base, frame.data + handleLayout.offset + 8, 8);
      std::memcpy(&start, frame.data + handleLayout.offset + 16, 8);
      std::memcpy(&end, frame.data + handleLayout.offset + 24, 8);
      bool local = (handleKind & kLocalHandleKind) != 0;
      bool automatic = (handleKind & kAutomaticHandleKind) != 0;
      uint32_t descriptorKind =
          handleKind & ~(kLocalHandleKind | kAutomaticHandleKind);
      uint32_t staticID = 0;
      int64_t staticBegin = 0;
      bool boundedStatic = !local && !automatic &&
                           decodeStaticHandle(base, staticID, staticBegin);
      if (local || automatic || start < 0 || start > end ||
          (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE &&
           descriptorKind != TALOS_RT_DESCRIPTOR_NET) ||
          (instruction.flags != TALOS_RT_DB_OVERRIDE_FORCE &&
           descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE))
        return TALOS_RT_INVALID_HANDLE;

      const NativeStaticState *staticState = nullptr;
      if (boundedStatic) {
        auto found = context->nativeStaticStates.find(staticID);
        if (found == context->nativeStaticStates.end() || staticBegin < 0 ||
            start < staticBegin ||
            static_cast<uint64_t>(end) > found->second.bitWidth)
          return TALOS_RT_INVALID_HANDLE;
        staticState = &found->second;
      } else if (static_cast<uint64_t>(end) > context->stateValue.size() * 64) {
        return TALOS_RT_INVALID_HANDLE;
      }
      uint64_t storageBegin =
          boundedStatic ? staticState->bitOffset + static_cast<uint64_t>(start)
                        : static_cast<uint64_t>(start);
      uint64_t width = static_cast<uint64_t>(end - start);
      bool releaseAssign = instruction.flags == TALOS_RT_DB_OVERRIDE_ASSIGN;
      std::vector<uint64_t> retiredOverrideOwners;

      if (descriptorKind == TALOS_RT_DESCRIPTOR_NET) {
        {
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          for (uint64_t offset = 0; offset != width; ++offset)
            talos_rt_release_override_range_unlocked(
                context,
                talos_rt_canonical_net_bit_unlocked(context,
                                                    storageBegin + offset),
                1, /*assign=*/false, retiredOverrideOwners);
        }
        // This clears the force bits. It has to see them, as only a net that
        // was forced takes the value of its drivers without the net's delay
        // (IEEE 1800-2023 10.6.2).
        talos_rt_status status =
            talos_rt_release_design_nets(context, storageBegin, width);
        if (status != TALOS_RT_OK)
          return status;
        status = talos_rt_retire_override_owners(
            context, std::move(retiredOverrideOwners));
        if (status != TALOS_RT_OK)
          return status;
        break;
      }

      if (instruction.flags == TALOS_RT_DB_OVERRIDE_REEVALUATED) {
        std::lock_guard<TalosContextMutex> lock(context->mutex);
        talos_rt_release_reevaluated_bits_unlocked(context, storageBegin,
                                                   width);
        break;
      }

      struct PendingTransition {
        uint64_t bitIndex;
        uint64_t handle;
        bool oldValue;
        bool oldUnknown;
        bool newValue;
        bool newUnknown;
      };
      std::vector<PendingTransition> transitions;
      transitions.reserve(static_cast<size_t>(
          std::min<uint64_t>(width, std::numeric_limits<size_t>::max())));
      {
        std::lock_guard<TalosContextMutex> lock(context->mutex);
        talos_rt_release_override_range_unlocked(context, storageBegin, width,
                                                 releaseAssign,
                                                 retiredOverrideOwners);
        for (uint64_t bitIndex = 0; bitIndex != width; ++bitIndex) {
          uint64_t storageBit = storageBegin + bitIndex;
          uint64_t mask = uint64_t{1} << (storageBit % 64);
          uint64_t limb = storageBit / 64;
          bool oldValue = bit(context->stateValue, storageBit);
          bool oldUnknown = bit(context->stateUnknown, storageBit);
          bool newValue = oldValue;
          bool newUnknown = oldUnknown;
          const bool released =
              context->isOverridden(releaseAssign, storageBit);
          if (released) {
            if (releaseAssign)
              context->clearAssignBits(limb, mask);
            else
              context->clearForceBits(limb, mask);
          }
          bool forced = limb < context->forceMask.size() &&
                        (context->forceMask[limb] & mask) != 0;
          bool assigned = limb < context->assignMask.size() &&
                          (context->assignMask[limb] & mask) != 0;
          bool retained = limb < context->continuousMask.size() &&
                          (context->continuousMask[limb] & mask) != 0;
          if (released && !forced && (assigned || retained)) {
            if (assigned) {
              newValue = bit(context->assignValue, storageBit);
              newUnknown = bit(context->assignUnknown, storageBit);
            } else {
              newValue = bit(context->continuousValue, storageBit);
              newUnknown = bit(context->continuousUnknown, storageBit);
            }
            setBit(context->stateValue, storageBit, newValue);
            setBit(context->stateUnknown, storageBit, newUnknown);
          }
          if (oldValue != newValue || oldUnknown != newUnknown) {
            int64_t coordinate = start + static_cast<int64_t>(bitIndex);
            transitions.push_back(
                {bitIndex,
                 boundedStatic ? encodeStaticHandle(staticID, coordinate)
                               : storageBit,
                 oldValue, oldUnknown, newValue, newUnknown});
          }
        }
        // IEEE 1800-2023 10.6.2: the released variable reveals its procedural
        // assign or retained continuous value. Report the range to the bound
        // native planes, the generated unknown summary and promotion
        // certificates, as talos_rt_v1_design_release does (two-tier B1).
        talos_rt_sync_native_state_range_unlocked(context, storageBegin, width);
        talos_rt_aot_release_range_unlocked(context, storageBegin, width);
        if (!transitions.empty()) {
          PackedSignalTransitionBuffer packed(width);
          for (const PendingTransition &transition : transitions)
            packed.record(
                transition.bitIndex,
                transitionEdges(transition.oldValue, transition.oldUnknown,
                                transition.newValue, transition.newUnknown),
                (transition.oldValue && !transition.oldUnknown) !=
                    (transition.newValue && !transition.newUnknown));
          uint64_t publishedHandle = boundedStatic
                                         ? encodeStaticHandle(staticID, start)
                                         : storageBegin;
          uint64_t sequence = 0;
          if (!talos_rt_publish_signal_transition_batch_unlocked(
                  context, publishedHandle, width, packed.changed(),
                  packed.posedge(), packed.negedge(), 0, &sequence, nullptr,
                  nullptr, nullptr, nullptr, packed.bitsChanged()))
            return context->schedulerStatus;
          talos_rt_invalidate_signal_snapshots_unlocked(context,
                                                        publishedHandle, width);
          if (talos_rt_keeps_signal_snapshots(context)) {
            for (const PendingTransition &transition : transitions)
              context->signalValueSnapshots[transition.handle] = {
                  sequence, transition.newValue, transition.newUnknown};
          }
          if (!talos_rt_notify_observer_signal_unlocked(context,
                                                        publishedHandle, width))
            return context->schedulerStatus;
        }
      }
      if (!transitions.empty() && ++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
      {
        talos_rt_status status = talos_rt_retire_override_owners(
            context, std::move(retiredOverrideOwners));
        if (status != TALOS_RT_OK)
          return status;
      }
      break;
    }
    case TALOS_RT_DB_JUMP:
      if (!copyMap(image, frame, frame, instruction.source0,
                   instruction.source1, context))
        return TALOS_RT_INVALID_BYTECODE;
      pc = instruction.immediate;
      break;
    case TALOS_RT_DB_BRANCH: {
      Logic condition = read(instruction.destination);
      if (anyUnknown(condition) || !isZero(condition)) {
        if (!copyMap(image, frame, frame, instruction.source0,
                     instruction.source1, context))
          return TALOS_RT_INVALID_BYTECODE;
        pc = instruction.immediate;
      }
      break;
    }
    case TALOS_RT_DB_CALL: {
      Function calleeFunction = functionAt(image, instruction.source0);
      if (state.callDepth >= 1024)
        return TALOS_RT_OUT_OF_RESOURCES;
      ScopedReusableByteBuffer storage(
          context, static_cast<size_t>(calleeFunction.scratchSize));
      Frame callee{calleeFunction, instruction.source0, storage.data(),
                   state.callDepth + 2};
      state.frames[callee.id] = &callee;
      ++state.callDepth;
      if (!copyMap(image, frame, callee, instruction.source1,
                   instruction.source2, context)) {
        --state.callDepth;
        return TALOS_RT_INVALID_BYTECODE;
      }
      talos_rt_fragment_action_v1 callerAction = *action;
      *action = {TALOS_RT_FRAGMENT_CONTINUE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
      talos_rt_status status =
          executeFunction(image, callee, context, canonicalFrame,
                          canonicalFrameSize, calleeFunction.firstInstruction,
                          budget, action, state, pendingActivation,
                          instruction.auxiliary, instruction.immediate, &frame);
      --state.callDepth;
      if (status != TALOS_RT_OK)
        return status;
      if (action->kind != TALOS_RT_FRAGMENT_CONTINUE)
        return TALOS_RT_OK;
      *action = callerAction;
      break;
    }
    case TALOS_RT_DB_VIRTUAL_CALL:
    case TALOS_RT_DB_INTERFACE_CALL:
    case TALOS_RT_DB_NATIVE_VIRTUAL_CALL:
    case TALOS_RT_DB_NATIVE_INTERFACE_CALL:
    case TALOS_RT_DB_NATIVE_DIRECT_CALL:
    case TALOS_RT_DB_NATIVE_DIRECT_TASK_CALL:
    case TALOS_RT_DB_NATIVE_VIRTUAL_TASK_CALL:
    case TALOS_RT_DB_NATIVE_INTERFACE_TASK_CALL: {
      bool task = isNativeTaskCall(instruction);
      talos_rt_object_v1 *receiver = nullptr;
      if (!isStaticMethodCall(instruction)) {
        Layout receiverLayout = layout(instruction.source0);
        talos_rt_managed_word_v1 receiverWord = 0;
        std::memcpy(&receiverWord, frame.data + receiverLayout.offset,
                    sizeof(receiverWord));
        receiver = talos_rt_object_from_managed_word(receiverWord);
        if (talos_rt_managed_word_from_object(receiver) != receiverWord)
          return TALOS_RT_INVALID_BYTECODE;
      }
      const talos_rt_method_descriptor_v1 *method = nullptr;
      talos_rt_method_descriptor_v1 exact{};
      talos_rt_status status;
      if (instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_CALL ||
          instruction.opcode == TALOS_RT_DB_NATIVE_DIRECT_TASK_CALL) {
        const auto *owner =
            talos_rt_managed_class_lookup(context, instruction.immediate);
        if (!owner)
          return TALOS_RT_INVALID_DESIGN;
        // IEEE 1800-2023 8.4: only member access through a null handle is
        // illegal, so a non-virtual call with a null receiver runs its
        // bytecode body, which reports any such access.
        bool nullReceiver = !isStaticMethodCall(instruction) && !receiver;
        if (!isStaticMethodCall(instruction) && receiver &&
            (!talos_rt_managed_object_belongs_to(context, receiver) ||
             !talos_rt_v1_object_is_instance(receiver, owner)))
          return TALOS_RT_INVALID_HANDLE;
        exact.bytecode_function = instruction.destination;
        exact.flags = task ? TALOS_RT_METHOD_TASK : 0;
        uint64_t lo = 0, hi = owner->direct_method_count;
        while (lo != hi) {
          uint64_t middle = lo + (hi - lo) / 2;
          if (owner->direct_methods[middle].bytecode_function <
              instruction.destination)
            lo = middle + 1;
          else
            hi = middle;
        }
        if (lo < owner->direct_method_count &&
            owner->direct_methods[lo].bytecode_function ==
                instruction.destination) {
          const auto &binding = owner->direct_methods[lo];
          if (bool(binding.flags & TALOS_RT_METHOD_STATIC) !=
                  isStaticMethodCall(instruction) ||
              bool(binding.flags & TALOS_RT_METHOD_TASK) != task)
            return TALOS_RT_INVALID_BYTECODE;
          if (!nullReceiver) {
            exact.native_entry = binding.native_entry;
            exact.native_sync_entry = binding.native_sync_entry;
          }
        }
        method = &exact;
        status = TALOS_RT_OK;
      } else if (instruction.opcode == TALOS_RT_DB_INTERFACE_CALL ||
                 instruction.opcode == TALOS_RT_DB_NATIVE_INTERFACE_CALL ||
                 instruction.opcode == TALOS_RT_DB_NATIVE_INTERFACE_TASK_CALL) {
        auto [interfaceID, ordinal] = operandAt(image, instruction.destination);
        status = talos_rt_v1_interface_method_resolve(
            receiver, interfaceID, ordinal, instruction.immediate, &method);
      } else {
        status = talos_rt_v1_method_resolve(receiver, instruction.destination,
                                            instruction.immediate, &method);
      }
      if (status != TALOS_RT_OK)
        return status;
      uint32_t outputs = methodCallOutputMap(image, instruction);
      if (!method || method->bytecode_function == TALOS_RT_METHOD_NO_BYTECODE ||
          method->bytecode_function >= image.functionCount)
        return TALOS_RT_TIER_UNAVAILABLE;
      Function calleeFunction = functionAt(image, method->bytecode_function);
      if (bool(calleeFunction.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) !=
              task ||
          bool(method->flags & TALOS_RT_METHOD_TASK) != task ||
          calleeFunction.argumentCount != instruction.source2 ||
          calleeFunction.resultCount != instruction.flags ||
          !validMap(image, frame.function, calleeFunction, instruction.source1,
                    instruction.source2) ||
          !validMap(image, calleeFunction, frame.function, outputs,
                    instruction.flags))
        return TALOS_RT_INVALID_BYTECODE;
      for (uint32_t index = 0; index != calleeFunction.argumentCount; ++index)
        if (operandAt(image, instruction.source1 + index).first != index)
          return TALOS_RT_INVALID_BYTECODE;
      for (uint32_t index = 0; index != calleeFunction.resultCount; ++index)
        if (operandAt(image, outputs + index).second !=
            calleeFunction.argumentCount + index)
          return TALOS_RT_INVALID_BYTECODE;
      auto native = task ? method->native_sync_entry : method->native_entry;
      if (isNativeMethodCall(instruction) && native) {
        // IEEE 1800-2023 8.6, 8.20/8.26 and 13.3/13.4: native execution
        // is synchronous in this bytecode activation. Its frame root provider
        // already keeps the receiver and all managed arguments alive.
        NativeMethodCallSite site =
            nativeMethodCallSite(image, instruction.auxiliary, task);
        ScopedCopyMapBuffer argumentStorage(
            context,
            size_t{site.argumentPlanes} * sizeof(talos_rt_method_argument_v1) +
                size_t{site.handleArguments} * sizeof(uint64_t));
        auto *arguments = reinterpret_cast<talos_rt_method_argument_v1 *>(
            argumentStorage.data());
        auto *handles = reinterpret_cast<uint64_t *>(
            argumentStorage.data() +
            size_t{site.argumentPlanes} * sizeof(talos_rt_method_argument_v1));
        bool nativeArguments = true;
        for (uint32_t index = 0; index != site.argumentPlanes; ++index) {
          const uint8_t *record = site.planes + uint64_t{index} * 16;
          Layout source = layout(read32(record));
          const void *data = frame.data + source.offset + read32(record + 4);
          if (site.handleArguments && source.kind == TALOS_RT_DBREG_HANDLE) {
            // IEEE 1800-2023 13.5: pass the same reference view, not its value.
            // A local interpreter address has no stable native identity. Fall
            // back before invoking or retaining anything in the native callee.
            if (!encodeCanonicalHandle(frame.data + source.offset, *handles,
                                       read32(record + 12))) {
              nativeArguments = false;
              break;
            }
            data = handles++;
          }
          new (arguments + index)
              talos_rt_method_argument_v1{data, read32(record + 8)};
        }
        if (nativeArguments) {
          ScopedCopyMapBuffer resultStorage(context, site.resultSize);
          // Native result layouts can contain alignment padding. Keep it
          // defined even for an in-bounds marshal plan naming those bytes.
          std::memset(resultStorage.data(), 0, site.resultSize);
          {
            NativeWriterScope writer(context, NativeWriter::Open);
            status = native(context, talos_rt_v1_gc_current_lane(context),
                            receiver, arguments, site.argumentPlanes,
                            resultStorage.data(), site.resultSize);
          }
          if (status != TALOS_RT_OK)
            return status;
          for (uint32_t index = 0; index != site.resultPlanes; ++index) {
            const uint8_t *record =
                site.planes + (uint64_t{site.argumentPlanes} + index) * 16;
            Layout destination = layout(read32(record));
            uint64_t stride =
                destination.kind == TALOS_RT_DBREG_LOGIC ||
                        destination.kind == TALOS_RT_DBREG_MANAGED_REF
                    ? destination.size / 2
                    : destination.size;
            uint8_t *to = frame.data + destination.offset + read32(record + 4);
            std::memset(to, 0, stride);
            uint32_t size = read32(record + 8);
            std::memcpy(to, resultStorage.data() + read32(record + 12), size);
            // Native iN stores leave high padding bits unspecified. Bytecode
            // registers keep both planes masked to their semantic width.
            if (destination.width % 8)
              to[size - 1] &= (1u << (destination.width % 8)) - 1;
          }
          if (task) {
            pc = continuationAt(image, frame.function.firstContinuation +
                                           site.continuation)
                     .instruction;
            continue;
          }
          break;
        }
      }
      if (task) {
        status = prepareTaskActivation(
            image, frame, context, method->bytecode_function,
            instruction.source1, instruction.source2, pendingActivation);
        if (status != TALOS_RT_OK)
          return status;
        auto site = nativeMethodCallSite(image, instruction.auxiliary, true);
        *action = {TALOS_RT_FRAGMENT_TASK_CALL,
                   TALOS_RT_SUSPEND_NONE,
                   continuationIdAt(image, frame.function, site.continuation),
                   0,
                   0,
                   0};
        return TALOS_RT_OK;
      }
      if (state.callDepth >= 1024)
        return TALOS_RT_OUT_OF_RESOURCES;
      ScopedReusableByteBuffer storage(
          context, static_cast<size_t>(calleeFunction.scratchSize));
      Frame callee{calleeFunction, method->bytecode_function, storage.data(),
                   state.callDepth + 2};
      state.frames[callee.id] = &callee;
      ++state.callDepth;
      if (!copyMap(image, frame, callee, instruction.source1,
                   instruction.source2, context)) {
        --state.callDepth;
        return TALOS_RT_INVALID_BYTECODE;
      }
      talos_rt_fragment_action_v1 callerAction = *action;
      *action = {TALOS_RT_FRAGMENT_CONTINUE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
      status = executeFunction(
          image, callee, context, canonicalFrame, canonicalFrameSize,
          calleeFunction.firstInstruction, budget, action, state,
          pendingActivation, outputs, instruction.flags, &frame);
      --state.callDepth;
      if (status != TALOS_RT_OK)
        return status;
      if (action->kind != TALOS_RT_FRAGMENT_CONTINUE)
        return TALOS_RT_OK;
      *action = callerAction;
      break;
    }
    case TALOS_RT_DB_RETURN:
      if (!copyMap(image, frame, frame, instruction.source0,
                   instruction.source1, context))
        return TALOS_RT_INVALID_BYTECODE;
      if (!caller)
        return TALOS_RT_OK;
      if (!copyMap(image, frame, *caller, returnFirst, returnCount, context))
        return TALOS_RT_INVALID_BYTECODE;
      return TALOS_RT_OK;
    case TALOS_RT_DB_CONTINUE:
      *action = {TALOS_RT_FRAGMENT_CONTINUE,
                 TALOS_RT_SUSPEND_NONE,
                 continuationIdAt(image, frame.function, instruction.immediate),
                 0,
                 0,
                 0};
      return TALOS_RT_OK;
    case TALOS_RT_DB_PROCESS_CONTROL: {
      Logic value = read(instruction.source0);
      if (anyUnknown(value) || value.value.size() != 1)
        return TALOS_RT_INVALID_BYTECODE;
      talos_rt_process_control_disposition disposition =
          TALOS_RT_PROCESS_CONTROL_CONTINUE;
      talos_rt_status status = talos_rt_v1_process_control(
          context, value.value[0], instruction.flags, &disposition);
      if (status != TALOS_RT_OK)
        return status;
      switch (disposition) {
      case TALOS_RT_PROCESS_CONTROL_CONTINUE:
        pc = continuationAt(image, frame.function.firstContinuation +
                                       instruction.immediate)
                 .instruction;
        continue;
      case TALOS_RT_PROCESS_CONTROL_SUSPEND_CURRENT:
        *action = {
            TALOS_RT_FRAGMENT_PROCESS_SUSPEND,
            TALOS_RT_SUSPEND_NONE,
            continuationIdAt(image, frame.function, instruction.immediate),
            0,
            0,
            0};
        break;
      case TALOS_RT_PROCESS_CONTROL_KILL_CURRENT:
        state.killedCurrent = true;
        *action = {
            TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
        break;
      default:
        return TALOS_RT_INVALID_ARGUMENT;
      }
      return TALOS_RT_OK;
    }
    case TALOS_RT_DB_SUSPEND: {
      uint64_t payload = 0;
      if (instruction.source0 != kInvalidRegister) {
        Logic value = read(instruction.source0);
        if (anyUnknown(value) || value.value.size() > 1)
          return TALOS_RT_INVALID_BYTECODE;
        payload = value.value[0];
      }
      if (context && context->saifReferenceModel &&
          instruction.flags == TALOS_RT_SUSPEND_DELAY) {
        if (!canonicalFrame || payload > canonicalFrameSize ||
            sizeof(talos_rt_wait_record_v1) > canonicalFrameSize - payload)
          return TALOS_RT_INVALID_FRAME;
        auto *wait = reinterpret_cast<talos_rt_wait_record_v1 *>(
            canonicalFrame + payload);
        wait->payload = 0;
      }
      *action = {TALOS_RT_FRAGMENT_SUSPEND,
                 static_cast<uint32_t>(instruction.flags),
                 continuationIdAt(image, frame.function, instruction.immediate),
                 instruction.auxiliary,
                 payload,
                 0};
      return TALOS_RT_OK;
    }
    case TALOS_RT_DB_TASK_CALL: {
      talos_rt_status status = prepareTaskActivation(
          image, frame, context, instruction.source0, instruction.source1,
          instruction.source2, pendingActivation);
      if (status != TALOS_RT_OK)
        return status;
      *action = {TALOS_RT_FRAGMENT_TASK_CALL,
                 TALOS_RT_SUSPEND_NONE,
                 continuationIdAt(image, frame.function, instruction.immediate),
                 0,
                 0,
                 0};
      return TALOS_RT_OK;
    }
    case TALOS_RT_DB_VIRTUAL_TASK_CALL:
    case TALOS_RT_DB_INTERFACE_TASK_CALL: {
      Layout receiverLayout = layout(instruction.source0);
      talos_rt_managed_word_v1 receiverWord = 0;
      std::memcpy(&receiverWord, frame.data + receiverLayout.offset,
                  sizeof(receiverWord));
      talos_rt_object_v1 *receiver =
          talos_rt_object_from_managed_word(receiverWord);
      if (talos_rt_managed_word_from_object(receiver) != receiverWord)
        return TALOS_RT_INVALID_BYTECODE;
      const talos_rt_method_descriptor_v1 *method = nullptr;
      talos_rt_status status;
      if (instruction.opcode == TALOS_RT_DB_INTERFACE_TASK_CALL) {
        auto [interfaceID, ordinal] = operandAt(image, instruction.destination);
        status = talos_rt_v1_interface_method_resolve(
            receiver, interfaceID, ordinal, instruction.immediate, &method);
      } else {
        status = talos_rt_v1_method_resolve(receiver, instruction.destination,
                                            instruction.immediate, &method);
      }
      if (status != TALOS_RT_OK)
        return status;
      if (!method || (method->flags & TALOS_RT_METHOD_TASK) == 0)
        return TALOS_RT_INVALID_ARGUMENT;
      if ((method->flags & TALOS_RT_METHOD_PURE) != 0 ||
          method->bytecode_function == TALOS_RT_METHOD_NO_BYTECODE)
        return TALOS_RT_TIER_UNAVAILABLE;
      status = prepareTaskActivation(
          image, frame, context, method->bytecode_function, instruction.source1,
          instruction.source2, pendingActivation);
      if (status != TALOS_RT_OK)
        return status;
      *action = {TALOS_RT_FRAGMENT_TASK_CALL,
                 TALOS_RT_SUSPEND_NONE,
                 continuationIdAt(image, frame.function, instruction.auxiliary),
                 0,
                 0,
                 0};
      return TALOS_RT_OK;
    }
    case TALOS_RT_DB_VPI_PUBLICATION_FENCE:
      // Images emitted before these checks moved onto publishing operations.
      if (talos_rt_v1_scheduler_termination_requested(context))
        return finishPublication();
      break;
    case TALOS_RT_DB_TERMINATE:
      *action = {TALOS_RT_FRAGMENT_TERMINATE,
                 TALOS_RT_SUSPEND_NONE,
                 0,
                 0,
                 instruction.immediate,
                 0};
      return TALOS_RT_OK;
    case TALOS_RT_DB_FAIL: {
      Layout status = layout(instruction.source0);
      if (status.kind != TALOS_RT_DBREG_STATUS)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t value;
      std::memcpy(&value, frame.data + status.offset, sizeof(value));
      if (value == 0)
        break;
      // IEEE 1800-2023 9.7: a callee killed the process running this frame
      // (an exported subroutine a DPI call reentered, or a native callable).
      // The runtime has cancelled it; terminate as a kill in this body does.
      if (value == TALOS_RT_PROCESS_KILLED_CURRENT) {
        state.killedCurrent = true;
        *action = {
            TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
        return TALOS_RT_OK;
      }
      if (value > TALOS_RT_FATAL && value != TALOS_RT_NULL_HANDLE)
        return TALOS_RT_INVALID_BYTECODE;
      return static_cast<talos_rt_status>(value);
    }
    case TALOS_RT_DB_INTRINSIC: {
      talos_rt_status status = invokeIntrinsic(
          image, frame, context, static_cast<uint32_t>(instruction.immediate));
      // IEEE 1800-2023 9.7, 24.7: the intrinsic ($exit) killed the process
      // running this frame; terminate as a kill in this body does.
      if (status == TALOS_RT_PROCESS_KILLED_CURRENT) {
        state.killedCurrent = true;
        *action = {
            TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
        return TALOS_RT_OK;
      }
      if (status != TALOS_RT_OK)
        return status;
      break;
    }
    default:
      return TALOS_RT_INVALID_BYTECODE;
    }
    // A callback can return from a packed write, force/release, or an
    // intrinsic implementing a managed write. Finish before fetching the
    // next instruction. The outer callers propagate this normal TERMINATE
    // action through nested HDL calls (IEEE 1800-2023 38.4).
    if (publicationFences &&
        (instruction.opcode == TALOS_RT_DB_STORE_STATE ||
         instruction.opcode == TALOS_RT_DB_OVERRIDE_STATE ||
         instruction.opcode == TALOS_RT_DB_RELEASE_STATE ||
         instruction.opcode == TALOS_RT_DB_INTRINSIC) &&
        talos_rt_v1_scheduler_termination_requested(context))
      return finishPublication();
  }
  return TALOS_RT_INVALID_BYTECODE;
}

std::optional<uint64_t> continuationPC(const Image &image,
                                       const Function &function,
                                       uint32_t continuation) {
  uint64_t low = 0, high = function.continuationCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (continuationAt(image, function.firstContinuation + middle).id <
        continuation)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == function.continuationCount)
    return std::nullopt;
  Continuation entry = continuationAt(image, function.firstContinuation + low);
  if (entry.id != continuation)
    return std::nullopt;
  return entry.instruction;
}

std::optional<uint32_t> continuationScheduleRank(const Image &image,
                                                 const Function &function,
                                                 uint32_t continuation) {
  uint64_t low = 0, high = function.continuationCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (continuationAt(image, function.firstContinuation + middle).id <
        continuation)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == function.continuationCount)
    return std::nullopt;
  Continuation entry = continuationAt(image, function.firstContinuation + low);
  if (entry.id != continuation)
    return std::nullopt;
  return entry.scheduleRank;
}

TALOS_RT_FEATURE_HELPER bool
designReadyCohortLater(const DesignReadyCohortEntry &lhs,
                       const DesignReadyCohortEntry &rhs) {
  return std::tuple{lhs.region, lhs.rank, lhs.insertionSequence} >
         std::tuple{rhs.region, rhs.rank, rhs.insertionSequence};
}

TALOS_RT_FEATURE_HELPER bool classifyDirectDesignReadyCohortMember(
    const ScheduledDesignTask &task, uint32_t activePhase,
    uint32_t unstartedActorRegion, DesignReadyCohortEntry &entry) {
  if (task.id == 0 || task.terminated || task.explicitlySuspended ||
      task.phase != activePhase || task.urgent || task.prioritySignal)
    return false;
  // Ordinary first activations are already runnable. Cache the same rank as
  // the exact selector during root startup, when thousands of them coexist.
  // Restrict this case to Active, which precedes every other home region.
  if (!task.started && task.suspendKind == TALOS_RT_SUSPEND_NONE &&
      task.queuedRegion == TALOS_RT_REGION_ACTIVE && !task.finalProcedure &&
      !task.signalTriggered && !task.signalLatch) {
    entry = {task.id, TALOS_RT_REGION_ACTIVE, talos_rt_scheduler_rank(task),
             task.insertionSequence};
    return true;
  }
  if (!task.started || (task.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
                        task.suspendKind != TALOS_RT_SUSPEND_EDGE))
    return false;
  bool signalTriggered =
      task.signalTriggered || (task.signalLatch && task.signalLatch->triggered);
  if (!signalTriggered ||
      (task.queuedRegion >= unstartedActorRegion && !task.prioritySignal))
    return false;
  // Clause 31 slot-final waits are a tiny cold feature cohort whose effective
  // scheduler region depends on its wait flag. Keep them out of the ordinary
  // direct-signal cache so the common entry layout and classifier stay flat.
  const talos_rt_wait_record_v1 *wait = designTaskCurrentWait(task);
  if (talos_rt_is_slot_final_clock_occurrence_wait(wait))
    return false;
  entry.id = task.id;
  entry.region = designTaskOrderingRegion(task, signalTriggered);
  entry.rank = talos_rt_scheduler_rank(task);
  entry.insertionSequence = task.insertionSequence;
  return true;
}

// Keep slow rescans within the leading R^2/2 cost of exact ready rescans.
// R >= 2*S implies R*S <= R^2/2.
static bool profitableDesignReadyCohort(size_t ready, size_t slow) {
  return ready > minCachedDesignSignalCohort && slow <= ready / 2;
}

// A direct publication appends one poll ID and advances the generation
// once. Check both deltas before using the suffix. A duplicate, a different
// scheduler mutation or generation wrap requires a fresh selection.
static bool extendDesignReadyCohort(talos_rt_context *context,
                                    DesignReadyCohortState &cohort,
                                    uint32_t activePhase) {
  if (!cohort.canExtend ||
      !talos_rt_unstarted_actors(context, activePhase).empty())
    return false;
  auto &ready = cohort.ready;
  const auto &poll = context->designPollCandidates;
  size_t count = ready.size() + cohort.pendingWakes;
  // A fresh build would reject this shape and switch to live poll order.
  if (poll.size() > minCachedDesignSignalCohort &&
      !profitableDesignReadyCohort(count, cohort.slowCandidates.size()))
    return false;
  for (auto it = poll.end() - cohort.pendingWakes; it != poll.end(); ++it) {
    auto indexed = context->scheduledDesignTaskIndices.find(*it);
    if (indexed == context->scheduledDesignTaskIndices.end() ||
        indexed->second >= context->scheduledDesignTasks.size())
      return false;
    const auto &task = context->scheduledDesignTasks[indexed->second];
    DesignReadyCohortEntry entry;
    if (task.id != *it ||
        !schedulerRegionEligible(context, task.queuedRegion) ||
        !classifyDirectDesignReadyCohortMember(task, activePhase, UINT32_MAX,
                                               entry))
      return false;
    ready.push_back(entry);
    std::push_heap(ready.begin(), ready.end(), designReadyCohortLater);
  }
  cohort.pendingWakes = 0;
  cohort.selectionGeneration = context->schedulerSelectionGeneration;
  return true;
}

TALOS_RT_FEATURE_TEXT bool trySelectCachedDesignReadyCohort(
    talos_rt_context *context, uint32_t activePhase,
    uint32_t unstartedActorRegion, size_t &candidateIndex,
    DesignReadyCohortEntry &selected) {
  DesignReadyCohortState *cohort = context->designReadyCohort.get();
  if (!cohort || !cohort->valid ||
      context->nativeScheduleDesignTaskFilterActive ||
      cohort->selectionGeneration > context->schedulerSelectionGeneration ||
      context->schedulerSelectionGeneration - cohort->selectionGeneration !=
          cohort->pendingWakes ||
      cohort->schedulerTime != context->schedulerTime ||
      cohort->runningFinals != context->schedulerRunningFinals ||
      cohort->nextDesignTaskID != context->nextDesignTaskID ||
      cohort->ready.size() + cohort->slowCandidates.size() +
              cohort->pendingWakes !=
          context->designPollCandidates.size() ||
      (cohort->pendingWakes &&
       !extendDesignReadyCohort(context, *cohort, activePhase)) ||
      cohort->ready.empty())
    return false;

  const DesignReadyCohortEntry &cached = cohort->ready.front();
  auto indexed = context->scheduledDesignTaskIndices.find(cached.id);
  if (indexed == context->scheduledDesignTaskIndices.end() ||
      indexed->second >= context->scheduledDesignTasks.size() ||
      !context->designPollCandidates.count(cached.id))
    return false;
  candidateIndex = indexed->second;
  const ScheduledDesignTask &task =
      context->scheduledDesignTasks[candidateIndex];
  DesignReadyCohortEntry current;
  if (context->signalDiagnosticsEnabled) {
    ++context->signalDiagnostics.candidateScans;
    ++context->signalDiagnostics.readinessCalls;
  }
  if (!classifyDirectDesignReadyCohortMember(task, activePhase,
                                             unstartedActorRegion, current) ||
      current.id != cached.id || current.region != cached.region ||
      current.rank != cached.rank ||
      current.insertionSequence != cached.insertionSequence)
    return false;
  selected = cached;
  return true;
}

TALOS_RT_FEATURE_TEXT void
installDesignReadyCohort(talos_rt_context *context,
                         std::vector<DesignReadyCohortEntry> ready,
                         std::vector<uint64_t> slowCandidates, bool canExtend) {
  std::make_heap(ready.begin(), ready.end(), designReadyCohortLater);
  if (!context->designReadyCohort)
    context->designReadyCohort = std::make_unique<DesignReadyCohortState>();
  DesignReadyCohortState &cohort = *context->designReadyCohort;
  cohort.ready = std::move(ready);
  cohort.slowCandidates = std::move(slowCandidates);
  cohort.selectionGeneration = context->schedulerSelectionGeneration;
  cohort.schedulerTime = context->schedulerTime;
  cohort.nextDesignTaskID = context->nextDesignTaskID;
  cohort.suppressedCandidateHighWater = 0;
  cohort.runningFinals = context->schedulerRunningFinals;
  cohort.valid = true;
  cohort.suppressed = false;
  // Compaction after a kill rebuilds poll order, losing the append-only
  // suffix. A later kill invalidates the cohort at process control.
  cohort.canExtend = canExtend && !context->schedulerDeadDesignTaskCount;
  cohort.pendingWakes = 0;
  context->designReadyCohortExactScan = false;
}

TALOS_RT_FEATURE_TEXT void suppressDesignReadyCohort(talos_rt_context *context,
                                                     bool persistent) {
  if (!context->designReadyCohort)
    context->designReadyCohort = std::make_unique<DesignReadyCohortState>();
  DesignReadyCohortState &cohort = *context->designReadyCohort;
  cohort.ready.clear();
  cohort.slowCandidates.clear();
  cohort.selectionGeneration = context->schedulerSelectionGeneration;
  cohort.schedulerTime = context->schedulerTime;
  cohort.nextDesignTaskID = context->nextDesignTaskID;
  cohort.suppressedCandidateHighWater = context->designPollCandidates.size();
  cohort.runningFinals = context->schedulerRunningFinals;
  cohort.valid = false;
  cohort.suppressed = true;
  cohort.requiresLivePollOrder |= persistent;
  context->designReadyCohortExactScan = persistent;
}

bool designReadyCohortSuppressed(const talos_rt_context *context) {
  const DesignReadyCohortState *cohort = context->designReadyCohort.get();
  return cohort && cohort->suppressed &&
         !context->nativeScheduleDesignTaskFilterActive &&
         cohort->nextDesignTaskID == context->nextDesignTaskID &&
         context->designPollCandidates.size() <=
             cohort->suppressedCandidateHighWater &&
         cohort->selectionGeneration == context->schedulerSelectionGeneration &&
         cohort->schedulerTime == context->schedulerTime &&
         cohort->runningFinals == context->schedulerRunningFinals;
}

void invalidateDesignReadyCohort(talos_rt_context *context) {
  talos_rt_invalidate_design_ready_cohort(context);
}

void rebuildDesignSchedulerIndexUnlocked(talos_rt_context *context) {
  if (auto *cohort = context->designReadyCohort.get();
      cohort && cohort->pendingWakes)
    cohort->valid = false;
  context->scheduledDesignTaskIndices.clear();
  context->designPollCandidates.clear();
  context->scheduledDesignTaskIndices.reserve(
      context->scheduledDesignTasks.size());
  context->designPollCandidates.reserve(context->scheduledDesignTasks.size());
  for (size_t index = 0; index != context->scheduledDesignTasks.size();
       ++index) {
    const ScheduledDesignTask &task = context->scheduledDesignTasks[index];
    context->scheduledDesignTaskIndices[task.id] = index;
    talos_rt_index_design_task_unlocked(context, task);
  }
}

} // namespace

void talos_rt_release_design_task_states_unlocked(talos_rt_context *context,
                                                  uint64_t taskID) {
  releaseDesignTaskOwnedStatesUnlocked(context, taskID);
}

talos_rt_status talos_rt_execute_design_observer(
    const talos_rt_execution_descriptor_v1 &execution,
    talos_rt_context *context, uint32_t functionIndex,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t outputLimbs) noexcept {
  if (!context || !value || !unknown || (captureCount != 0 && !captures))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ManagedExecutionScope managedExecution(context);
    if (managedExecution.getStatus() != TALOS_RT_OK)
      return managedExecution.getStatus();
    talos_rt_design_bytecode_entry_v1 entry{&execution, functionIndex, 0};
    Image imageStorage;
    const Image *validated = activationImage(entry, context, imageStorage);
    if (!validated || functionIndex >= validated->functionCount)
      return TALOS_RT_INVALID_BYTECODE;
    const Image &image = *validated;
    const talos_rt_observer_descriptor_v1 *descriptor = nullptr;
    for (uint64_t index = 0; index != execution.observer_count; ++index)
      if (execution.observers[index].bytecode_function == functionIndex) {
        descriptor = &execution.observers[index];
        break;
      }
    if (!descriptor || descriptor->capture_count != captureCount)
      return TALOS_RT_INVALID_DESIGN;
    Function function = functionAt(image, functionIndex);
    if (function.id != descriptor->code_unit_id ||
        function.argumentCount != captureCount + 1 ||
        function.resultCount != 1 ||
        (function.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout contextLayout = layoutAt(image, function, 0);
    Layout resultLayout = layoutAt(image, function, function.argumentCount);
    bool fourState = (descriptor->flags & TALOS_RT_OBSERVER_FOUR_STATE) != 0;
    uint32_t expectedKind =
        (descriptor->flags & TALOS_RT_OBSERVER_REAL32) != 0
            ? TALOS_RT_DBREG_REAL32
        : (descriptor->flags & TALOS_RT_OBSERVER_REAL64) != 0
            ? TALOS_RT_DBREG_REAL64
        : fourState ? TALOS_RT_DBREG_LOGIC
                    : TALOS_RT_DBREG_BITS;
    if (contextLayout.kind != TALOS_RT_DBREG_HANDLE ||
        contextLayout.size != 32 || resultLayout.kind != expectedKind ||
        resultLayout.width != descriptor->result_width)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t resultLimbs =
        static_cast<uint32_t>((uint64_t{descriptor->result_width} + 63) / 64);
    if (outputLimbs < resultLimbs)
      return TALOS_RT_ARGUMENT_MISMATCH;
    ScopedReusableByteBuffer storage(context,
                                     static_cast<size_t>(function.scratchSize));
    Frame frame{function, functionIndex, storage.data(), 1};
    {
      std::lock_guard<TalosContextMutex> captureLock(context->mutex);
      for (uint32_t index = 0; index != captureCount; ++index) {
        Layout layout = layoutAt(image, function, index + 1);
        uint8_t *address = frame.data + layout.offset;
        uint64_t stable = captures[index].stable_id;
        const talos_rt_observer_capture_abi_v1 &abi =
            descriptor->capture_abi[index];
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF) {
          if (layout.kind != TALOS_RT_DBREG_ARGUMENT_REF || layout.size != 24 ||
              captures[index].payload1 > 2 || captures[index].payload2 != 0)
            return TALOS_RT_INVALID_BYTECODE;
          std::memcpy(address, &captures[index], 24);
          continue;
        }
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_MANAGED) {
          if ((layout.kind != TALOS_RT_DBREG_MANAGED &&
               layout.kind != TALOS_RT_DBREG_STRING) ||
              layout.size != 8)
            return TALOS_RT_INVALID_BYTECODE;
          std::memcpy(address, &stable, sizeof(stable));
          continue;
        }
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_COVERGROUP) {
          if (layout.kind != TALOS_RT_DBREG_BITS || layout.width != 64 ||
              layout.size != 8)
            return TALOS_RT_INVALID_BYTECODE;
          std::memcpy(address, &stable, sizeof(stable));
          continue;
        }
        if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_VALUE) {
          if (layout.kind != TALOS_RT_DBREG_BITS || layout.width != abi.width ||
              layout.size != 8 || abi.width > 64)
            return TALOS_RT_INVALID_BYTECODE;
          uint64_t bits = abi.width == 64
                              ? stable
                              : stable & ((uint64_t{1} << abi.width) - 1);
          std::memcpy(address, &bits, sizeof(bits));
          continue;
        }
        if (layout.kind != TALOS_RT_DBREG_HANDLE || layout.size != 32)
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t kind = abi.kind == TALOS_RT_OBSERVER_CAPTURE_STORAGE
                            ? TALOS_RT_DESCRIPTOR_STORAGE
                        : abi.kind == TALOS_RT_OBSERVER_CAPTURE_NET
                            ? TALOS_RT_DESCRIPTOR_NET
                        : abi.kind == TALOS_RT_OBSERVER_CAPTURE_EVENT
                            ? TALOS_RT_DESCRIPTOR_EVENT
                            : TALOS_RT_DESCRIPTOR_DRIVER;
        int64_t start = kInvalidHandleStart;
        int64_t begin = 0;
        int64_t end = 0;
        uint64_t base = 0;
        uint32_t dynamicID = 0;
        int64_t dynamicOffset = 0;
        if (isDynamicEventHandle(kind, stable)) {
          start = static_cast<int64_t>(stable);
          begin = start;
          end = start == INT64_MAX ? start : start + 1;
          base = stable;
        } else if (decodeAutomaticHandle(stable, dynamicID, dynamicOffset)) {
          if (kind != TALOS_RT_DESCRIPTOR_STORAGE)
            return TALOS_RT_INVALID_HANDLE;
          auto found = context->nativeAutomaticStates.find(dynamicID);
          if (found == context->nativeAutomaticStates.end() ||
              found->second.bitWidth > uint64_t{INT64_MAX})
            return TALOS_RT_INVALID_HANDLE;
          kind |= kAutomaticHandleKind;
          start = dynamicOffset;
          int64_t available = static_cast<int64_t>(found->second.bitWidth);
          if (start > INT64_MAX - static_cast<int64_t>(abi.width))
            return TALOS_RT_INVALID_HANDLE;
          begin = std::max<int64_t>(0, start);
          end = std::min<int64_t>(available,
                                  start + static_cast<int64_t>(abi.width));
          if (begin > end)
            begin = end;
          base = encodeAutomaticHandle(dynamicID, begin);
        } else if (decodeStaticHandle(stable, dynamicID, dynamicOffset)) {
          auto found = context->nativeStaticStates.find(dynamicID);
          if (found == context->nativeStaticStates.end() ||
              found->second.bitWidth > uint64_t{INT64_MAX})
            return TALOS_RT_INVALID_HANDLE;
          start = dynamicOffset;
          int64_t available = static_cast<int64_t>(found->second.bitWidth);
          if (start > INT64_MAX - static_cast<int64_t>(abi.width))
            return TALOS_RT_INVALID_HANDLE;
          begin = std::max<int64_t>(0, start);
          end = std::min<int64_t>(available,
                                  start + static_cast<int64_t>(abi.width));
          if (begin > end)
            begin = end;
          base = encodeStaticHandle(dynamicID, begin);
        } else if (decodeGlobalHandle(stable, start)) {
          begin = start;
          if (kind <= TALOS_RT_DESCRIPTOR_DRIVER) {
            if (start > INT64_MAX - static_cast<int64_t>(abi.width))
              return TALOS_RT_INVALID_HANDLE;
            int64_t available =
                execution.state_bit_count <= uint64_t{INT64_MAX}
                    ? static_cast<int64_t>(execution.state_bit_count)
                    : 0;
            begin = std::max<int64_t>(0, start);
            end = std::min<int64_t>(available,
                                    start + static_cast<int64_t>(abi.width));
            if (begin > end)
              begin = end;
          } else {
            end = start == INT64_MAX ? start : start + 1;
          }
          base = static_cast<uint64_t>(begin);
        } else {
          return TALOS_RT_INVALID_HANDLE;
        }
        std::memcpy(address, &kind, 4);
        std::memcpy(address + 8, &base, 8);
        std::memcpy(address + 16, &start, 8);
        std::memcpy(address + 24, &end, 8);
      }
    }
    ExecutionState state;
    state.frames[frame.id] = &frame;
    StepBudget budget{UINT64_MAX, 0};
    talos_rt_fragment_action_v1 action{};
    talos_rt_status status = executeFunction(image, frame, context, nullptr, 0,
                                             function.firstInstruction, budget,
                                             &action, state, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    // The expression killed the process it is evaluated for (IEEE 1800-2023
    // 9.7). That process is waiting, not running, so nothing terminates it
    // here: report the kill, as native evaluation does, instead of a value.
    if (state.killedCurrent)
      return TALOS_RT_PROCESS_KILLED_CURRENT;
    Layout result = layoutAt(image, function, function.argumentCount);
    Logic evaluated = readLogic(frame.data, result);
    std::fill(value, value + outputLimbs, 0);
    std::fill(unknown, unknown + outputLimbs, 0);
    std::copy(evaluated.value.begin(), evaluated.value.end(), value);
    if (evaluated.fourState)
      std::copy(evaluated.unknown.begin(), evaluated.unknown.end(), unknown);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_execute_design_export(
    const talos_rt_execution_descriptor_v1 &execution,
    const talos_rt_export_descriptor_v1 &descriptor, talos_rt_context *context,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount) noexcept {
  if (!context || inputCount != descriptor.input_count ||
      outputCount != descriptor.output_count || (inputCount != 0 && !inputs) ||
      (outputCount != 0 && !outputs) ||
      descriptor.bytecode_function == TALOS_RT_EXPORT_NO_BYTECODE)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ManagedExecutionScope managedExecution(context);
    if (managedExecution.getStatus() != TALOS_RT_OK)
      return managedExecution.getStatus();
    uint32_t functionIndex = descriptor.bytecode_function;
    talos_rt_design_bytecode_entry_v1 entry{&execution, functionIndex, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image) ||
        functionIndex >= image.functionCount)
      return TALOS_RT_INVALID_BYTECODE;
    Function function = functionAt(image, functionIndex);
    if (function.id != descriptor.code_unit_id ||
        function.argumentCount != inputCount + 1 ||
        function.resultCount != outputCount ||
        (function.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout contextLayout = layoutAt(image, function, 0);
    if (contextLayout.kind != TALOS_RT_DBREG_HANDLE || contextLayout.size != 32)
      return TALOS_RT_INVALID_BYTECODE;

    auto matches = [](const Layout &layout, uint8_t kind, uint8_t flags,
                      uint32_t width) {
      if (layout.width != width)
        return false;
      if ((flags & ~uint8_t{TALOS_RT_DBREG_SIGNED}) != 0)
        return false;
      switch (kind) {
      case TALOS_RT_DBREG_BITS:
        return layout.kind == TALOS_RT_DBREG_BITS &&
               layout.size == limbCount(width) * sizeof(uint64_t);
      case TALOS_RT_DBREG_LOGIC:
        return layout.kind == TALOS_RT_DBREG_LOGIC &&
               layout.size == limbCount(width) * sizeof(uint64_t) * 2;
      case TALOS_RT_DBREG_AGGREGATE:
        return (layout.kind == TALOS_RT_DBREG_BITS &&
                layout.size == limbCount(width) * sizeof(uint64_t)) ||
               (layout.kind == TALOS_RT_DBREG_LOGIC &&
                layout.size == limbCount(width) * sizeof(uint64_t) * 2);
      case TALOS_RT_DBREG_STRING:
        return layout.kind == TALOS_RT_DBREG_STRING && width == 64 &&
               layout.size == 8 && flags == 0;
      case TALOS_RT_DBREG_REAL32:
        return layout.kind == TALOS_RT_DBREG_REAL32 && width == 32 &&
               layout.size == 4 && flags == 0;
      case TALOS_RT_DBREG_REAL64:
        return layout.kind == TALOS_RT_DBREG_REAL64 && width == 64 &&
               layout.size == 8 && flags == 0;
      default:
        return false;
      }
    };
    auto copyIntoFrame = [&](uint8_t *frame, const Layout &layout,
                             const talos_rt_import_input_v1 &input) {
      if (!matches(layout, input.kind, input.flags, input.bit_width) ||
          input.limb_count != limbCount(input.bit_width) || !input.value ||
          (layout.kind == TALOS_RT_DBREG_LOGIC) != (input.unknown != nullptr))
        return false;
      uint64_t bytes = input.limb_count * sizeof(uint64_t);
      if (input.kind == TALOS_RT_DBREG_REAL32 ||
          input.kind == TALOS_RT_DBREG_REAL64)
        bytes = input.bit_width / 8;
      std::memcpy(frame + layout.offset, input.value,
                  static_cast<size_t>(bytes));
      if (input.unknown)
        std::memcpy(frame + layout.offset + bytes, input.unknown,
                    static_cast<size_t>(bytes));
      return true;
    };
    auto copyFromFrame = [&](const uint8_t *frame, const Layout &layout,
                             talos_rt_import_output_v1 &output) {
      if (!matches(layout, output.kind, output.flags, output.bit_width) ||
          output.limb_count != limbCount(output.bit_width) || !output.value ||
          (layout.kind == TALOS_RT_DBREG_LOGIC) != (output.unknown != nullptr))
        return false;
      uint64_t bytes = output.limb_count * sizeof(uint64_t);
      if (output.kind == TALOS_RT_DBREG_REAL32 ||
          output.kind == TALOS_RT_DBREG_REAL64)
        bytes = output.bit_width / 8;
      std::memcpy(output.value, frame + layout.offset,
                  static_cast<size_t>(bytes));
      if (output.unknown)
        std::memcpy(output.unknown, frame + layout.offset + bytes,
                    static_cast<size_t>(bytes));
      return true;
    };

    for (uint32_t index = 0; index != outputCount; ++index) {
      const talos_rt_import_output_v1 &output = outputs[index];
      Layout layout = layoutAt(image, function, function.argumentCount + index);
      if (!matches(layout, output.kind, output.flags, output.bit_width) ||
          output.limb_count != limbCount(output.bit_width) || !output.value ||
          (layout.kind == TALOS_RT_DBREG_LOGIC) != (output.unknown != nullptr))
        return TALOS_RT_INVALID_BYTECODE;
    }
    if (function.scratchSize > std::numeric_limits<size_t>::max())
      return TALOS_RT_OUT_OF_RESOURCES;

    ScopedReusableByteBuffer storage(context,
                                     static_cast<size_t>(function.scratchSize));
    std::memset(storage.data(), 0, static_cast<size_t>(function.scratchSize));
    Frame frame{function, functionIndex, storage.data(), 1};
    for (uint32_t index = 0; index != inputCount; ++index)
      if (!copyIntoFrame(frame.data, layoutAt(image, function, index + 1),
                         inputs[index]))
        return TALOS_RT_INVALID_BYTECODE;
    ExecutionState state;
    state.frames[frame.id] = &frame;
    StepBudget budget{UINT64_MAX, 0};
    talos_rt_fragment_action_v1 action{};
    talos_rt_status status = executeFunction(image, frame, context, nullptr, 0,
                                             function.firstInstruction, budget,
                                             &action, state, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    // IEEE 1800-2023 9.7: the export killed the process whose DPI call
    // reentered the design (35.5.3); that call reports it.
    if (state.killedCurrent)
      return TALOS_RT_PROCESS_KILLED_CURRENT;
    for (uint32_t index = 0; index != outputCount; ++index)
      if (!copyFromFrame(
              frame.data,
              layoutAt(image, function, function.argumentCount + index),
              outputs[index]))
        return TALOS_RT_INVALID_BYTECODE;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_execute_design_export_task(
    const talos_rt_execution_descriptor_v1 &execution,
    const talos_rt_export_descriptor_v1 &descriptor, talos_rt_context *context,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount,
    const uint8_t *directions, const int64_t *const *aggregatePlans,
    const uint64_t *aggregatePlanWords) noexcept {
  if (!context || inputCount != descriptor.input_count ||
      outputCount != descriptor.output_count ||
      (descriptor.flags & TALOS_RT_EXPORT_TASK) == 0 ||
      descriptor.bytecode_function == TALOS_RT_EXPORT_NO_BYTECODE ||
      (inputCount != 0 &&
       (!inputs || !directions || !aggregatePlans || !aggregatePlanWords)) ||
      (outputCount != 0 && !outputs))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ManagedExecutionScope managedExecution(context);
    if (managedExecution.getStatus() != TALOS_RT_OK)
      return managedExecution.getStatus();
    uint32_t functionIndex = descriptor.bytecode_function;
    talos_rt_design_bytecode_entry_v1 entry{&execution, functionIndex, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image) ||
        functionIndex >= image.functionCount)
      return TALOS_RT_INVALID_BYTECODE;
    Function function = functionAt(image, functionIndex);
    uint32_t copiedOutputs = 0;
    uint64_t physicalArguments = 1;
    for (uint32_t index = 0; index != inputCount; ++index) {
      uint8_t direction = directions[index] & 0x7fu;
      bool elided = (directions[index] & 0x80u) != 0;
      if (direction > 2 || (elided && direction != 1))
        return TALOS_RT_INVALID_ARGUMENT;
      physicalArguments += !elided + (direction != 0);
      copiedOutputs += direction != 0;
    }
    if (function.id != descriptor.code_unit_id ||
        (function.flags & TALOS_RT_DESIGN_FUNCTION_PROCESS) == 0 ||
        function.argumentCount != physicalArguments ||
        function.resultCount != 0 || copiedOutputs != outputCount)
      return TALOS_RT_INVALID_BYTECODE;

    auto matches = [](const Layout &layout, uint8_t kind, uint8_t flags,
                      uint32_t width) {
      if (layout.width != width ||
          (flags & ~uint8_t{TALOS_RT_DBREG_SIGNED}) != 0)
        return false;
      switch (kind) {
      case TALOS_RT_DBREG_BITS:
        return layout.kind == TALOS_RT_DBREG_BITS;
      case TALOS_RT_DBREG_LOGIC:
        return layout.kind == TALOS_RT_DBREG_LOGIC;
      case TALOS_RT_DBREG_AGGREGATE:
        return layout.kind == TALOS_RT_DBREG_BITS ||
               layout.kind == TALOS_RT_DBREG_LOGIC;
      case TALOS_RT_DBREG_STRING:
        return layout.kind == TALOS_RT_DBREG_STRING && width == 64 &&
               flags == 0;
      case TALOS_RT_DBREG_REAL32:
        return layout.kind == TALOS_RT_DBREG_REAL32 && width == 32 &&
               flags == 0;
      case TALOS_RT_DBREG_REAL64:
        return layout.kind == TALOS_RT_DBREG_REAL64 && width == 64 &&
               flags == 0;
      default:
        return false;
      }
    };
    std::vector<CaptureRecord> captures(function.argumentCount);
    std::vector<uint8_t> hasCapture(function.argumentCount, 0);
    const auto [firstCapture, endCapture] =
        processCaptures(image, functionIndex, function);
    for (uint64_t index = firstCapture; index != endCapture; ++index) {
      CaptureRecord capture = captureAt(image, index);
      if (capture.argument >= function.argumentCount ||
          hasCapture[capture.argument])
        return TALOS_RT_INVALID_BYTECODE;
      captures[capture.argument] = capture;
      hasCapture[capture.argument] = 1;
    }
    if (std::find(hasCapture.begin(), hasCapture.end(), uint8_t{0}) !=
        hasCapture.end())
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t canonicalSize =
        (function.flags & TALOS_RT_DESIGN_FUNCTION_FRAME_SIZE_MASK) >> 1;
    if (function.scratchAlignment == 0 ||
        canonicalSize > UINT64_MAX - (function.scratchAlignment - 1))
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t scratchOffset = (canonicalSize + function.scratchAlignment - 1) &
                             ~(function.scratchAlignment - 1);
    if (scratchOffset > UINT64_MAX - function.scratchSize ||
        scratchOffset + function.scratchSize >
            std::numeric_limits<size_t>::max())
      return TALOS_RT_OUT_OF_MEMORY;

    ScheduledDesignTask task;
    // An exported task a nested import call enters is a child of the thread,
    // as a process forked there is (talos_rt_v1_scheduler_add).
    task.parent = talos_rt_dpi_thread_of(context,
                                         context->activeLogicalProcessToken);
    if (task.parent != 0)
      context->logicalProcessParentsWithChildren.insert(task.parent);
    task.programOwner = context->activeProgramOwner;
    task.initializationRandomScope =
        talos_rt_random_initialization_scope_unlocked(context);
    // IEEE 1800-2023 18.14.1, 35.5.1.5: the exported task draws from the
    // generator of the thread it runs on; unlike a forked process, it is no
    // new thread seeded from its parent's generator.
    task.random = *talos_rt_random_active_state_unlocked(context);
    task.function = functionIndex;
    task.scheduleRank = static_cast<uint32_t>(function.initialScheduleRank);
    task.scratchOffset = scratchOffset;
    task.scratchSize = function.scratchSize;
    task.frame = context->designTaskFrames.acquire(
        static_cast<size_t>(scratchOffset + function.scratchSize));

    auto copyInput = [&](uint32_t argument,
                         const talos_rt_import_input_v1 &input) {
      Layout layout = layoutAt(image, function, argument);
      CaptureRecord capture = captures[argument];
      if (!matches(layout, input.kind, input.flags, input.bit_width) ||
          input.limb_count != limbCount(input.bit_width) || !input.value ||
          (layout.kind == TALOS_RT_DBREG_LOGIC) != (input.unknown != nullptr) ||
          capture.valueOffset == UINT64_MAX ||
          capture.valueOffset > scratchOffset ||
          capture.planeSize > scratchOffset - capture.valueOffset)
        return false;
      std::memcpy(task.frame.data() + capture.valueOffset, input.value,
                  static_cast<size_t>(capture.planeSize));
      if (capture.unknownOffset != UINT64_MAX) {
        if (!input.unknown || capture.unknownOffset > scratchOffset ||
            capture.planeSize > scratchOffset - capture.unknownOffset)
          return false;
        std::memcpy(task.frame.data() + capture.unknownOffset, input.unknown,
                    static_cast<size_t>(capture.planeSize));
      }
      return true;
    };
    auto copyHandle = [&](uint32_t argument, uint64_t handle) {
      Layout layout = layoutAt(image, function, argument);
      CaptureRecord capture = captures[argument];
      if (layout.kind != TALOS_RT_DBREG_HANDLE ||
          capture.valueOffset == UINT64_MAX ||
          capture.valueOffset > scratchOffset ||
          sizeof(handle) > scratchOffset - capture.valueOffset)
        return false;
      std::memcpy(task.frame.data() + capture.valueOffset, &handle,
                  sizeof(handle));
      return true;
    };

    std::vector<uint64_t> owners;
    std::vector<uint64_t> retained;
    auto releaseUnscheduled = [&] {
      for (uint64_t handle : retained)
        (void)talos_rt_v1_native_state_release(context, handle, 0);
      for (uint64_t handle : owners)
        (void)talos_rt_v1_native_state_release(context, handle, 1);
    };
    uint32_t argument = 1, output = 0;
    for (uint32_t index = 0; index != inputCount; ++index) {
      uint8_t direction = directions[index] & 0x7fu;
      bool elided = (directions[index] & 0x80u) != 0;
      if (!elided && !copyInput(argument++, inputs[index])) {
        releaseUnscheduled();
        return TALOS_RT_INVALID_BYTECODE;
      }
      if (direction == 0)
        continue;
      talos_rt_import_output_v1 &destination = outputs[output++];
      if (destination.kind != inputs[index].kind ||
          destination.flags != inputs[index].flags ||
          destination.bit_width != inputs[index].bit_width ||
          destination.limb_count != inputs[index].limb_count ||
          !destination.value ||
          (inputs[index].unknown != nullptr) !=
              (destination.unknown != nullptr)) {
        releaseUnscheduled();
        return TALOS_RT_ARGUMENT_MISMATCH;
      }
      uint64_t handle = UINT64_MAX;
      talos_rt_status status;
      if (inputs[index].kind == TALOS_RT_DBREG_AGGREGATE &&
          aggregatePlans[index] && aggregatePlanWords[index] != 0) {
        if (!designBytecodeDpiAggregateStateAlloc) {
          releaseUnscheduled();
          return TALOS_RT_TIER_UNAVAILABLE;
        }
        status = designBytecodeDpiAggregateStateAlloc(
            context, inputs[index].bit_width,
            reinterpret_cast<const uint8_t *>(inputs[index].value),
            reinterpret_cast<const uint8_t *>(inputs[index].unknown),
            aggregatePlans[index], aggregatePlanWords[index], &handle);
      } else if (inputs[index].kind == TALOS_RT_DBREG_STRING) {
        talos_rt_managed_root_slot_v1 root{0, TALOS_RT_MANAGED_ROOT_KIND_STRING,
                                           0};
        status = talos_rt_v1_native_state_alloc_with_typed_roots(
            context, inputs[index].bit_width,
            reinterpret_cast<const uint8_t *>(inputs[index].value), nullptr,
            &root, 1, &handle);
      } else {
        status = talos_rt_v1_native_state_alloc(
            context, inputs[index].bit_width,
            reinterpret_cast<const uint8_t *>(inputs[index].value),
            reinterpret_cast<const uint8_t *>(inputs[index].unknown), &handle);
      }
      if (status != TALOS_RT_OK) {
        releaseUnscheduled();
        return status;
      }
      owners.push_back(handle);
      status = talos_rt_v1_native_state_retain(context, handle);
      if (status == TALOS_RT_OK)
        retained.push_back(handle);
      if (status != TALOS_RT_OK || !copyHandle(argument++, handle)) {
        releaseUnscheduled();
        return status != TALOS_RT_OK ? status : TALOS_RT_INVALID_BYTECODE;
      }
    }

    uint64_t id = 0;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (context->nextDesignTaskID == 0 ||
          context->nextDesignTaskID > uint64_t{INT64_MAX} ||
          context->nextProcessInsertionSequence == 0 ||
          context->nextProcessInsertionSequence == UINT64_MAX) {
        releaseUnscheduled();
        return TALOS_RT_OUT_OF_RESOURCES;
      }
      if (countsSlotRuns(context))
        if (talos_rt_status status = talos_rt_note_spawn_unlocked(
                context, nullptr, task.function, task.slotRuns);
            status != TALOS_RT_OK) {
          releaseUnscheduled();
          return status;
        }
      id = context->nextDesignTaskID++;
      talos_rt_invalidate_design_ready_cohort(context);
      task.id = id;
      task.phase =
          context->activeDesignTaskID != 0 ? context->activeDesignTaskPhase : 0;
      task.homeRegion = talos_rt_is_process_home_region(context->activeHomeRegion)
                            ? context->activeHomeRegion
                            : functionHomeRegion(function);
      task.queuedRegion = task.homeRegion;
      task.controls = context->activeControls;
      task.insertionSequence = context->nextProcessInsertionSequence++;
      task.observedEpoch = context->schedulerEpoch;
      context->scheduledDesignTasks.push_back(std::move(task));
      noteDesignTaskQueuedUnlocked(context);
      context->scheduledDesignTaskIndices[id] =
          context->scheduledDesignTasks.size() - 1;
      context->designPollCandidates.insert(id);
      talos_rt_register_unstarted_actor(
          context, context->scheduledDesignTasks.back().phase, id);
      talos_rt_retain_controls_unlocked(
          context, context->scheduledDesignTasks.back().controls);
      // IEEE 1800-2023 35.5.1.5, 35.8, 24.7: an exported task runs on the
      // calling thread, so it runs as a thread of the caller's program (as
      // talos_rt_v1_scheduler_add enrolls the native tier's task).
      if (uint64_t owner = context->scheduledDesignTasks.back().programOwner)
        talos_rt_program_register_unlocked(context, id, owner);
    }
    // The scheduled task now owns every retained capture reference.
    retained.clear();
    talos_rt_status status = talos_rt_run_dpi_export_task_logical(context, id);
    if (status == TALOS_RT_OK) {
      for (uint32_t index = 0; index != outputCount; ++index) {
        talos_rt_import_output_v1 &destination = outputs[index];
        status = talos_rt_v1_native_state_load_plane(
            context, reinterpret_cast<const uint8_t *>(destination.value), 0,
            owners[index], destination.bit_width, 0, 0,
            reinterpret_cast<uint8_t *>(destination.value));
        if (status == TALOS_RT_OK && destination.unknown)
          status = talos_rt_v1_native_state_load_plane(
              context, reinterpret_cast<const uint8_t *>(destination.unknown),
              0, owners[index], destination.bit_width, 1, 0,
              reinterpret_cast<uint8_t *>(destination.unknown));
        if (status != TALOS_RT_OK)
          break;
      }
    }
    for (uint64_t handle : owners) {
      talos_rt_status released =
          talos_rt_v1_native_state_release(context, handle, 1);
      if (status == TALOS_RT_OK && released != TALOS_RT_OK)
        status = released;
    }
    return status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" double talos_rt_v1_real_math(uint32_t function, double x, double y) {
  return realMath(static_cast<talos_rt_design_float_math_kind>(function), x, y);
}

static talos_rt_status executeDesignBytecode(
    const talos_rt_design_bytecode_entry_v1 &entry, talos_rt_context *context,
    void *frame, uint64_t frameSize, uint64_t scratchOffset,
    uint64_t scratchSize, uint32_t continuation, uint64_t instructionLimit,
    talos_rt_fragment_action_v1 *outAction,
    std::unique_ptr<PendingDesignActivation> *pendingActivation) noexcept {
  if (!outAction || (frameSize != 0 && !frame))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ManagedExecutionScope managedExecution(context);
    if (managedExecution.getStatus() != TALOS_RT_OK)
      return managedExecution.getStatus();
    Image storage;
    const Image *validated = activationImage(entry, context, storage);
    if (!validated)
      return TALOS_RT_INVALID_BYTECODE;
    const Image &image = *validated;
    Function function = functionAt(image, entry.function);
    if (function.scratchSize > scratchSize || scratchOffset > frameSize ||
        scratchSize > frameSize - scratchOffset)
      return TALOS_RT_INVALID_FRAME;
    std::optional<uint64_t> pc = continuationPC(image, function, continuation);
    if (!pc)
      return TALOS_RT_INVALID_CONTINUATION;
    uint8_t *scratch = static_cast<uint8_t *>(frame) + scratchOffset;
    if (!pendingActivation)
      std::memset(scratch, 0, static_cast<size_t>(function.scratchSize));
    Frame top{function, entry.function, scratch, 1};
    ExecutionState state;
    state.frames[top.id] = &top;
    StepBudget budget{context && context->saifReferenceModel &&
                              !instructionLimit
                          ? 1000000
                          : instructionLimit,
                      0};
    *outAction = {
        TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
    talos_rt_status status = executeFunction(
        image, top, context, static_cast<uint8_t *>(frame), scratchOffset, *pc,
        budget, outAction, state, pendingActivation);
    if (status != TALOS_RT_OK || outAction->kind != TALOS_RT_FRAGMENT_TERMINATE)
      return status;
    status = releaseCapturedAutomaticStates(image, entry.function, context,
                                            static_cast<const uint8_t *>(frame),
                                            scratchOffset);
    return status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_execute_design_bytecode(
    const talos_rt_design_bytecode_entry_v1 &entry, talos_rt_context *context,
    void *frame, uint64_t frameSize, uint64_t scratchOffset,
    uint64_t scratchSize, uint32_t continuation, uint64_t instructionLimit,
    talos_rt_fragment_action_v1 *outAction) noexcept {
  return executeDesignBytecode(entry, context, frame, frameSize, scratchOffset,
                               scratchSize, continuation, instructionLimit,
                               outAction, nullptr);
}

namespace {

// The expression can kill any caller in a chain of resume() calls. Save
// the caller before the observer installs the waiter's identity (9.7).
struct ResumptionScope {
  talos_rt_context *context;
  talos_rt_context::ResumingProcess caller;

  explicit ResumptionScope(talos_rt_context *context)
      : context(context), caller{context->activeLogicalProcessToken,
                                 context->activeLogicalProcessParent,
                                 context->resumingProcess} {
    if (caller.logical)
      context->resumingProcess = &caller;
  }
  ~ResumptionScope() { context->resumingProcess = caller.outer; }
};

struct CancelledLogicalDesignActivation {
  uint64_t id;
  uint32_t function;
  uint64_t scratchOffset;
  std::vector<uint8_t> frame;
};

talos_rt_status cancelLogicalProcessTree(talos_rt_context *context,
                                         uint64_t root,
                                         uint64_t preservedActive,
                                         bool &preserved) {
  MailboxCancellation mailboxCancellation{context};
  TALOS_RT_TRY {
    preserved = false;
    std::unordered_set<uint64_t> targets;
    std::vector<talos_rt_process_instance_v1 *> nativeInstances;
    std::vector<CancelledLogicalDesignActivation> designActivations;
    std::vector<std::pair<uint64_t, uint64_t>> killedParents;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      invalidateDesignReadyCohort(context);
      bool foundRoot = false;
      targets =
          talos_rt_collect_process_tree_unlocked(context, root, foundRoot);
      auto contains = [&](uint64_t token) { return targets.count(token) != 0; };
      // A finished root has nothing left to terminate but its descendants.
      if (!foundRoot && !context->finishedProcessParents.count(root))
        return TALOS_RT_INVALID_HANDLE;
      preserved = preservedActive != 0 && contains(preservedActive);
      // The active thread, and a calling thread that an import call running
      // an exported task left on the host stack (35.5.1.5), end themselves once
      // control returns to them: mark them killed but keep their activations.
      std::vector<uint64_t> marked;
      if (preserved)
        marked.push_back(preservedActive);
      for (const auto &host : context->dpiHostActivations)
        if (contains(host.logical) && host.logical != preservedActive)
          marked.push_back(host.logical);
      // The waiter is active during resume(). Its caller must unwind
      // through its own process.control, just like the active process.
      for (auto *caller = context->resumingProcess; caller;
           caller = caller->outer)
        if (contains(caller->logical) && caller->logical != preservedActive)
          marked.push_back(caller->logical);
      auto isMarked = [&](uint64_t token) {
        return std::find(marked.begin(), marked.end(), token) != marked.end();
      };
      size_t markedNative = static_cast<size_t>(
          std::count_if(marked.begin(), marked.end(), [](uint64_t token) {
            return (token & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0;
          }));

      size_t nativeCount = 0;
      size_t designCount = 0;
      size_t nativeTasks = 0;
      size_t designTasks = 0;
      for (const ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token;
        if (!process.instance || !contains(token) || isMarked(token))
          continue;
        nativeCount = checkedSizeSum(nativeCount, process.callers.size() + 1);
        ++nativeTasks;
      }
      for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || !contains(task.id) || isMarked(task.id))
          continue;
        designCount = checkedSizeSum(designCount, task.callers.size() + 1);
        ++designTasks;
      }
      nativeInstances.reserve(nativeCount);
      designActivations.reserve(designCount);
      killedParents.reserve(checkedSizeSum(nativeTasks, designTasks));
      context->terminatedNativeProcesses.reserveRanges(checkedSizeSum(
          context->terminatedNativeProcesses.rangeCount(), nativeTasks));
      context->terminatedDesignTasks.reserveRanges(checkedSizeSum(
          context->terminatedDesignTasks.rangeCount(), designTasks));
      context->terminatedNativeProcesses.reserveRandomStates(checkedSizeSum(
          context->terminatedNativeProcesses.randomStateCount(), nativeTasks));
      context->terminatedDesignTasks.reserveRandomStates(checkedSizeSum(
          context->terminatedDesignTasks.randomStateCount(), designTasks));
      context->killedNativeProcesses.reserveRanges(
          checkedSizeSum(context->killedNativeProcesses.rangeCount(),
                         checkedSizeSum(nativeTasks, markedNative)));
      context->killedDesignTasks.reserveRanges(checkedSizeSum(
          context->killedDesignTasks.rangeCount(),
          checkedSizeSum(designTasks, marked.size() - markedNative)));
      for (uint64_t token : marked) {
        if (token & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG)
          context->killedNativeProcesses.insert(
              token & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG);
        else
          context->killedDesignTasks.insert(token);
      }

      for (ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token;
        if (!process.instance || !contains(token) || isMarked(token))
          continue;
        talos_rt_record_termination_unlocked(
            context, TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token,
            process.random);
        context->killedNativeProcesses.insert(process.token);
        talos_rt_program_complete_unlocked(context, token,
                                           process.programOwner);
        if (context->logicalProcessParentsWithChildren.erase(token))
          killedParents.emplace_back(token, process.parent);
        if (!process.started)
          talos_rt_unregister_unstarted_actor(context, process.phase, token);
        nativeInstances.push_back(process.instance);
        nativeInstances.insert(nativeInstances.end(), process.callers.begin(),
                               process.callers.end());
        process.callers.clear();
        process.callerDepths.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, process.signalSubscriptions, process.token, false);
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, token, 0);
        process.instance = nullptr;
        ++context->schedulerDeadProcessCount;
        context->schedulerCompactionPending = true;
        talos_rt_release_controls_unlocked(context, process.controls);
        process.controls.clear();
        process.signalTriggered = false;
        process.explicitlySuspended = false;
      }
      for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || !contains(task.id) || isMarked(task.id))
          continue;
        talos_rt_record_termination_unlocked(context, task.id, task.random);
        context->killedDesignTasks.insert(task.id);
        talos_rt_program_complete_unlocked(context, task.id, task.programOwner);
        if (context->logicalProcessParentsWithChildren.erase(task.id))
          killedParents.emplace_back(task.id, task.parent);
        if (!task.started)
          talos_rt_unregister_unstarted_actor(context, task.phase, task.id);
        designActivations.push_back({task.id, task.function, task.scratchOffset,
                                     std::move(task.frame)});
        for (DesignActivation &caller : task.callers)
          designActivations.push_back({task.id, caller.function,
                                       caller.scratchOffset,
                                       std::move(caller.frame)});
        task.callers.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, task.signalSubscriptions, task.id, true);
        talos_rt_release_controls_unlocked(context, task.controls);
        task.controls.clear();
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, task.id, 0);
        noteDesignTaskEndUnlocked(context, task);
        task.terminated = true;
        ++context->schedulerDeadDesignTaskCount;
        context->schedulerCompactionPending = true;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
        task.explicitlySuspended = false;
        context->designPollCandidates.erase(task.id);
      }
      for (auto [killed, parent] : killedParents)
        talos_rt_record_terminated_parent_unlocked(context, killed, parent);
      if (++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
    }

    talos_rt_status result = TALOS_RT_OK;
    if (!designActivations.empty()) {
      if (!context->execution)
        result = TALOS_RT_INVALID_LIFECYCLE;
      else {
        talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
        Image image;
        if (!loadValidatedImage(entry, context, image))
          result = TALOS_RT_INVALID_BYTECODE;
        else
          for (const auto &activation : designActivations) {
            talos_rt_status status = releaseCapturedAutomaticStates(
                image, activation.function, context, activation.frame.data(),
                activation.scratchOffset);
            if (result == TALOS_RT_OK && status != TALOS_RT_OK)
              result = status;
          }
      }
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      uint64_t previous = 0;
      for (const auto &activation : designActivations)
        if (activation.id != previous) {
          releaseDesignTaskOwnedStatesUnlocked(context, activation.id);
          previous = activation.id;
        }
      for (auto &activation : designActivations)
        context->designTaskFrames.release(std::move(activation.frame));
    }
    for (talos_rt_process_instance_v1 *instance : nativeInstances) {
      talos_rt_status status = talos_rt_v1_process_instance_destroy(instance);
      if (result == TALOS_RT_OK && status != TALOS_RT_OK)
        result = status;
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

} // namespace

extern "C" talos_rt_status talos_rt_v1_process_control(
    talos_rt_context *context, uint64_t logicalProcess,
    talos_rt_process_control_kind kind,
    talos_rt_process_control_disposition *outDisposition) {
  if (!context || !outDisposition || kind > TALOS_RT_PROCESS_CONTROL_RESUME)
    return TALOS_RT_INVALID_ARGUMENT;
  if (logicalProcess == 0)
    return TALOS_RT_NULL_HANDLE;
  *outDisposition = TALOS_RT_PROCESS_CONTROL_CONTINUE;
  // An evaluation in the Postponed region makes no process, so this one was
  // there before (IEEE 1800-2023 4.4.2.9).
  if (talos_rt_runs_postponed(context))
    return talos_rt_refuse_postponed(context, "controls a process");
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    uint64_t activeProcess = 0;
    // resume() evaluates what a waiting process waits for. A function called
    // there can kill that process (9.7), which has no running activation that
    // would then end it, so it is ended below.
    bool killedWaiter = false;
    bool killedCaller = false;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      invalidateDesignReadyCohort(context);
      bool native = (logicalProcess & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0;
      uint64_t nativeToken =
          logicalProcess & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
      // The compiler keeps every process a handle can name (process::self()
      // callers, IEEE 1800-2023 9.7) and every controller out of the
      // generated plan (two-tier P1e), so control targets runtime processes
      // and their descendants (fork children). Mutating an actor still owned
      // by a live generated plan, including one whose slot is parked while it
      // waits in a called task (13.3), would leave the plan's
      // ready/deadline inventory or slot binding stale: refuse that, also for
      // external callers of this ABI.
      // kill() also ends the target's descendants (9.7), so check the whole
      // tree it would cancel.
      if (context->nativeSchedulePlan) {
        auto planOwned = [](const ScheduledProcess &process) {
          return process.aotActorSlot != UINT32_MAX ||
                 process.suspendedAOTActorSlot != UINT32_MAX;
        };
        if (native)
          if (const ScheduledProcess *target =
                  findScheduledProcess(context, nativeToken);
              target && planOwned(*target))
            return TALOS_RT_TIER_UNAVAILABLE;
        if (kind == TALOS_RT_PROCESS_CONTROL_KILL) {
          bool foundRoot = false;
          std::unordered_set<uint64_t> tree =
              talos_rt_collect_process_tree_unlocked(context, logicalProcess,
                                                     foundRoot);
          for (const ScheduledProcess &process : context->scheduledProcesses)
            if (process.instance && planOwned(process) &&
                tree.count(TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token))
              return TALOS_RT_TIER_UNAVAILABLE;
        }
      }
      bool terminated =
          native ? context->terminatedNativeProcesses.count(nativeToken) != 0
                 : context->terminatedDesignTasks.count(logicalProcess) != 0;
      // IEEE 1800-2023 9.7: kill() of a FINISHED or KILLED process still
      // terminates its live descendants.
      if (terminated &&
          (kind != TALOS_RT_PROCESS_CONTROL_KILL ||
           !context->finishedProcessParents.count(logicalProcess)))
        return TALOS_RT_OK;

      activeProcess = context->activeLogicalProcessToken;
      if (activeProcess == logicalProcess) {
        if (kind == TALOS_RT_PROCESS_CONTROL_SUSPEND)
          *outDisposition = TALOS_RT_PROCESS_CONTROL_SUSPEND_CURRENT;
        if (kind != TALOS_RT_PROCESS_CONTROL_KILL)
          return TALOS_RT_OK;
      }

      if (kind != TALOS_RT_PROCESS_CONTROL_KILL) {
        // IEEE 1800-2023 35.5.1.5, 9.7: a caller parked in an import call
        // keeps its activation on the host stack; its thread runs on in the
        // exported task the call entered, which is suspended or resumed
        // instead (talos_rt_dpi_host_thread). Never let the scheduler select
        // the parked activation.
        if (talos_rt_dpi_host_activation(context, logicalProcess))
          return talos_rt_v1_process_control(
              context, talos_rt_dpi_host_thread(context, logicalProcess), kind,
              outDisposition);
        if (native) {
          ScheduledProcess *found = findScheduledProcess(context, nativeToken);
          if (!found || !found->instance)
            return TALOS_RT_INVALID_HANDLE;
          bool resumed = kind == TALOS_RT_PROCESS_CONTROL_RESUME &&
                         found->explicitlySuspended;
          if (kind == TALOS_RT_PROCESS_CONTROL_SUSPEND &&
              !found->explicitlySuspended)
            talos_rt_note_suspended_process_unlocked(context, *found);
          found->explicitlySuspended = kind == TALOS_RT_PROCESS_CONTROL_SUSPEND;
          if (resumed && found->suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
            ResumptionScope scope(context);
            if (!talos_rt_resensitize_native_computed_wait_unlocked(
                    context, nativeToken))
              return context->schedulerStatus != TALOS_RT_OK
                         ? context->schedulerStatus
                         : TALOS_RT_INVALID_FRAME;
            // The evaluation may have ended it.
            found = findScheduledProcess(context, nativeToken);
            if (!found || !found->instance)
              return TALOS_RT_OK;
            killedWaiter =
                context->killedNativeProcesses.count(nativeToken) != 0;
          } else if (resumed)
            talos_rt_resensitize_process_unlocked(context, *found);
          if (found->phase == 0 &&
              found->suspendKind == TALOS_RT_SUSPEND_DELAY &&
              (found->explicitlySuspended ||
               found->wakeTime > context->schedulerTime))
            context->nativePollCandidates.erase(nativeToken);
          else
            context->nativePollCandidates.insert(nativeToken);
          // As for a design task (invalidateDesignReadyCohort): readiness
          // changed outside the process's own activation.
          if (++context->schedulerSelectionGeneration == 0)
            context->schedulerSelectionGeneration = 1;
        } else {
          if (context->scheduledDesignTaskIndices.size() !=
              context->scheduledDesignTasks.size())
            rebuildDesignSchedulerIndexUnlocked(context);
          auto indexed =
              context->scheduledDesignTaskIndices.find(logicalProcess);
          if (indexed == context->scheduledDesignTaskIndices.end() ||
              indexed->second >= context->scheduledDesignTasks.size())
            return TALOS_RT_INVALID_HANDLE;
          ScheduledDesignTask &task =
              context->scheduledDesignTasks[indexed->second];
          if (task.terminated || task.id != logicalProcess)
            return TALOS_RT_INVALID_HANDLE;
          bool resumed = kind == TALOS_RT_PROCESS_CONTROL_RESUME &&
                         task.explicitlySuspended;
          if (kind == TALOS_RT_PROCESS_CONTROL_SUSPEND &&
              !task.explicitlySuspended)
            talos_rt_note_suspended_design_task_unlocked(context, task);
          task.explicitlySuspended = kind == TALOS_RT_PROCESS_CONTROL_SUSPEND;
          // Only a task that waits for a condition evaluates anything below,
          // and that one does not sleep.
          const bool sleeps = talos_rt_design_task_sleeps(context, task);
          if (resumed && task.suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
            // The evaluation may end the task, and move it by starting others.
            ResumptionScope scope(context);
            if (!talos_rt_resensitize_design_computed_wait_unlocked(
                    context, logicalProcess))
              return context->schedulerStatus != TALOS_RT_OK
                         ? context->schedulerStatus
                         : TALOS_RT_INVALID_FRAME;
            const ScheduledDesignTask *waiter =
                findDesignTask(context, logicalProcess);
            killedWaiter =
                waiter && !waiter->terminated &&
                context->killedDesignTasks.count(logicalProcess) != 0;
          } else if (resumed)
            talos_rt_resensitize_design_task_unlocked(context, task);
          if (!sleeps)
            context->designPollCandidates.insert(logicalProcess);
        }
        if (++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
        if (kind == TALOS_RT_PROCESS_CONTROL_RESUME && activeProcess)
          killedCaller =
              activeProcess & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG
                  ? context->killedNativeProcesses.count(
                        activeProcess & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG)
                  : context->killedDesignTasks.count(activeProcess);
        if (!killedWaiter && !killedCaller)
          return TALOS_RT_OK;
      }
    }
    bool killedActive = false;
    talos_rt_status status = TALOS_RT_OK;
    if (kind == TALOS_RT_PROCESS_CONTROL_KILL || killedWaiter)
      status = cancelLogicalProcessTree(context, logicalProcess, activeProcess,
                                        killedActive);
    if (status == TALOS_RT_OK && (killedActive || killedCaller)) {
      *outDisposition = TALOS_RT_PROCESS_CONTROL_KILL_CURRENT;
      // The running activation terminates without returning.
      if ((activeProcess & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0 &&
          context->activeNativeProcess)
        releasePassedReferences(context, context->activeNativeProcess);
    }
    return status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_disable_children(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  MailboxCancellation mailboxCancellation{context};
  struct CancelledDesignTask {
    uint64_t id;
    uint32_t function;
    uint64_t scratchOffset;
    std::vector<uint8_t> frame;
  };
  TALOS_RT_TRY {
    std::unordered_set<uint64_t> descendants;
    std::vector<talos_rt_process_instance_v1 *> nativeInstances;
    std::vector<CancelledDesignTask> designTasks;
    std::vector<uint64_t> insertedNativeTerminations;
    std::vector<uint64_t> insertedDesignTerminations;
    std::vector<uint64_t> insertedNativeKills;
    std::vector<uint64_t> insertedDesignKills;
    std::vector<std::pair<uint64_t, uint64_t>> killedParents;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      invalidateDesignReadyCohort(context);
      // IEEE 1800-2023 9.6.3, 35.5.1.5: in an exported task, the calling
      // process is the thread the task runs on. Its exported tasks'
      // activations are that thread too, not its descendants.
      uint64_t root = talos_rt_dpi_thread_of(
          context, context->activeLogicalProcessToken);
      if (root == 0)
        return TALOS_RT_INVALID_LIFECYCLE;
      bool rootLive = false;
      descendants =
          talos_rt_collect_process_tree_unlocked(context, root, rootLive);
      auto contains = [&](uint64_t token) {
        return descendants.count(token) != 0;
      };
      auto sameThread = [&](uint64_t token) {
        return talos_rt_dpi_thread_of(context, token) == root;
      };
      // A calling thread that an import call running an exported task left
      // on the host stack (IEEE 1800-2023 35.5.1.5) ends itself once that
      // call reports the kill: mark it killed but keep its activation.
      std::vector<uint64_t> hosts;
      for (const auto &host : context->dpiHostActivations)
        if (contains(host.logical) && !sameThread(host.logical))
          hosts.push_back(host.logical);
      auto kept = [&](uint64_t token) {
        return sameThread(token) ||
               std::find(hosts.begin(), hosts.end(), token) != hosts.end();
      };

      size_t nativeActivationCount = 0;
      size_t designActivationCount = 0;
      size_t nativeTaskCount = 0;
      size_t designTaskCount = 0;
      for (const ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = (UINT64_C(1) << 63) | process.token;
        if (!process.instance || !contains(token) || kept(token))
          continue;
        if (process.callers.size() == std::numeric_limits<size_t>::max())
          talos_rt_out_of_memory();
        size_t count = process.callers.size() + 1;
        if (count > std::numeric_limits<size_t>::max() - nativeActivationCount)
          talos_rt_out_of_memory();
        nativeActivationCount += count;
        ++nativeTaskCount;
      }
      for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || !contains(task.id) || kept(task.id))
          continue;
        if (task.callers.size() == std::numeric_limits<size_t>::max())
          talos_rt_out_of_memory();
        size_t count = task.callers.size() + 1;
        if (count > std::numeric_limits<size_t>::max() - designActivationCount)
          talos_rt_out_of_memory();
        designActivationCount += count;
        ++designTaskCount;
      }
      nativeInstances.reserve(nativeActivationCount);
      designTasks.reserve(designActivationCount);
      insertedNativeTerminations.reserve(nativeTaskCount);
      insertedDesignTerminations.reserve(designTaskCount);
      insertedNativeKills.reserve(checkedSizeSum(nativeTaskCount, hosts.size()));
      insertedDesignKills.reserve(checkedSizeSum(designTaskCount, hosts.size()));
      killedParents.reserve(checkedSizeSum(nativeTaskCount, designTaskCount));
      context->terminatedNativeProcesses.reserveRanges(checkedSizeSum(
          context->terminatedNativeProcesses.rangeCount(), nativeTaskCount));
      context->terminatedDesignTasks.reserveRanges(checkedSizeSum(
          context->terminatedDesignTasks.rangeCount(), designTaskCount));
      context->terminatedNativeProcesses.reserveRandomStates(
          checkedSizeSum(context->terminatedNativeProcesses.randomStateCount(),
                         nativeTaskCount));
      context->terminatedDesignTasks.reserveRandomStates(checkedSizeSum(
          context->terminatedDesignTasks.randomStateCount(), designTaskCount));
      context->killedNativeProcesses.reserveRanges(
          checkedSizeSum(context->killedNativeProcesses.rangeCount(),
                         checkedSizeSum(nativeTaskCount, hosts.size())));
      context->killedDesignTasks.reserveRanges(
          checkedSizeSum(context->killedDesignTasks.rangeCount(),
                         checkedSizeSum(designTaskCount, hosts.size())));
      TALOS_RT_TRY {
        for (uint64_t host : hosts) {
          if (!(host & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG)) {
            if (context->killedDesignTasks.insert(host).second)
              insertedDesignKills.push_back(host);
            continue;
          }
          uint64_t token = host & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
          if (context->killedNativeProcesses.insert(token).second)
            insertedNativeKills.push_back(token);
        }
        for (const ScheduledProcess &process : context->scheduledProcesses) {
          uint64_t token = (UINT64_C(1) << 63) | process.token;
          if (!process.instance || !contains(token) || kept(token))
            continue;
          if (talos_rt_record_termination_unlocked(
                  context, TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token,
                  process.random))
            insertedNativeTerminations.push_back(process.token);
          if (context->killedNativeProcesses.insert(process.token).second)
            insertedNativeKills.push_back(process.token);
        }
        for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
          if (task.terminated || !contains(task.id) || kept(task.id))
            continue;
          if (talos_rt_record_termination_unlocked(context, task.id,
                                                   task.random))
            insertedDesignTerminations.push_back(task.id);
          if (context->killedDesignTasks.insert(task.id).second)
            insertedDesignKills.push_back(task.id);
        }
      }
      TALOS_RT_CATCH_ALL {
        for (uint64_t token : insertedNativeTerminations)
          context->terminatedNativeProcesses.erase(token);
        for (uint64_t token : insertedDesignTerminations)
          context->terminatedDesignTasks.erase(token);
        if (!insertedNativeTerminations.empty() ||
            !insertedDesignTerminations.empty())
          talos_rt_unpark_termination_waiters_unlocked(context);
        for (uint64_t token : insertedNativeKills)
          context->killedNativeProcesses.erase(token);
        for (uint64_t token : insertedDesignKills)
          context->killedDesignTasks.erase(token);
        TALOS_RT_RETHROW;
      }
      for (ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = (UINT64_C(1) << 63) | process.token;
        if (!process.instance || !contains(token) || kept(token))
          continue;
        // IEEE 1800-2023 9.6.3: the disabled subprocesses end as a kill ends
        // them (cancelLogicalProcessTree), program membership (24.3)
        // included. Neither is a flush point of their pending deferred
        // reports (16.4.2).
        talos_rt_program_complete_unlocked(context, token,
                                           process.programOwner);
        if (!process.started)
          talos_rt_unregister_unstarted_actor(context, process.phase, token);
        nativeInstances.push_back(process.instance);
        nativeInstances.insert(nativeInstances.end(), process.callers.begin(),
                               process.callers.end());
        process.callers.clear();
        process.callerDepths.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, process.signalSubscriptions, process.token, false);
        if (context->logicalProcessParentsWithChildren.erase(token))
          killedParents.emplace_back(token, process.parent);
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, token, 0);
        process.instance = nullptr;
        ++context->schedulerDeadProcessCount;
        context->schedulerCompactionPending = true;
        talos_rt_release_controls_unlocked(context, process.controls);
        process.controls.clear();
        process.signalTriggered = false;
      }
      for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || !contains(task.id) || kept(task.id))
          continue;
        talos_rt_program_complete_unlocked(context, task.id, task.programOwner);
        if (!task.started)
          talos_rt_unregister_unstarted_actor(context, task.phase, task.id);
        designTasks.push_back({task.id, task.function, task.scratchOffset,
                               std::move(task.frame)});
        for (DesignActivation &activation : task.callers)
          designTasks.push_back({task.id, activation.function,
                                 activation.scratchOffset,
                                 std::move(activation.frame)});
        task.callers.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, task.signalSubscriptions, task.id, true);
        if (context->logicalProcessParentsWithChildren.erase(task.id))
          killedParents.emplace_back(task.id, task.parent);
        talos_rt_release_controls_unlocked(context, task.controls);
        task.controls.clear();
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, task.id, 0);
        noteDesignTaskEndUnlocked(context, task);
        task.terminated = true;
        ++context->schedulerDeadDesignTaskCount;
        context->schedulerCompactionPending = true;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
      }
      for (auto [killed, parent] : killedParents)
        talos_rt_record_terminated_parent_unlocked(context, killed, parent);
      if (!nativeInstances.empty() || !designTasks.empty())
        if (++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
    }

    talos_rt_status result = TALOS_RT_OK;
    if (!designTasks.empty()) {
      if (!context->execution)
        result = TALOS_RT_INVALID_LIFECYCLE;
      else {
        talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
        Image image;
        if (!loadValidatedImage(entry, context, image))
          result = TALOS_RT_INVALID_BYTECODE;
        else
          for (const CancelledDesignTask &task : designTasks) {
            talos_rt_status status = releaseCapturedAutomaticStates(
                image, task.function, context, task.frame.data(),
                task.scratchOffset);
            if (result == TALOS_RT_OK && status != TALOS_RT_OK)
              result = status;
          }
      }
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      uint64_t last = 0;
      for (const CancelledDesignTask &task : designTasks)
        if (task.id != last) {
          releaseDesignTaskOwnedStatesUnlocked(context, task.id);
          last = task.id;
        }
      for (CancelledDesignTask &task : designTasks)
        context->designTaskFrames.release(std::move(task.frame));
    }
    for (talos_rt_process_instance_v1 *instance : nativeInstances) {
      talos_rt_status status = talos_rt_v1_process_instance_destroy(instance);
      if (result == TALOS_RT_OK && status != TALOS_RT_OK)
        result = status;
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

// With `importCaller` no process runs: `activation` is the outermost disabled
// control of a process whose import call has returned (IEEE 1800-2023 35.9).
static talos_rt_status controlDisable(talos_rt_context *context,
                                      uint64_t targetID, uint64_t activation,
                                      uint32_t flags, uint64_t *outSelected,
                                      bool importCaller = false) {
  if (outSelected)
    *outSelected = 0;
  uint64_t selected = 0;
  if (!context || targetID == 0 ||
      (flags & ~(TALOS_RT_CONTROL_DISABLE_ALL |
                 TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE)) != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  const bool allActivations = (flags & TALOS_RT_CONTROL_DISABLE_ALL) != 0;
  // IEEE 1800-2023 16.4.4: disabling the outermost scope of a procedure
  // flushes the deferred assertion reports of each process it disables there.
  // Disabling a task or an inner scope does not, wherever its activation lies
  // in the control stack.
  const bool outermostScope =
      (flags & TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE) != 0;
  ContextTransaction transaction(context);
  MailboxCancellation mailboxCancellation{context};
  struct CancelledDesignTask {
    uint64_t id;
    uint32_t function;
    uint64_t scratchOffset;
    bool releaseOwnedStates;
    std::vector<uint8_t> frame;
  };
  TALOS_RT_TRY {
    std::vector<uint64_t> targets;
    std::vector<talos_rt_process_instance_v1 *> nativeInstances;
    std::vector<CancelledDesignTask> designTasks;
    // Design tasks whose called frames a disable discards, with the range of
    // automatic ids those frames could own.
    struct DiscardedFrameStates {
      uint64_t task;
      uint32_t first;
      uint32_t end;
    };
    std::vector<DiscardedFrameStates> discardedFrameStates;
    std::vector<uint64_t> insertedNativeTerminations;
    std::vector<uint64_t> insertedDesignTerminations;
    std::vector<uint64_t> insertedNativeKills;
    std::vector<uint64_t> insertedDesignKills;
    std::vector<std::pair<uint64_t, uint64_t>> killedParents;
    bool resumedControl = false;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      invalidateDesignReadyCohort(context);
      uint64_t current = context->activeLogicalProcessToken;
      if ((current == 0) != importCaller)
        return TALOS_RT_INVALID_LIFECYCLE;
      context->controlEscapePending = false;
      if (importCaller) {
        targets.push_back(activation);
      } else if (activation != 0) {
        auto found = context->controlActivations.find(activation);
        if (found == context->controlActivations.end() ||
            found->second.target != targetID ||
            std::find(context->activeControls.begin(),
                      context->activeControls.end(),
                      activation) == context->activeControls.end())
          return TALOS_RT_INVALID_LIFECYCLE;
        targets.push_back(activation);
      } else if (allActivations != 0) {
        // An activation-less disable is a resolved hierarchical target. It
        // applies to every live activation of that exact elaborated identity.
        targets.reserve(context->controlActivations.size());
        for (const auto &[token, control] : context->controlActivations)
          if (control.target == targetID && control.memberships != 0)
            targets.push_back(token);
      } else {
        for (auto iterator = context->activeControls.rbegin();
             iterator != context->activeControls.rend(); ++iterator) {
          auto found = context->controlActivations.find(*iterator);
          if (found != context->controlActivations.end() &&
              found->second.target == targetID) {
            targets.push_back(*iterator);
            break;
          }
        }
      }
      // A labeled assertion is a stable assertion identity rather than a
      // live procedural control activation. Its report may therefore be
      // pending even when no dynamic activation with this target remains.
      if (!importCaller)
        talos_rt_cancel_deferred_immediate_assertion_unlocked(
            context, targetID, allActivations ? 0 : current);
      // The outermost scope may have ended with its reports still pending: its
      // process waits for its next run or has ended (16.4.4).
      if (outermostScope && !importCaller)
        talos_rt_flush_deferred_immediate_reports_of_scope_unlocked(context,
                                                                    targetID);
      if (targets.empty())
        return TALOS_RT_OK;
      std::unordered_map<uint64_t, ControlActivation> targetControls;
      targetControls.reserve(targets.size());
      for (uint64_t target : targets)
        if (auto found = context->controlActivations.find(target);
            found != context->controlActivations.end())
          targetControls.emplace(target, found->second);
      auto isTargetMember = [&](const std::vector<uint64_t> &controls) {
        return std::any_of(
            controls.begin(), controls.end(), [&](uint64_t control) {
              return targetControls.find(control) != targetControls.end();
            });
      };
      // IEEE 1800-2023 35.9: a caller parked in an import call is disabled by
      // a disable of any control it holds, whoever runs it, the exported task
      // itself included. Its C code returns first; the caller leaves the
      // outermost such control after that (9.6.2).
      for (auto &host : context->dpiHostActivations)
        for (uint64_t control : *host.controls) {
          if (control == host.disabledControl)
            break;
          if (!targetControls.count(control))
            continue;
          host.disabledControl = control;
          if (outermostScope)
            talos_rt_flush_deferred_immediate_reports_unlocked(context,
                                                               host.logical);
          break;
        }
      struct ResumeBoundary {
        size_t control;
        uint32_t continuation;
      };
      // IEEE 1800-2023 9.6.2: the outermost disabled activation decides. A
      // process that inherited it, such as a fork child of a block that it
      // has entered again itself, ends with it and resumes nowhere.
      auto resumeBoundary = [&](uint64_t logicalProcess,
                                const std::vector<uint64_t> &controls)
          -> std::optional<ResumeBoundary> {
        for (size_t index = 0; index != controls.size(); ++index) {
          auto found = targetControls.find(controls[index]);
          if (found == targetControls.end())
            continue;
          if (found->second.owner != logicalProcess)
            return std::nullopt;
          if (found->second.continuation != 0)
            return ResumeBoundary{index, found->second.continuation};
        }
        return std::nullopt;
      };
      struct UnwindBoundary {
        size_t caller;
        size_t control;
      };
      auto targetedControl =
          [&](const std::vector<uint64_t> &controls) -> std::optional<size_t> {
        for (size_t index = 0; index != controls.size(); ++index)
          if (targetControls.count(controls[index]))
            return index;
        return std::nullopt;
      };
      auto nativeUnwind = [&](const ScheduledProcess &process)
          -> std::optional<UnwindBoundary> {
        std::optional<size_t> control = targetedControl(process.controls);
        if (!control || process.callerDepths.size() != process.callers.size())
          return std::nullopt;
        // The task owning the control was called by the last frame that
        // called at that control depth; earlier frames at the same depth
        // entered no control and resume after their own calls (9.6.2).
        for (size_t index = process.callerDepths.size(); index != 0; --index)
          if (process.callerDepths[index - 1].controlDepth == *control)
            return UnwindBoundary{index - 1, *control};
        return std::nullopt;
      };
      auto designUnwind = [&](const ScheduledDesignTask &task)
          -> std::optional<UnwindBoundary> {
        std::optional<size_t> control = targetedControl(task.controls);
        if (!control)
          return std::nullopt;
        for (size_t index = task.callers.size(); index != 0; --index)
          if (task.callers[index - 1].controlDepth == *control)
            return UnwindBoundary{index - 1, *control};
        return std::nullopt;
      };
      auto nativeResumeOwner = [](const ScheduledProcess &process,
                                  size_t control) {
        size_t owner = process.callers.size();
        for (size_t index = 0; index != process.callerDepths.size(); ++index)
          if (control < process.callerDepths[index].controlDepth) {
            owner = index;
            break;
          }
        return owner;
      };
      auto designResumeOwner = [](const ScheduledDesignTask &task,
                                  size_t control) {
        size_t owner = task.callers.size();
        for (size_t index = 0; index != task.callers.size(); ++index)
          if (control < task.callers[index].controlDepth) {
            owner = index;
            break;
          }
        return owner;
      };

      // The disabling process follows its statically lowered exit edge. Drop
      // the targeted activation and every dynamically nested activation from
      // its inherited stack instead of terminating its logical identity.
      size_t trim = context->activeControls.size();
      for (size_t index = 0; index != context->activeControls.size(); ++index)
        if (targetControls.count(context->activeControls[index])) {
          trim = index;
          break;
        }
      if (trim != context->activeControls.size())
        selected = context->activeControls[trim];
      // Ordinary code follows a statically lowered exit edge after disabling
      // its own control. An observer callback has no such edge in the
      // suspended activation, so disabling one of the waiter's active
      // controls cancels that logical process instead. The controls above the
      // waiter's own are those the observer's subroutines entered, which
      // their code leaves by its own exit edges (9.6.2). A sampler that runs
      // with no waiter of its own has no such controls.
      size_t waiterControls =
          context->observerControlBaseDepth == context->observerDepth
              ? std::min(context->observerControlBase,
                         context->activeControls.size())
              : context->activeControls.size();
      bool cancelCurrent = context->observerDepth != 0 && trim < waiterControls;
      struct ActiveControlEscape {
        enum class Kind { Native, Design } kind;
        size_t owner;
        uint32_t continuation;
        // The owner called the disabled task and resumes after that call.
        bool afterCall = false;
      };
      std::optional<ActiveControlEscape> activeEscape;
      std::optional<ResumeBoundary> activeResume =
          cancelCurrent ? std::nullopt
                        : resumeBoundary(current, context->activeControls);
      bool currentNonlocalExit =
          activeResume && activation == 0 && allActivations != 0;
      if (activeResume) {
        const ResumeBoundary &resume = *activeResume;
        if (context->activeDesignTask &&
            context->activeDesignTask->id == current) {
          size_t owner =
              designResumeOwner(*context->activeDesignTask, resume.control);
          if (owner < context->activeDesignTask->callers.size())
            activeEscape = ActiveControlEscape{
                ActiveControlEscape::Kind::Design, owner, resume.continuation};
        } else if (context->activeNativeProcess) {
          auto scheduled = std::find_if(
              context->scheduledProcesses.begin(),
              context->scheduledProcesses.end(),
              [&](const ScheduledProcess &process) {
                return process.instance == context->activeNativeProcess &&
                       ((UINT64_C(1) << 63) | process.token) == current;
              });
          if (scheduled != context->scheduledProcesses.end()) {
            if (scheduled->callerDepths.size() != scheduled->callers.size())
              return TALOS_RT_INVALID_LIFECYCLE;
            size_t owner = nativeResumeOwner(*scheduled, resume.control);
            if (owner < scheduled->callers.size())
              activeEscape =
                  ActiveControlEscape{ActiveControlEscape::Kind::Native, owner,
                                      resume.continuation};
          }
        }
      }
      // A task in this process's own call chain, entered by a suspended
      // caller frame rather than the current one: the frames from its
      // activation up end, and the frame that called it resumes after the
      // task-enabling statement (9.6.2). The current frame follows its
      // escape edge out.
      if (!activeResume && !cancelCurrent &&
          trim != context->activeControls.size()) {
        if (context->activeDesignTask &&
            context->activeDesignTask->id == current) {
          const std::vector<DesignActivation> &callers =
              context->activeDesignTask->callers;
          if (!callers.empty() && trim < callers.back().controlDepth)
            for (size_t index = callers.size(); index != 0; --index)
              if (callers[index - 1].controlDepth == trim) {
                activeEscape = ActiveControlEscape{
                    ActiveControlEscape::Kind::Design, index - 1,
                    callers[index - 1].continuation, true};
                break;
              }
        } else if (context->activeNativeProcess) {
          auto scheduled = std::find_if(
              context->scheduledProcesses.begin(),
              context->scheduledProcesses.end(),
              [&](const ScheduledProcess &process) {
                return process.instance == context->activeNativeProcess &&
                       ((UINT64_C(1) << 63) | process.token) == current;
              });
          if (scheduled != context->scheduledProcesses.end()) {
            if (scheduled->callerDepths.size() != scheduled->callers.size())
              return TALOS_RT_INVALID_LIFECYCLE;
            const auto &depths = scheduled->callerDepths;
            if (!depths.empty() && trim < depths.back().controlDepth)
              for (size_t index = depths.size(); index != 0; --index)
                if (depths[index - 1].controlDepth == trim) {
                  activeEscape = ActiveControlEscape{
                      ActiveControlEscape::Kind::Native, index - 1,
                      scheduled->callers[index - 1]->continuation, true};
                  break;
                }
          }
        }
      }
      size_t nativeActivationCount = 0;
      size_t designActivationCount = 0;
      // IEEE 1800-2023 9.6.2, 9.7: a process the disabled task or block
      // enabled, such as a fork child, ends with it, also when it runs the
      // disable itself. It inherited the target from the process that entered
      // it, so no frame of its own resumes after the target: it is killed and
      // its running frame takes the escape edge out.
      bool killCurrent = false;
      if (!activeResume && !activeEscape && !cancelCurrent &&
          trim != context->activeControls.size()) {
        auto found = targetControls.find(context->activeControls[trim]);
        killCurrent =
            found != targetControls.end() && found->second.owner != current;
      }
      size_t nativeTaskCount = 0;
      size_t designTaskCount = 0;
      if (killCurrent)
        ++((current & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0
               ? nativeTaskCount
               : designTaskCount);
      if (activeEscape) {
        if (activeEscape->kind == ActiveControlEscape::Kind::Native) {
          auto scheduled = std::find_if(context->scheduledProcesses.begin(),
                                        context->scheduledProcesses.end(),
                                        [&](const ScheduledProcess &process) {
                                          return process.instance ==
                                                 context->activeNativeProcess;
                                        });
          if (scheduled == context->scheduledProcesses.end())
            return TALOS_RT_INVALID_LIFECYCLE;
          nativeActivationCount =
              scheduled->callers.size() - activeEscape->owner - 1;
        } else {
          designActivationCount = context->activeDesignTask->callers.size() -
                                  activeEscape->owner - 1;
        }
      }
      for (const ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = (UINT64_C(1) << 63) | process.token;
        if (!process.instance || (token == current && !cancelCurrent) ||
            !isTargetMember(process.controls))
          continue;
        if (process.callerDepths.size() != process.callers.size())
          return TALOS_RT_INVALID_LIFECYCLE;
        if (std::optional<ResumeBoundary> resume =
                resumeBoundary(token, process.controls)) {
          resumedControl = true;
          size_t owner = nativeResumeOwner(process, resume->control);
          size_t count = process.callers.size() - owner;
          if (count >
              std::numeric_limits<size_t>::max() - nativeActivationCount)
            talos_rt_out_of_memory();
          nativeActivationCount += count;
          continue;
        }
        std::optional<UnwindBoundary> unwind = nativeUnwind(process);
        if (!unwind &&
            process.callers.size() == std::numeric_limits<size_t>::max())
          talos_rt_out_of_memory();
        size_t count = unwind ? process.callers.size() - unwind->caller
                              : process.callers.size() + 1;
        if (count > std::numeric_limits<size_t>::max() - nativeActivationCount)
          talos_rt_out_of_memory();
        nativeActivationCount += count;
        if (!unwind)
          ++nativeTaskCount;
      }
      for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || (task.id == current && !cancelCurrent) ||
            !isTargetMember(task.controls))
          continue;
        if (std::optional<ResumeBoundary> resume =
                resumeBoundary(task.id, task.controls)) {
          resumedControl = true;
          size_t owner = designResumeOwner(task, resume->control);
          size_t count = task.callers.size() - owner;
          if (count >
              std::numeric_limits<size_t>::max() - designActivationCount)
            talos_rt_out_of_memory();
          designActivationCount += count;
          continue;
        }
        std::optional<UnwindBoundary> unwind = designUnwind(task);
        if (!unwind &&
            task.callers.size() == std::numeric_limits<size_t>::max())
          talos_rt_out_of_memory();
        size_t count = unwind ? task.callers.size() - unwind->caller
                              : task.callers.size() + 1;
        if (count > std::numeric_limits<size_t>::max() - designActivationCount)
          talos_rt_out_of_memory();
        designActivationCount += count;
        if (!unwind)
          ++designTaskCount;
      }
      nativeInstances.reserve(nativeActivationCount);
      designTasks.reserve(designActivationCount);
      insertedNativeTerminations.reserve(nativeTaskCount);
      insertedDesignTerminations.reserve(designTaskCount);
      insertedNativeKills.reserve(nativeTaskCount);
      insertedDesignKills.reserve(designTaskCount);
      killedParents.reserve(checkedSizeSum(nativeTaskCount, designTaskCount));
      context->terminatedNativeProcesses.reserveRanges(checkedSizeSum(
          context->terminatedNativeProcesses.rangeCount(), nativeTaskCount));
      context->terminatedDesignTasks.reserveRanges(checkedSizeSum(
          context->terminatedDesignTasks.rangeCount(), designTaskCount));
      context->terminatedNativeProcesses.reserveRandomStates(
          checkedSizeSum(context->terminatedNativeProcesses.randomStateCount(),
                         nativeTaskCount));
      context->terminatedDesignTasks.reserveRandomStates(checkedSizeSum(
          context->terminatedDesignTasks.randomStateCount(), designTaskCount));
      context->killedNativeProcesses.reserveRanges(checkedSizeSum(
          context->killedNativeProcesses.rangeCount(), nativeTaskCount));
      context->killedDesignTasks.reserveRanges(checkedSizeSum(
          context->killedDesignTasks.rangeCount(), designTaskCount));
      TALOS_RT_TRY {
        if (killCurrent) {
          if ((current & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) != 0) {
            uint64_t token = current & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
            if (context->killedNativeProcesses.insert(token).second)
              insertedNativeKills.push_back(token);
          } else if (context->killedDesignTasks.insert(current).second) {
            insertedDesignKills.push_back(current);
          }
        }
        for (const ScheduledProcess &process : context->scheduledProcesses) {
          uint64_t token = (UINT64_C(1) << 63) | process.token;
          if (!process.instance || (token == current && !cancelCurrent) ||
              !isTargetMember(process.controls) ||
              resumeBoundary(token, process.controls) || nativeUnwind(process))
            continue;
          if (talos_rt_record_termination_unlocked(
                  context, TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token,
                  process.random))
            insertedNativeTerminations.push_back(process.token);
          if (context->killedNativeProcesses.insert(process.token).second)
            insertedNativeKills.push_back(process.token);
        }
        for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
          if (task.terminated || (task.id == current && !cancelCurrent) ||
              !isTargetMember(task.controls) ||
              resumeBoundary(task.id, task.controls) || designUnwind(task))
            continue;
          if (talos_rt_record_termination_unlocked(context, task.id,
                                                   task.random))
            insertedDesignTerminations.push_back(task.id);
          if (context->killedDesignTasks.insert(task.id).second)
            insertedDesignKills.push_back(task.id);
        }
      }
      TALOS_RT_CATCH_ALL {
        for (uint64_t token : insertedNativeTerminations)
          context->terminatedNativeProcesses.erase(token);
        for (uint64_t token : insertedDesignTerminations)
          context->terminatedDesignTasks.erase(token);
        if (!insertedNativeTerminations.empty() ||
            !insertedDesignTerminations.empty())
          talos_rt_unpark_termination_waiters_unlocked(context);
        for (uint64_t token : insertedNativeKills)
          context->killedNativeProcesses.erase(token);
        for (uint64_t token : insertedDesignKills)
          context->killedDesignTasks.erase(token);
        TALOS_RT_RETHROW;
      }

      // Control identities retain the frame depth from before their own scope
      // activation. A fork can inherit a foreign control; disabling it removes
      // that descendant's entire frame stack instead of borrowing the owner's
      // unrelated depth.
      auto unwindControlFrames = [&](uint64_t logicalProcess,
                                     const std::vector<uint64_t> &controls,
                                     size_t index) -> talos_rt_status {
        if (!context->vpiState)
          return TALOS_RT_OK;
        if (index >= controls.size())
          return TALOS_RT_INVALID_LIFECYCLE;
        auto found = targetControls.find(controls[index]);
        if (found == targetControls.end())
          return TALOS_RT_INVALID_LIFECYCLE;
        uint64_t depth = found->second.owner == logicalProcess
                             ? found->second.vpiFrameDepth
                             : 0;
        return talos_rt_vpi_frame_unwind_process(context, logicalProcess,
                                                 depth);
      };
      if (!cancelCurrent && trim != context->activeControls.size()) {
        auto status =
            unwindControlFrames(current, context->activeControls, trim);
        if (status != TALOS_RT_OK)
          return status;
      }

      // IEEE 1800-2023 16.4.2, 16.4.4: only a disable of the outermost scope
      // of a procedure flushes pending deferred reports. A process that a
      // disable of a task or an inner scope ends keeps the reports it queued,
      // which mature without it.
      if (outermostScope && trim != context->activeControls.size())
        talos_rt_flush_deferred_immediate_reports_unlocked(context, current);

      // Only outermost scopes with pending-assertion bookkeeping bind an
      // epoch. Advancing it revokes outstanding pending instances, while a
      // matured attempt no longer consults it (LRM 31824–31835).
      if (outermostScope)
        for (const auto &[activationID, scope] : targetControls) {
          (void)activationID;
          if (!scope.proceduralAssertionEpoch)
            continue;
          talos_rt_stable_handle_v1 decoded{};
          if (!talos_rt_stable_handle_decode(scope.proceduralAssertionEpoch,
                                             &decoded))
            return TALOS_RT_INVALID_HANDLE;
          auto state = context->nativeAutomaticStates.find(decoded.id);
          if (state == context->nativeAutomaticStates.end() ||
              state->second.value.size() < sizeof(uint64_t))
            return TALOS_RT_INVALID_HANDLE;
          uint64_t epoch = 0;
          std::memcpy(&epoch, state->second.value.data(), sizeof(epoch));
          ++epoch;
          std::memcpy(state->second.value.data(), &epoch, sizeof(epoch));
        }
      auto controlWatermark = [&](uint64_t controlToken) -> uint32_t {
        auto found = context->controlActivations.find(controlToken);
        return found == context->controlActivations.end()
                   ? UINT32_MAX
                   : found->second.automaticWatermark;
      };
      if (activeEscape) {
        context->controlEscapePending = true;
        if (activeEscape->kind == ActiveControlEscape::Kind::Native) {
          auto scheduled = std::find_if(context->scheduledProcesses.begin(),
                                        context->scheduledProcesses.end(),
                                        [&](const ScheduledProcess &process) {
                                          return process.instance ==
                                                 context->activeNativeProcess;
                                        });
          if (scheduled == context->scheduledProcesses.end())
            return TALOS_RT_INVALID_LIFECYCLE;
          talos_rt_process_instance_v1 *owner =
              scheduled->callers[activeEscape->owner];
          // A caller of the disabled task keeps its suspended call.
          if (!activeEscape->afterCall) {
            if (owner->native_handle) {
              owner->descriptor->native_destroy(owner);
              if (owner->native_handle)
                return TALOS_RT_INVALID_LIFECYCLE;
            }
            owner->continuation = activeEscape->continuation;
            if (trim < context->activeControls.size())
              releaseNativeProcessStatesBetweenUnlocked(
                  context, owner,
                  controlWatermark(context->activeControls[trim]), UINT32_MAX);
          }
          for (size_t index = scheduled->callers.size();
               index != activeEscape->owner + 1; --index)
            nativeInstances.push_back(scheduled->callers[index - 1]);
          scheduled->callers.resize(activeEscape->owner + 1);
          scheduled->callerDepths.resize(activeEscape->owner + 1);
          if (context->vpiState) {
            auto status = talos_rt_vpi_frame_depth_process(
                context, current,
                &scheduled->callerDepths.back().vpiFrameDepth);
            if (status != TALOS_RT_OK)
              return status;
          }
        } else {
          ScheduledDesignTask &task = *context->activeDesignTask;
          task.callers[activeEscape->owner].continuation =
              activeEscape->continuation;
          // The disabling frame returns through its own abandon path, which
          // releases its automatics; the frames between it and the owner end
          // here.
          uint32_t first = task.callers[activeEscape->owner].automaticWatermark;
          if (!activeEscape->afterCall && trim < context->activeControls.size())
            first = std::min(first,
                             controlWatermark(context->activeControls[trim]));
          discardedFrameStates.push_back(
              {task.id, first, task.callers.back().automaticWatermark});
          for (size_t index = task.callers.size();
               index != activeEscape->owner + 1; --index) {
            DesignActivation &activation = task.callers[index - 1];
            designTasks.push_back({task.id, activation.function,
                                   activation.scratchOffset, false,
                                   std::move(activation.frame)});
          }
          task.callers.resize(activeEscape->owner + 1);
          if (context->vpiState) {
            auto status = talos_rt_vpi_frame_depth_process(
                context, current, &task.callers.back().vpiFrameDepth);
            if (status != TALOS_RT_OK)
              return status;
          }
        }
      }
      if (currentNonlocalExit || killCurrent)
        context->controlEscapePending = true;

      if (!cancelCurrent && trim != context->activeControls.size()) {
        for (size_t index = trim; index != context->activeControls.size();
             ++index)
          talos_rt_release_control_unlocked(context,
                                            context->activeControls[index]);
        context->activeControls.resize(trim);
        if (context->readFrame)
          context->readFrame->unwind(trim);
      }
      for (ScheduledProcess &process : context->scheduledProcesses) {
        uint64_t token = (UINT64_C(1) << 63) | process.token;
        if (!process.instance || (token == current && !cancelCurrent) ||
            !isTargetMember(process.controls))
          continue;
        if (std::optional<ResumeBoundary> resume =
                resumeBoundary(token, process.controls)) {
          auto status =
              unwindControlFrames(token, process.controls, resume->control);
          if (status != TALOS_RT_OK)
            return status;
          if (outermostScope)
            talos_rt_flush_deferred_immediate_reports_unlocked(context, token);
          size_t owner = nativeResumeOwner(process, resume->control);
          talos_rt_process_instance_v1 *selected = process.instance;
          if (owner != process.callers.size()) {
            selected = process.callers[owner];
            nativeInstances.push_back(process.instance);
            for (size_t index = process.callers.size(); index != owner + 1;
                 --index)
              nativeInstances.push_back(process.callers[index - 1]);
            process.instance = selected;
            process.callers.resize(owner);
            process.callerDepths.resize(owner);
          }
          if (selected->native_handle) {
            selected->descriptor->native_destroy(selected);
            if (selected->native_handle)
              return TALOS_RT_INVALID_LIFECYCLE;
          }
          selected->continuation = resume->continuation;
          if (process.aotActorSlot != UINT32_MAX) {
            uint32_t slot = process.aotActorSlot;
            if (!context->nativeSchedulePlan ||
                slot >= context->nativeScheduleActors.size())
              return TALOS_RT_INVALID_LIFECYCLE;
            talos_rt_status status = context->nativeSchedulePlan->bind(
                context->nativeSchedulePlan->mutable_state, context, slot,
                selected);
            if (status != TALOS_RT_OK)
              return status;
            context->nativeScheduleActors[slot] = selected;
            context->nativeScheduleActorTokens[slot] = process.token;
          }
          talos_rt_unregister_signal_wait_unlocked(
              context, process.signalSubscriptions, process.token, false);
          releaseNativeProcessStatesBetweenUnlocked(
              context, selected,
              controlWatermark(process.controls[resume->control]), UINT32_MAX);
          for (size_t index = resume->control; index != process.controls.size();
               ++index)
            talos_rt_release_control_unlocked(context, process.controls[index]);
          process.controls.resize(resume->control);
          process.suspendKind = TALOS_RT_SUSPEND_NONE;
          process.waitOffset = 0;
          process.waitSize = 0;
          process.waitGenerations.clear();
          process.signalLatch.reset();
          process.signalTriggered = false;
          process.urgent = disableResumesUrgently(process.homeRegion);
          process.queuedRegion = process.homeRegion;
          context->nativePollCandidates.insert(process.token);
          // Its readiness and key changed outside its own activation: a cached
          // ready cohort holding it must not survive (IEEE
          // 1800-2023 4.5, 9.6.2).
          if (++context->schedulerSelectionGeneration == 0)
            context->schedulerSelectionGeneration = 1;
          continue;
        }
        std::optional<UnwindBoundary> unwind = nativeUnwind(process);
        if (outermostScope)
          talos_rt_flush_deferred_immediate_reports_unlocked(context, token);
        if (unwind) {
          auto status =
              unwindControlFrames(token, process.controls, unwind->control);
          if (status != TALOS_RT_OK)
            return status;
          talos_rt_process_instance_v1 *caller =
              process.callers[unwind->caller];
          if (process.aotActorSlot != UINT32_MAX) {
            uint32_t slot = process.aotActorSlot;
            if (!context->nativeSchedulePlan ||
                slot >= context->nativeScheduleActors.size())
              return TALOS_RT_INVALID_LIFECYCLE;
            talos_rt_status status = context->nativeSchedulePlan->bind(
                context->nativeSchedulePlan->mutable_state, context, slot,
                caller);
            if (status != TALOS_RT_OK)
              return status;
            context->nativeScheduleActors[slot] = caller;
            context->nativeScheduleActorTokens[slot] = process.token;
          }
          nativeInstances.push_back(process.instance);
          for (size_t index = process.callers.size();
               index != unwind->caller + 1; --index)
            nativeInstances.push_back(process.callers[index - 1]);
          process.instance = caller;
          process.callers.resize(unwind->caller);
          process.callerDepths.resize(unwind->caller);
          talos_rt_unregister_signal_wait_unlocked(
              context, process.signalSubscriptions, process.token, false);
          for (size_t index = unwind->control; index != process.controls.size();
               ++index)
            talos_rt_release_control_unlocked(context, process.controls[index]);
          process.controls.resize(unwind->control);
          process.suspendKind = TALOS_RT_SUSPEND_NONE;
          process.waitOffset = 0;
          process.waitSize = 0;
          process.waitGenerations.clear();
          process.signalLatch.reset();
          process.signalTriggered = false;
          process.urgent = disableResumesUrgently(process.homeRegion);
          process.queuedRegion = process.homeRegion;
          context->nativePollCandidates.insert(process.token);
          // Its readiness and key changed outside its own activation: a cached
          // ready cohort holding it must not survive (IEEE
          // 1800-2023 4.5, 9.6.2).
          if (++context->schedulerSelectionGeneration == 0)
            context->schedulerSelectionGeneration = 1;
          continue;
        }
        // IEEE 1800-2023 9.6.2: the disabled activity ends as a kill ends it,
        // program membership (24.3) included.
        talos_rt_program_complete_unlocked(context, token,
                                           process.programOwner);
        nativeInstances.push_back(process.instance);
        nativeInstances.insert(nativeInstances.end(), process.callers.begin(),
                               process.callers.end());
        process.callers.clear();
        process.callerDepths.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, process.signalSubscriptions, process.token, false);
        if (context->logicalProcessParentsWithChildren.erase(token))
          killedParents.emplace_back(token, process.parent);
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, token, 0);
        process.instance = nullptr;
        ++context->schedulerDeadProcessCount;
        context->schedulerCompactionPending = true;
        if (token == current) {
          talos_rt_release_controls_unlocked(context, context->activeControls);
          context->activeControls.clear();
          // The cancelled waiter has no controls left below the observer's.
          context->observerControlBase = 0;
        } else {
          talos_rt_release_controls_unlocked(context, process.controls);
        }
        process.controls.clear();
        process.signalTriggered = false;
      }
      for (ScheduledDesignTask &task : context->scheduledDesignTasks) {
        if (task.terminated || (task.id == current && !cancelCurrent) ||
            !isTargetMember(task.controls))
          continue;
        if (std::optional<ResumeBoundary> resume =
                resumeBoundary(task.id, task.controls)) {
          auto status =
              unwindControlFrames(task.id, task.controls, resume->control);
          if (status != TALOS_RT_OK)
            return status;
          if (outermostScope)
            talos_rt_flush_deferred_immediate_reports_unlocked(context,
                                                               task.id);
          uint32_t watermark = controlWatermark(task.controls[resume->control]);
          uint32_t first = watermark;
          size_t owner = designResumeOwner(task, resume->control);
          if (owner != task.callers.size()) {
            designTasks.push_back({task.id, task.function, task.scratchOffset,
                                   false, std::move(task.frame)});
            for (size_t index = task.callers.size(); index != owner + 1;
                 --index) {
              DesignActivation &activation = task.callers[index - 1];
              designTasks.push_back({task.id, activation.function,
                                     activation.scratchOffset, false,
                                     std::move(activation.frame)});
            }
            DesignActivation selected = std::move(task.callers[owner]);
            first = std::min(watermark, selected.automaticWatermark);
            task.callers.resize(owner);
            task.function = selected.function;
            task.frame = std::move(selected.frame);
            task.scratchOffset = selected.scratchOffset;
            task.scratchSize = selected.scratchSize;
            task.scheduleRank = selected.scheduleRank;
          }
          if (first != UINT32_MAX)
            discardedFrameStates.push_back({task.id, first, UINT32_MAX});
          task.continuation = resume->continuation;
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
          for (size_t index = resume->control; index != task.controls.size();
               ++index)
            talos_rt_release_control_unlocked(context, task.controls[index]);
          task.controls.resize(resume->control);
          task.suspendKind = TALOS_RT_SUSPEND_NONE;
          task.waitOffset = 0;
          task.waitSize = 0;
          task.waitGenerations.clear();
          task.signalLatch.reset();
          task.signalTriggered = false;
          task.urgent = disableResumesUrgently(task.homeRegion);
          task.queuedRegion = task.homeRegion;
          context->designPollCandidates.insert(task.id);
          continue;
        }
        std::optional<UnwindBoundary> unwind = designUnwind(task);
        if (outermostScope)
          talos_rt_flush_deferred_immediate_reports_unlocked(context, task.id);
        if (unwind) {
          auto status =
              unwindControlFrames(task.id, task.controls, unwind->control);
          if (status != TALOS_RT_OK)
            return status;
          designTasks.push_back({task.id, task.function, task.scratchOffset,
                                 false, std::move(task.frame)});
          for (size_t index = task.callers.size(); index != unwind->caller + 1;
               --index) {
            DesignActivation &activation = task.callers[index - 1];
            designTasks.push_back({task.id, activation.function,
                                   activation.scratchOffset, false,
                                   std::move(activation.frame)});
          }
          DesignActivation caller = std::move(task.callers[unwind->caller]);
          discardedFrameStates.push_back(
              {task.id, caller.automaticWatermark, UINT32_MAX});
          task.callers.resize(unwind->caller);
          task.function = caller.function;
          task.continuation = caller.continuation;
          task.frame = std::move(caller.frame);
          task.scratchOffset = caller.scratchOffset;
          task.scratchSize = caller.scratchSize;
          task.vpiSourceCallID = caller.vpiSourceCallID;
          task.scheduleRank = caller.scheduleRank;
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
          for (size_t index = unwind->control; index != task.controls.size();
               ++index)
            talos_rt_release_control_unlocked(context, task.controls[index]);
          task.controls.resize(unwind->control);
          task.suspendKind = TALOS_RT_SUSPEND_NONE;
          task.waitOffset = 0;
          task.waitSize = 0;
          task.waitGenerations.clear();
          task.signalLatch.reset();
          task.signalTriggered = false;
          task.urgent = disableResumesUrgently(task.homeRegion);
          task.queuedRegion = task.homeRegion;
          context->designPollCandidates.insert(task.id);
          continue;
        }
        talos_rt_program_complete_unlocked(context, task.id, task.programOwner);
        designTasks.push_back({task.id, task.function, task.scratchOffset, true,
                               std::move(task.frame)});
        for (DesignActivation &caller : task.callers)
          designTasks.push_back({task.id, caller.function, caller.scratchOffset,
                                 true, std::move(caller.frame)});
        task.callers.clear();
        talos_rt_unregister_signal_wait_unlocked(
            context, task.signalSubscriptions, task.id, true);
        if (context->logicalProcessParentsWithChildren.erase(task.id))
          killedParents.emplace_back(task.id, task.parent);
        if (task.id == current) {
          talos_rt_release_controls_unlocked(context, context->activeControls);
          context->activeControls.clear();
          // The cancelled waiter has no controls left below the observer's.
          context->observerControlBase = 0;
        } else {
          talos_rt_release_controls_unlocked(context, task.controls);
        }
        task.controls.clear();
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, task.id, 0);
        noteDesignTaskEndUnlocked(context, task);
        task.terminated = true;
        ++context->schedulerDeadDesignTaskCount;
        context->schedulerCompactionPending = true;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
      }
      for (auto [killed, parent] : killedParents)
        talos_rt_record_terminated_parent_unlocked(context, killed, parent);
      if (resumedControl || !nativeInstances.empty() || !designTasks.empty())
        if (++context->schedulerEpoch == 0)
          context->schedulerEpoch = 1;
    }

    talos_rt_status result = TALOS_RT_OK;
    if (!designTasks.empty()) {
      if (!context->execution)
        result = TALOS_RT_INVALID_LIFECYCLE;
      else {
        talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
        Image image;
        if (!loadValidatedImage(entry, context, image))
          result = TALOS_RT_INVALID_BYTECODE;
        else
          for (const CancelledDesignTask &task : designTasks) {
            talos_rt_status status = releaseCapturedAutomaticStates(
                image, task.function, context, task.frame.data(),
                task.scratchOffset);
            if (result == TALOS_RT_OK && status != TALOS_RT_OK)
              result = status;
          }
      }
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      uint64_t last = 0;
      for (const CancelledDesignTask &task : designTasks)
        if (task.releaseOwnedStates && task.id != last) {
          releaseDesignTaskOwnedStatesUnlocked(context, task.id);
          last = task.id;
        }
      for (const DiscardedFrameStates &discarded : discardedFrameStates)
        releaseDesignTaskStatesBetweenUnlocked(context, discarded.task,
                                               discarded.first, discarded.end);
      for (CancelledDesignTask &task : designTasks)
        context->designTaskFrames.release(std::move(task.frame));
    } else if (!discardedFrameStates.empty()) {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      for (const DiscardedFrameStates &discarded : discardedFrameStates)
        releaseDesignTaskStatesBetweenUnlocked(context, discarded.task,
                                               discarded.first, discarded.end);
    }
    for (talos_rt_process_instance_v1 *instance : nativeInstances) {
      talos_rt_status status = talos_rt_v1_process_instance_destroy(instance);
      if (result == TALOS_RT_OK && status != TALOS_RT_OK)
        result = status;
    }
    if (result == TALOS_RT_OK && outSelected)
      *outSelected = selected;
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_control_disable(talos_rt_context *context, uint64_t targetID,
                            uint64_t activation, uint32_t flags) {
  return controlDisable(context, targetID, activation, flags, nullptr);
}

extern "C" talos_rt_status talos_rt_v1_control_disable_selected(
    talos_rt_context *context, uint64_t targetID, uint64_t activation,
    uint32_t flags, uint64_t *outSelected) {
  if (!outSelected)
    return TALOS_RT_INVALID_ARGUMENT;
  return controlDisable(context, targetID, activation, flags, outSelected);
}

talos_rt_status talos_rt_disable_import_caller(talos_rt_context *context,
                                               uint64_t activation) {
  uint64_t target = 0;
  {
    ContextMutexLock lock(context);
    auto found = context->controlActivations.find(activation);
    if (found == context->controlActivations.end())
      return TALOS_RT_INVALID_LIFECYCLE;
    target = found->second.target;
  }
  // The disable itself flushed the caller's reports if it had to (16.4.4).
  return controlDisable(context, target, activation, 0, nullptr,
                        /*importCaller=*/true);
}

struct DesignTaskReadiness {
  bool runnable = false;
  bool signalTriggered = false;
};

// This is the canonical readiness predicate shared by scheduler selection and
// cold VPI inspection. Inspection suppresses diagnostics and error-state
// mutation, but evaluates the same wait sources as execution.
__attribute__((always_inline)) static inline talos_rt_status
inspectDesignTaskReadiness(talos_rt_context *context,
                           const ScheduledDesignTask &task,
                           uint32_t activePhase, uint32_t unstartedActorRegion,
                           bool recordSchedulerEffects,
                           DesignTaskReadiness &result) {
  result = {};
  if (task.phase != activePhase ||
      !schedulerRegionEligible(context, task.queuedRegion))
    return TALOS_RT_OK;

  bool awaited = false;
  bool childrenDone = false;
  bool eventTriggered = false;
  bool eventOrderReady = task.waitOrderReady;
  bool mailboxReady = false;
  bool semaphoreReady = false;
  bool directSignal = task.suspendKind == TALOS_RT_SUSPEND_CHANGE ||
                      task.suspendKind == TALOS_RT_SUSPEND_EDGE;
  result.signalTriggered = task.signalTriggered ||
                           (directSignal && task.signalLatch &&
                            task.signalLatch->triggered);
  auto finish = [&](bool ready) {
    result.runnable = ready && !task.terminated && !task.explicitlySuspended;
    if (result.runnable && task.queuedRegion >= unstartedActorRegion &&
        (result.signalTriggered || task.atActiveHandoff()) && !task.urgent &&
        !task.prioritySignal)
      result.runnable = false;
    return TALOS_RT_OK;
  };
  // Signal and observer waits already record their wake at publication.
  if (directSignal || task.suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
    if (recordSchedulerEffects && context->signalDiagnosticsEnabled &&
        task.started)
      ++context->signalDiagnostics.readinessCalls;
    return finish(!task.started || result.signalTriggered || eventOrderReady);
  }

  if (task.started &&
      (task.suspendKind == TALOS_RT_SUSPEND_EVENT ||
       task.suspendKind == TALOS_RT_SUSPEND_EVENT_ORDER ||
       task.suspendKind == TALOS_RT_SUSPEND_MAILBOX ||
       task.suspendKind == TALOS_RT_SUSPEND_SEMAPHORE ||
       task.suspendKind == TALOS_RT_SUSPEND_AWAIT ||
       task.suspendKind == TALOS_RT_SUSPEND_JOIN) &&
      task.waitSize >= sizeof(talos_rt_wait_record_v1) &&
      task.waitOffset <= task.scratchOffset &&
      task.waitSize <= task.scratchOffset - task.waitOffset) {
    const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
        task.frame.data() + task.waitOffset);
    const auto *entries = reinterpret_cast<const talos_rt_wait_entry_v1 *>(
        reinterpret_cast<const uint8_t *>(wait) + sizeof(*wait));
    if (task.suspendKind == TALOS_RT_SUSPEND_EVENT) {
      if (task.waitGenerations.size() == wait->count)
        for (uint32_t index = 0; index != wait->count; ++index) {
          auto event = context->events.find(entries[index].stable_id);
          uint64_t generation =
              event == context->events.end() ? 0 : event->second.generation;
          eventTriggered |= generation != task.waitGenerations[index];
        }
    } else if (task.suspendKind == TALOS_RT_SUSPEND_EVENT_ORDER) {
      eventOrderReady = task.waitOrderReady;
    } else if (task.suspendKind == TALOS_RT_SUSPEND_MAILBOX) {
      uint64_t generation = talos_rt_mailbox_generation(*context);
      if (wait->count == 1 &&
          talos_rt_mailbox_wait_granted(task.waitGenerations)) {
        mailboxReady = true;
      } else if (wait->count == 1 && !talos_rt_mailbox_wait_unchanged(
                                         generation, task.waitGenerations)) {
        talos_rt_object_v1 *mailbox =
            talos_rt_object_from_managed_word(entries[0].stable_id);
        talos_rt_status status = talos_rt_mailbox_wait_ready(
            context, mailbox, wait->flags, task.waitSequence, mailboxReady);
        if (status != TALOS_RT_OK) {
          if (recordSchedulerEffects)
            context->schedulerStatus = status;
          return status;
        }
        if (recordSchedulerEffects)
          // The scheduler's own record (the inventory is not const).
          talos_rt_mailbox_wait_note(
              *context, mailbox, wait->flags, mailboxReady, generation,
              const_cast<std::vector<uint64_t> &>(task.waitGenerations));
      }
    } else if (task.suspendKind == TALOS_RT_SUSPEND_SEMAPHORE) {
      if (wait->count == 1 && wait->payload <= UINT32_MAX) {
        talos_rt_status status = talos_rt_semaphore_wait_ready(
            context, talos_rt_object_from_managed_word(entries[0].stable_id),
            static_cast<int32_t>(wait->payload), task.waitSequence,
            semaphoreReady);
        if (status != TALOS_RT_OK) {
          if (recordSchedulerEffects)
            context->schedulerStatus = status;
          return status;
        }
      }
    } else if (task.suspendKind == TALOS_RT_SUSPEND_AWAIT) {
      awaited = wait->count == 1 && talos_rt_logical_process_terminated(
                                        context, entries[0].stable_id);
    } else if (wait->count != 0) {
      awaited = wait->flags == 0;
      if (wait->flags == 0)
        for (uint32_t index = 0; index != wait->count; ++index)
          awaited &= talos_rt_logical_process_terminated(
              context, entries[index].stable_id);
      else
        for (uint32_t index = 0; index != wait->count; ++index)
          awaited |= talos_rt_logical_process_terminated(
              context, entries[index].stable_id);
    }
  }

  if (task.started && task.suspendKind == TALOS_RT_SUSPEND_CHILDREN)
    childrenDone = !hasLiveChildUnlocked(context, task.id);

  return finish(!task.started || awaited || eventTriggered || eventOrderReady ||
                mailboxReady || semaphoreReady || result.signalTriggered ||
                childrenDone || task.suspendKind == TALOS_RT_SUSPEND_NONE ||
                (task.suspendKind == TALOS_RT_SUSPEND_DELAY
                     ? task.wakeTime <= context->schedulerTime
                     : (task.suspendKind != TALOS_RT_SUSPEND_EVENT &&
                        task.suspendKind != TALOS_RT_SUSPEND_EVENT_ORDER &&
                        task.suspendKind != TALOS_RT_SUSPEND_MAILBOX &&
                        task.suspendKind != TALOS_RT_SUSPEND_SEMAPHORE &&
                        task.suspendKind != TALOS_RT_SUSPEND_AWAIT &&
                        task.suspendKind != TALOS_RT_SUSPEND_JOIN &&
                        task.suspendKind != TALOS_RT_SUSPEND_FOREVER &&
                        task.suspendKind != TALOS_RT_SUSPEND_CHILDREN &&
                        task.observedEpoch != context->schedulerEpoch)));
}

PostObservedPromotion
talos_rt_promote_post_observed_design_task_unlocked(talos_rt_context *context,
                                                    uint64_t taskID) {
  auto indexed = context->scheduledDesignTaskIndices.find(taskID);
  if (indexed == context->scheduledDesignTaskIndices.end() ||
      indexed->second >= context->scheduledDesignTasks.size())
    return PostObservedPromotion::Stale;
  ScheduledDesignTask &task = context->scheduledDesignTasks[indexed->second];
  if (task.id != taskID || task.terminated || !task.postObserved() ||
      task.queuedRegion != TALOS_RT_REGION_OBSERVED)
    return PostObservedPromotion::Stale;
  uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
  DesignTaskReadiness readiness;
  if (inspectDesignTaskReadiness(
          context, task, activePhase,
          talos_rt_peek_unstarted_actor_region(context, activePhase), false,
          readiness) != TALOS_RT_OK ||
      !readiness.runnable)
    return PostObservedPromotion::Waiting;
  task.queuedRegion = task.homeRegion;
  task.observedResumption = ObservedResumption::Promoted;
  context->designPollCandidates.insert(taskID);
  return PostObservedPromotion::Promoted;
}

bool talos_rt_promote_observed_end_design_tasks_unlocked(
    talos_rt_context *context, uint64_t selected) {
  uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
  bool promoted = false;
  for (uint64_t taskID : context->designPollCandidates) {
    auto indexed = context->scheduledDesignTaskIndices.find(taskID);
    if (taskID == selected ||
        indexed == context->scheduledDesignTaskIndices.end() ||
        indexed->second >= context->scheduledDesignTasks.size())
      continue;
    ScheduledDesignTask &task = context->scheduledDesignTasks[indexed->second];
    if (task.id != taskID || task.terminated ||
        task.observedResumption != ObservedResumption::End ||
        task.queuedRegion != TALOS_RT_REGION_OBSERVED)
      continue;
    DesignTaskReadiness readiness;
    if (inspectDesignTaskReadiness(
            context, task, activePhase,
            talos_rt_peek_unstarted_actor_region(context, activePhase), false,
            readiness) != TALOS_RT_OK ||
        !readiness.runnable)
      continue;
    task.urgent = true;
    promoted = true;
  }
  return promoted;
}

talos_rt_status talos_rt_promote_inactive_design_tasks_unlocked(
    talos_rt_context *context, uint32_t region, bool &promoted) {
  uint32_t phase = context->schedulerRunningFinals ? 1u : 0u;
  uint32_t unstarted = talos_rt_peek_unstarted_actor_region(context, phase);
  talos_rt_status status = TALOS_RT_OK;
  visitInactiveCandidates(
      context, region, context->scheduledDesignTasks,
      context->scheduledDesignTaskIndices, context->designPollCandidates,
      &ScheduledDesignTask::id, [&](ScheduledDesignTask &task) {
        if (task.terminated)
          return false;
        DesignTaskReadiness readiness;
        status = inspectDesignTaskReadiness(context, task, phase, unstarted,
                                             false, readiness);
        if (status != TALOS_RT_OK)
          return true;
        if (readiness.runnable) {
          task.queuedRegion = schedulerCohortRegion(region);
          promoted = true;
        }
        return false;
      });
  return status;
}

bool talos_rt_design_task_pending_before_read_only_unlocked(
    talos_rt_context *context) {
  if (!context || context->designTaskExecuting)
    return false;
  uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
  uint32_t unstartedActorRegion =
      talos_rt_peek_unstarted_actor_region(context, activePhase);
  for (uint64_t candidateID : context->designPollCandidates) {
    if (context->nativeScheduleDesignTaskFilterActive &&
        candidateID != context->nativeScheduleForcedDesignTask)
      continue;
    auto indexed = context->scheduledDesignTaskIndices.find(candidateID);
    if (indexed == context->scheduledDesignTaskIndices.end() ||
        indexed->second >= context->scheduledDesignTasks.size())
      continue;
    const ScheduledDesignTask &task =
        context->scheduledDesignTasks[indexed->second];
    DesignTaskReadiness readiness;
    if (inspectDesignTaskReadiness(context, task, activePhase,
                                   unstartedActorRegion, false,
                                   readiness) != TALOS_RT_OK ||
        !readiness.runnable)
      continue;
    if (task.urgent ||
        designTaskOrderingRegion(task, readiness.signalTriggered) <=
            TALOS_RT_REGION_POSTPONED)
      return true;
  }
  return false;
}

// Makes the evaluations the selected waiter's computed wait owes
// (ComputedWaits.h). `selected` names the task again afterwards. A waiter
// that keeps waiting is no longer ready; one whose evaluation killed it is
// in killedDesignTasks.
[[gnu::noinline]] static talos_rt_status retestSelectedDesignTaskUnlocked(
    talos_rt_context *context,
    std::vector<ScheduledDesignTask>::iterator &selected, bool &waits,
    bool &killed) {
  using talos::runtime::ComputedWaitRetest;
  uint64_t id = selected->id;
  ComputedWaitRetest retest;
  talos_rt_status status =
      talos_rt_retest_design_computed_wait_unlocked(context, id, retest);
  if (status != TALOS_RT_OK)
    return context->schedulerStatus = status;
  // The evaluation may have started or ended tasks.
  invalidateDesignReadyCohort(context);
  // It waits on, or a disable moved or ended it (9.6.2): the scheduler takes
  // it from there.
  waits =
      retest == ComputedWaitRetest::Wait || retest == ComputedWaitRetest::Moved;
  if (waits)
    return TALOS_RT_OK;
  if (context->scheduledDesignTaskIndices.size() !=
      context->scheduledDesignTasks.size())
    rebuildDesignSchedulerIndexUnlocked(context);
  auto indexed = context->scheduledDesignTaskIndices.find(id);
  if (indexed == context->scheduledDesignTaskIndices.end() ||
      indexed->second >= context->scheduledDesignTasks.size() ||
      context->scheduledDesignTasks[indexed->second].id != id ||
      context->scheduledDesignTasks[indexed->second].terminated)
    return TALOS_RT_INVALID_LIFECYCLE;
  selected = context->scheduledDesignTasks.begin() + indexed->second;
  killed = retest == ComputedWaitRetest::Killed;
  return TALOS_RT_OK;
}

template <bool EnableReadyCohort>
__attribute__((always_inline)) inline talos_rt_status
runOneDesignTaskImpl(talos_rt_context *context, uint32_t maximumRegion,
                     uint32_t maximumRank, uint64_t maximumInsertionSequence,
                     bool *outProgress, bool stopBeforeExecution) noexcept {
  if (!context || !outProgress)
    return TALOS_RT_INVALID_ARGUMENT;
  *outProgress = false;
  ScheduledDesignTask task;
  // The collector traces the activations that called the running one here.
  struct RunningScope {
    talos_rt_context *context;
    talos_rt_context::RunningDesignTask running;
    RunningScope(talos_rt_context *context, const ScheduledDesignTask &task)
        : context(context), running{task, context->runningDesignTasks} {
      context->runningDesignTasks = &running;
    }
    ~RunningScope() { context->runningDesignTasks = running.outer; }
  } runningScope(context, task);
  bool taskDequeued = false;
  bool currentFrameReleased = false;
  // Its own event expression killed the selected waiter (9.7).
  bool killedWaiting = false;
  auto abandonTask = [&](talos_rt_status failure) noexcept {
    TALOS_RT_TRY {
      if (taskDequeued && context->execution) {
        talos_rt_design_bytecode_entry_v1 entry{context->execution,
                                                task.function, 0};
        Image image;
        if (loadValidatedImage(entry, context, image)) {
          if (!currentFrameReleased && !task.frame.empty() &&
              task.function < image.functionCount &&
              task.scratchOffset <= task.frame.size())
            (void)releaseCapturedAutomaticStates(image, task.function, context,
                                                 task.frame.data(),
                                                 task.scratchOffset);
          for (DesignActivation &activation : task.callers)
            if (!activation.frame.empty() &&
                activation.function < image.functionCount &&
                activation.scratchOffset <= activation.frame.size())
              (void)releaseCapturedAutomaticStates(
                  image, activation.function, context, activation.frame.data(),
                  activation.scratchOffset);
        }
      }
    }
    TALOS_RT_CATCH_ALL {}
    TALOS_RT_TRY {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      talos_rt_unregister_signal_wait_unlocked(
          context, task.signalSubscriptions, task.id, true);
      if (taskDequeued) {
        noteDesignTaskEndUnlocked(context, task);
        if (context->vpiState)
          (void)talos_rt_vpi_frame_unwind_process(context, task.id, 0);
        task.controls = std::move(context->activeControls);
        talos_rt_release_controls_unlocked(context, task.controls);
        releaseDesignTaskOwnedStatesUnlocked(context, task.id);
      }
      context->activeDesignTaskID = 0;
      context->activeDesignTask = nullptr;
      context->activeRandom = nullptr;
      context->activeDesignTaskPhase = 0;
      context->activeHomeRegion = UINT32_MAX;
      context->activeExecRegion = UINT32_MAX;
      context->activeLogicalProcessToken = 0;
      context->activeProgramOwner = 0;
      context->controlEscapePending = false;
      context->activeLogicalProcessParent = 0;
      context->activeWaitOrderFailed = false;
      context->designTaskExecuting = false;
    }
    TALOS_RT_CATCH_ALL {}
    if (taskDequeued) {
      context->designTaskFrames.release(std::move(task.frame));
      for (DesignActivation &activation : task.callers)
        context->designTaskFrames.release(std::move(activation.frame));
    }
    return failure;
  };
  TALOS_RT_TRY {
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (context->designTaskExecuting)
        return TALOS_RT_OK;
      if (context->scheduledDesignTaskIndices.size() !=
          context->scheduledDesignTasks.size())
        rebuildDesignSchedulerIndexUnlocked(context);
      auto found = context->scheduledDesignTasks.end();
      bool foundUrgent = false;
      uint64_t foundUrgentSequence = UINT64_MAX;
      uint32_t selectedRegion = UINT32_MAX;
      uint32_t selectedRank = UINT32_MAX;
      uint64_t selectedInsertionSequence = UINT64_MAX;
      uint32_t activePhase = context->schedulerRunningFinals ? 1u : 0u;
      // No startup barrier to arbitrate once every actor has started.
      uint32_t unstartedActorRegion =
          talos_rt_unstarted_actors(context, activePhase).empty()
              ? UINT32_MAX
              : talos_rt_unstarted_actor_region(context, activePhase);
      bool selectedFromReadyCohort = false;
      DesignReadyCohortState *readyCohort =
          EnableReadyCohort ? context->designReadyCohort.get() : nullptr;
      bool readyCohortFeatureActive =
          EnableReadyCohort &&
          (readyCohort ||
           context->designPollCandidates.size() > minCachedDesignSignalCohort);
      bool readyCohortSuppressed =
          readyCohortFeatureActive && designReadyCohortSuppressed(context);
      if (readyCohortFeatureActive && readyCohort && !readyCohortSuppressed) {
        size_t candidateIndex = SIZE_MAX;
        DesignReadyCohortEntry cached;
        if (trySelectCachedDesignReadyCohort(context, activePhase,
                                             unstartedActorRegion,
                                             candidateIndex, cached)) {
          found = context->scheduledDesignTasks.begin() + candidateIndex;
          selectedRegion = cached.region;
          selectedRank = cached.rank;
          selectedInsertionSequence = cached.insertionSequence;
          selectedFromReadyCohort = true;
        }
      }
      if (readyCohort && readyCohort->valid && !selectedFromReadyCohort)
        readyCohort->valid = false;

      bool collectReadyCohort =
          readyCohortFeatureActive && !selectedFromReadyCohort &&
          !readyCohortSuppressed &&
          !context->nativeScheduleDesignTaskFilterActive &&
          context->designPollCandidates.size() > minCachedDesignSignalCohort;
      bool readyCohortEligible = collectReadyCohort;
      struct DesignReadyCohortBuild {
        std::vector<DesignReadyCohortEntry> ready;
        std::vector<uint64_t> slow;
        bool canExtend = true;

        void addSlow(const ScheduledDesignTask &task) {
          slow.push_back(task.id);
          // These waits have no scan effects and use the unique ordinary
          // insertion sequence. Their order cannot affect the winner.
          canExtend &= !task.prioritySignal && !task.urgent &&
                       (task.suspendKind == TALOS_RT_SUSPEND_NONE ||
                        task.suspendKind == TALOS_RT_SUSPEND_DELAY ||
                        task.suspendKind == TALOS_RT_SUSPEND_FOREVER);
        }
      };
      std::optional<DesignReadyCohortBuild> readyCohortBuild;
      if (collectReadyCohort) {
        readyCohortBuild.emplace();
        readyCohortBuild->ready.reserve(context->designPollCandidates.size());
      }
      // Keep the runnable candidate that goes first: an urgent one by insertion,
      // otherwise the lowest region, rank and insertion. The first one scanned
      // wins a tie between triggered priority signals.
      auto selectCandidate =
          [&](auto iterator, bool signalTriggered)
              __attribute__((always_inline)) {
        if (iterator->urgent) {
          if (!foundUrgent ||
              iterator->insertionSequence < foundUrgentSequence) {
            found = iterator;
            foundUrgent = true;
            foundUrgentSequence = iterator->insertionSequence;
            selectedRegion = 0;
            selectedRank = 0;
            selectedInsertionSequence = 0;
          }
          return;
        }
        if (foundUrgent)
          return;
        uint32_t orderingRegion =
            designTaskOrderingRegion(*iterator, signalTriggered);
        auto key = iterator->prioritySignal && signalTriggered
                       ? std::tuple{orderingRegion, uint32_t{0}, uint64_t{0}}
                       : std::tuple{orderingRegion,
                                    talos_rt_scheduler_rank(*iterator),
                                    iterator->insertionSequence};
        if (key < std::tuple{selectedRegion, selectedRank,
                             selectedInsertionSequence}) {
          found = iterator;
          selectedRegion = std::get<0>(key);
          selectedRank = std::get<1>(key);
          selectedInsertionSequence = std::get<2>(key);
        }
      };
      bool directExactScan = !selectedFromReadyCohort && !collectReadyCohort;
      auto scanExactDesignCandidates =
          [&](const auto &candidates)
              __attribute__((always_inline)) -> talos_rt_status {
        for (uint64_t candidateID : candidates) {
          auto indexed = context->scheduledDesignTaskIndices.find(candidateID);
          if (indexed == context->scheduledDesignTaskIndices.end() ||
              indexed->second >= context->scheduledDesignTasks.size())
            continue;
          size_t candidateIndex = indexed->second;
          auto iterator =
              context->scheduledDesignTasks.begin() + candidateIndex;
          if (context->signalDiagnosticsEnabled)
            ++context->signalDiagnostics.candidateScans;
          DesignTaskReadiness readiness;
          talos_rt_status readinessStatus = inspectDesignTaskReadiness(
              context, *iterator, context->schedulerRunningFinals ? 1u : 0u,
              unstartedActorRegion, true, readiness);
          if (readinessStatus != TALOS_RT_OK)
            return readinessStatus;
          if (!readiness.runnable)
            continue;
          selectCandidate(iterator, readiness.signalTriggered);
        }
        return TALOS_RT_OK;
      };
      auto scanExact = [&]() __attribute__((always_inline)) {
        // SPAWN priming selects one child while its parent is suspended in
        // the intrinsic. Its ID is already indexed, even in a large cohort.
        if (context->nativeScheduleDesignTaskFilterActive) {
          uint64_t id = context->nativeScheduleForcedDesignTask;
          if (!context->designPollCandidates.count(id))
            return TALOS_RT_OK;
          return scanExactDesignCandidates(std::array<uint64_t, 1>{id});
        }
        return scanExactDesignCandidates(context->designPollCandidates);
      };
      if (directExactScan) {
        talos_rt_status status = scanExact();
        if (status != TALOS_RT_OK)
          return status;
      }
      bool cachedSlowMembershipValid = true;
      auto scanDesignCandidates = [&](const auto &candidates,
                                      auto scanMode) -> talos_rt_status {
        constexpr unsigned mode = decltype(scanMode)::value;
        constexpr bool collect = mode == 1;
        constexpr bool validateCachedSlow = mode == 2;
        for (uint64_t candidateID : candidates) {
          if constexpr (validateCachedSlow) {
            if (context->signalDiagnosticsEnabled)
              ++context->signalDiagnostics.candidateScans;
            if (!context->designPollCandidates.count(candidateID)) {
              cachedSlowMembershipValid = false;
              continue;
            }
          }
          if (context->nativeScheduleDesignTaskFilterActive &&
              candidateID != context->nativeScheduleForcedDesignTask)
            continue;
          auto indexed = context->scheduledDesignTaskIndices.find(candidateID);
          if (indexed == context->scheduledDesignTaskIndices.end() ||
              indexed->second >= context->scheduledDesignTasks.size()) {
            if constexpr (collect)
              readyCohortEligible = false;
            if constexpr (validateCachedSlow)
              cachedSlowMembershipValid = false;
            continue;
          }
          size_t candidateIndex = indexed->second;
          auto iterator =
              context->scheduledDesignTasks.begin() + candidateIndex;
          if (context->signalDiagnosticsEnabled && !validateCachedSlow)
            ++context->signalDiagnostics.candidateScans;
          if (iterator->phase != (context->schedulerRunningFinals ? 1u : 0u)) {
            if constexpr (collect)
              readyCohortBuild->slow.push_back(candidateID);
            continue;
          }
          DesignTaskReadiness readiness;
          talos_rt_status readinessStatus =
              inspectDesignTaskReadiness(context, *iterator, activePhase,
                                         unstartedActorRegion, true, readiness);
          if (readinessStatus != TALOS_RT_OK)
            return readinessStatus;
          if (!readiness.runnable) {
            if constexpr (collect)
              readyCohortBuild->addSlow(*iterator);
            continue;
          }
          if constexpr (collect) {
            DesignReadyCohortEntry cached;
            if (classifyDirectDesignReadyCohortMember(
                    *iterator, activePhase, unstartedActorRegion, cached))
              readyCohortBuild->ready.push_back(cached);
            else
              readyCohortBuild->addSlow(*iterator);
          }
          selectCandidate(iterator, readiness.signalTriggered);
        }
        return TALOS_RT_OK;
      };
      talos_rt_status scanStatus = TALOS_RT_OK;
      if (selectedFromReadyCohort)
        scanStatus = scanDesignCandidates(
            readyCohort->slowCandidates, std::integral_constant<unsigned, 2>{});
      else if (collectReadyCohort)
        scanStatus =
            scanDesignCandidates(context->designPollCandidates,
                                 std::integral_constant<unsigned, 1>{});
      if (scanStatus != TALOS_RT_OK)
        return scanStatus;
      if (selectedFromReadyCohort && !cachedSlowMembershipValid) {
        readyCohort->valid = false;
        selectedFromReadyCohort = false;
        found = context->scheduledDesignTasks.end();
        foundUrgent = false;
        foundUrgentSequence = UINT64_MAX;
        selectedRegion = UINT32_MAX;
        selectedRank = UINT32_MAX;
        selectedInsertionSequence = UINT64_MAX;
        scanStatus = scanExact();
        if (scanStatus != TALOS_RT_OK)
          return scanStatus;
      }
      if (readyCohortEligible) {
        size_t readyCount = readyCohortBuild->ready.size();
        size_t slowCount = readyCohortBuild->slow.size();
        bool completeShape =
            readyCount + slowCount == context->designPollCandidates.size();
        bool profitable = profitableDesignReadyCohort(readyCount, slowCount);
        // Normal cohorts retain the poll order at installation. After
        // rejection the exact scan instead sees every swap-erase. Only
        // index such a wave when its keys are independent of scan order.
        bool liveOrder = readyCohort && readyCohort->requiresLivePollOrder;
        if (completeShape && profitable &&
            (!liveOrder || readyCohortBuild->canExtend)) {
          installDesignReadyCohort(context, std::move(readyCohortBuild->ready),
                                   std::move(readyCohortBuild->slow),
                                   readyCohortBuild->canExtend);
          readyCohort = context->designReadyCohort.get();
        } else if (completeShape) {
          // Any observed ready work proves this is not the zero-ready startup
          // shape. Persist its negative profitability result; a recurring
          // N=17 wave reaches this probe after one task has run and therefore
          // has only 16 remaining ready tasks. Startup/unstarted or zero-ready
          // shapes must still be reconsidered on the next signal generation.
          suppressDesignReadyCohort(context, readyCount != 0);
          readyCohort = context->designReadyCohort.get();
        }
      }
      auto maximumKey =
          std::tuple{maximumRegion, maximumRank, maximumInsertionSequence};
      if (found == context->scheduledDesignTasks.end() ||
          (!foundUrgent &&
           !(std::tuple{selectedRegion, selectedRank,
                        selectedInsertionSequence} < maximumKey)))
        return TALOS_RT_OK;
      if (stopBeforeExecution)
        // LRM 38.34/4.9.4: dynamic task effects are not a scoped native
        // certificate. Export the enclosing eval captures before execution,
        // leaving this exact selected continuation and its frame intact.
        return TALOS_RT_TIER_UNAVAILABLE;
      // A Reactive home follows what the same promotion returns to Active.
      if (found->postObserved() &&
          found->queuedRegion == TALOS_RT_REGION_OBSERVED &&
          found->homeRegion != TALOS_RT_REGION_ACTIVE) {
        talos_rt_promote_post_observed_resumptions_unlocked(context);
        *outProgress = true;
        return TALOS_RT_OK;
      }
      // A filtered selection primes a child inside its parent's cohort.
      if ((isInactiveSchedulerRegion(found->queuedRegion) ||
           context->schedulerCohortEnabled) &&
          !context->nativeScheduleDesignTaskFilterActive &&
          !(found->postObserved() &&
            found->queuedRegion == TALOS_RT_REGION_OBSERVED) &&
          !tryResumeAtInactiveBoundary(context, *found, maximumRegion)) {
        bool retry = false;
        talos_rt_status status =
            admitSchedulerRegionUnlocked(context, found->queuedRegion, retry);
        if (status != TALOS_RT_OK)
          return status;
        if (retry) {
          *outProgress = true;
          return TALOS_RT_OK;
        }
      }
      if (found->suspendKind == TALOS_RT_SUSPEND_MAILBOX)
        talos_rt_mailbox_wait_grant(
            context,
            reinterpret_cast<const talos_rt_wait_record_v1 *>(
                found->frame.data() + found->waitOffset),
            found->id, found->waitSequence);
      if (found->suspendKind == TALOS_RT_SUSPEND_SEMAPHORE) {
        const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
            found->frame.data() + found->waitOffset);
        bool acquired = false;
        talos_rt_status status =
            talos_rt_semaphore_wait_acquire(wait, acquired);
        if (status != TALOS_RT_OK) {
          context->schedulerStatus = status;
          return status;
        }
        if (!acquired)
          return TALOS_RT_OK;
      }
      if (countsSlotRuns(context))
        if (talos_rt_status status =
                talos_rt_count_design_task_run_unlocked(context, *found);
            status != TALOS_RT_OK)
          return status;
      // Before the evaluations that it owes: what they do belongs to its
      // region, after the Observed region of this time step.
      if (!context->schedulerRunningFinals &&
          isReactiveSchedulerRegion(found->queuedRegion))
        setSchedulerDrainingReactive(context, true);
      // IEEE 1800-2023 4.5, 9.4.3: a waiter woken to evaluate the condition of
      // its wait statement, or an event expression that may control a process,
      // evaluates it now, as itself, and runs only if the condition is true or
      // its event control occurred.
      if (context->waitersEvaluateObservers && found->started &&
          found->suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
        bool waits = false;
        talos_rt_status status = retestSelectedDesignTaskUnlocked(
            context, found, waits, killedWaiting);
        if (status != TALOS_RT_OK)
          return status;
        if (waits) {
          *outProgress = true;
          return TALOS_RT_OK;
        }
      }
      size_t selectedIndex =
          static_cast<size_t>(found - context->scheduledDesignTasks.begin());
      if (readyCohort && readyCohort->valid) {
        auto &ready = readyCohort->ready;
        if (!ready.empty() && ready.front().id == found->id) {
          std::pop_heap(ready.begin(), ready.end(), designReadyCohortLater);
          ready.pop_back();
        } else
          readyCohort->valid = false;
      }
      if (found->postObserved() &&
          found->queuedRegion == TALOS_RT_REGION_OBSERVED)
        talos_rt_promote_post_observed_resumptions_unlocked(context);
      // Observed work comes with its clocking block event (IEEE 1800-2023
      // 14.10, 14.13), so a process it wakes runs after that event.
      else if (!foundUrgent &&
               found->queuedRegion == TALOS_RT_REGION_OBSERVED) {
        talos_rt_observed_region_passed_unlocked(context);
        if (found->observedResumption == ObservedResumption::End &&
            talos_rt_promote_observed_end_unlocked(context, found->id) &&
            readyCohort)
          readyCohort->valid = false;
      }
      task = std::move(context->scheduledDesignTasks[selectedIndex]);
      bool resuming = task.started && task.suspendKind != TALOS_RT_SUSPEND_NONE;
      if (!task.started)
        talos_rt_unregister_unstarted_actor(context, task.phase, task.id);
      // The event control has completed (9.4.2). Retain its index for reuse,
      // but do not deliver changes while the process executes its body.
      if (task.signalLatch) {
        task.signalLatch->triggered = false;
        task.signalLatch->affected = false;
        task.signalLatch->armed = !task.signalLatch->disarmWhileRunning;
      }
      task.signalTriggered = false;
      context->designPollCandidates.erase(task.id);
      context->scheduledDesignTaskIndices.erase(task.id);
      size_t lastIndex = context->scheduledDesignTasks.size() - 1;
      if (selectedIndex != lastIndex) {
        context->scheduledDesignTasks[selectedIndex] =
            std::move(context->scheduledDesignTasks[lastIndex]);
        context->scheduledDesignTaskIndices
            [context->scheduledDesignTasks[selectedIndex].id] = selectedIndex;
      }
      context->scheduledDesignTasks.pop_back();
      taskDequeued = true;
      context->designTaskExecuting = true;
      context->activeDesignTaskID = task.id;
      context->activeDesignTask = &task;
      context->activeRandom = &task.random;
      context->activeDesignTaskPhase = task.phase;
      context->activeHomeRegion = task.homeRegion;
      context->activeExecRegion = task.queuedRegion;
      context->activeLogicalProcessToken = task.id;
      context->activeProgramOwner = task.programOwner;
      context->controlEscapePending = false;
      context->activeLogicalProcessParent = task.parent;
      context->activeWaitOrderFailed = resuming && takeWaitFailure(task);
      if (resuming)
        talos_rt_flush_deferred_reports_at_resume(
            context, task.id, task.suspendKind,
            [&]() -> const talos_rt_wait_record_v1 * {
              return task.waitSize >= sizeof(talos_rt_wait_record_v1)
                         ? reinterpret_cast<const talos_rt_wait_record_v1 *>(
                               task.frame.data() + task.waitOffset)
                         : nullptr;
            });
      // Its computed wait has completed (9.4.2): a write its body makes does
      // not test the wait again, which would read automatic storage released
      // after its last use, the wait. Its registration ends at the boundary.
      if (resuming && !killedWaiting &&
          task.suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
        task.suspendKind = TALOS_RT_SUSPEND_NONE;
        task.waitOffset = 0;
        task.waitSize = 0;
      }
      context->activeControls = std::move(task.controls);
    }
    talos_rt_design_bytecode_entry_v1 entry{context->execution, task.function,
                                            0};
    talos_rt_fragment_action_v1 action{};
    std::unique_ptr<PendingDesignActivation> pendingActivation;
    ManagedReadFrame reads(context, nullptr,
                           context->nativeScheduleForcedDesignTask == task.id);
    SAIFExecutionScope activity(context, task.id, &action);
    // A killed waiter ends below without running.
    talos_rt_status status =
        killedWaiting
            ? TALOS_RT_OK
            : executeDesignBytecode(entry, context, task.frame.data(),
                                    task.frame.size(), task.scratchOffset,
                                    task.scratchSize, task.continuation,
                                    context->saifReferenceModel ? 1000000 : 0,
                                    &action, &pendingActivation);
    currentFrameReleased =
        status == TALOS_RT_OK && action.kind == TALOS_RT_FRAGMENT_TERMINATE;
    bool terminationRequested =
        context->schedulerFinishRequested.load(std::memory_order_relaxed) != 0;
    bool killRequested = false;
    uint64_t disabledControl = 0;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      killRequested |= context->killedDesignTasks.count(task.id) != 0;
    }
    if (status != TALOS_RT_OK) [[unlikely]] {
      if (status == TALOS_RT_DPI_DISABLE_UNSUPPORTED) {
        // IEEE 1800-2023 35.9, 9.6.2: the task is requeued where it is, and
        // the disable then moves or ends it as it does any suspended process.
        disabledControl = std::exchange(context->dpiDisabledControl, 0);
        if (disabledControl != 0 && !terminationRequested && !killRequested) {
          action = {};
          action.kind = TALOS_RT_FRAGMENT_CONTINUE;
          action.continuation = task.continuation;
          status = TALOS_RT_OK;
        } else {
          killRequested = true;
        }
      } else if (!terminationRequested) {
        return abandonTask(status);
      }
    }
    if (terminationRequested || killRequested) {
      Image image;
      if (!loadValidatedImage(entry, context, image))
        return abandonTask(TALOS_RT_INVALID_BYTECODE);
      if (!currentFrameReleased) {
        talos_rt_status releaseStatus = releaseCapturedAutomaticStates(
            image, task.function, context, task.frame.data(),
            task.scratchOffset);
        currentFrameReleased = true;
        if (releaseStatus != TALOS_RT_OK)
          return abandonTask(releaseStatus);
      }
      while (!task.callers.empty()) {
        DesignActivation &activation = task.callers.back();
        talos_rt_status releaseStatus = releaseCapturedAutomaticStates(
            image, activation.function, context, activation.frame.data(),
            activation.scratchOffset);
        task.callers.pop_back();
        if (releaseStatus != TALOS_RT_OK)
          return abandonTask(releaseStatus);
      }
      action = {TALOS_RT_FRAGMENT_TERMINATE, TALOS_RT_SUSPEND_NONE, 0, 0, 0, 0};
      status = TALOS_RT_OK;
    }
    std::optional<uint32_t> nextScheduleRank;
    if (action.kind != TALOS_RT_FRAGMENT_TERMINATE) {
      Image storage;
      const Image *image = activationImage(entry, context, storage);
      if (!image)
        return abandonTask(TALOS_RT_INVALID_BYTECODE);
      nextScheduleRank = continuationScheduleRank(
          *image, functionAt(*image, task.function), action.continuation);
      if (!nextScheduleRank)
        return abandonTask(TALOS_RT_INVALID_CONTINUATION);
    }
    talos_rt_status finalizeStatus = TALOS_RT_OK;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      task.controls = std::move(context->activeControls);
      task.started = true;
      task.continuation = action.continuation;
      // A direct task activation is the same logical process. Preserve its
      // stable scheduler rank across the call stack; only a suspension in the
      // root activation advances to a graph continuation rank.
      if (nextScheduleRank && action.kind != TALOS_RT_FRAGMENT_TASK_CALL &&
          task.callers.empty())
        task.scheduleRank = *nextScheduleRank;
      task.observedEpoch = context->schedulerEpoch;
      switch (action.kind) {
      case TALOS_RT_FRAGMENT_CONTINUE:
        if (!task.signalSubscriptions.empty() ||
            task.computedObserverWaitRegistered)
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
        task.suspendKind = TALOS_RT_SUSPEND_NONE;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
        task.urgent = task.startupProcess;
        task.queuedRegion = task.homeRegion;
        break;
      case TALOS_RT_FRAGMENT_SUSPEND: {
        if (action.suspend_kind == TALOS_RT_SUSPEND_OBSERVER) {
          if ((action.flags & ~kResumeActionFlags) != 0 ||
              action.payload % alignof(talos_rt_computed_wait_record_v1) != 0 ||
              action.payload > task.scratchOffset ||
              sizeof(talos_rt_computed_wait_record_v1) >
                  task.scratchOffset - action.payload) {
            finalizeStatus = TALOS_RT_INVALID_FRAME;
            break;
          }
          auto *computed = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
              task.frame.data() + action.payload);
          if (!talos_rt_validate_computed_wait_record(
                  context->execution, computed,
                  task.scratchOffset - action.payload)) {
            finalizeStatus = TALOS_RT_INVALID_FRAME;
            break;
          }
          task.suspendKind = action.suspend_kind;
          task.waitOffset = action.payload;
          task.waitSize = computed->total_size;
          noteDesignWaitUnlocked(context, task, action.suspend_kind, nullptr);
          task.waitGenerations.clear();
          task.signalTriggered = false;
          task.startupProcess = false;
          task.urgent = false;
          if (!talos_rt_next_queued_region(task.homeRegion, action.suspend_kind,
                                           1, action.flags, task.queuedRegion,
                                           task.observedResumption)) {
            finalizeStatus = TALOS_RT_INVALID_BYTECODE;
            break;
          }
          if (task.postObserved())
            context->postObservedResumptions.push_back(task.id);
          if (!task.signalSubscriptions.empty() ||
              task.computedObserverWaitRegistered)
            talos_rt_unregister_signal_wait_unlocked(
                context, task.signalSubscriptions, task.id, true);
          if (!talos_rt_register_computed_signal_wait_unlocked(
                  context, computed, task.id, true, task.signalSubscriptions,
                  task.signalLatch, task.computedExtraReads))
            finalizeStatus = context->schedulerStatus;
          else
            talos::runtime::awaitBlockEventFromBegin(context, task, *computed);
          break;
        }
        if (action.payload > task.scratchOffset ||
            sizeof(talos_rt_wait_record_v1) >
                task.scratchOffset - action.payload) {
          finalizeStatus = TALOS_RT_INVALID_FRAME;
          break;
        }
        const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
            task.frame.data() + action.payload);
        uint64_t entries =
            uint64_t{wait->count} * sizeof(talos_rt_wait_entry_v1);
        bool signalWait = action.suspend_kind == TALOS_RT_SUSPEND_CHANGE ||
                          action.suspend_kind == TALOS_RT_SUSPEND_EDGE;
        if (wait->version != TALOS_RT_VERSION ||
            wait->kind != action.suspend_kind ||
            entries > task.scratchOffset - action.payload -
                          sizeof(talos_rt_wait_record_v1)) {
          finalizeStatus = TALOS_RT_INVALID_FRAME;
          break;
        }
        const auto *waitEntries =
            reinterpret_cast<const talos_rt_wait_entry_v1 *>(wait + 1);
        uint32_t behaviorFlags =
            wait->flags & ~(TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF |
                            TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES |
                            TALOS_RT_WAIT_TAKE_READS | TALOS_RT_WAIT_REAL_BITS |
                            TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL |
                            TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS);
        bool signalFlags = (wait->flags & (TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF |
                                           TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES |
                                           TALOS_RT_WAIT_TAKE_READS |
                                           TALOS_RT_WAIT_REAL_BITS)) != 0;
        bool slotFinal =
            (wait->flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL) != 0;
        bool mailboxWait = action.suspend_kind == TALOS_RT_SUSPEND_MAILBOX;
        bool semaphoreWait = action.suspend_kind == TALOS_RT_SUSPEND_SEMAPHORE;
        bool eventOrderWait =
            action.suspend_kind == TALOS_RT_SUSPEND_EVENT_ORDER;
        bool validFlags =
            mailboxWait ? wait->flags <= TALOS_RT_WAIT_MAILBOX_PEEK
            : action.suspend_kind == TALOS_RT_SUSPEND_JOIN
                ? wait->flags <= 1
                : (wait->flags &
                   ~(TALOS_RT_WAIT_EDGE_IFF |
                     TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF |
                     TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES |
                     TALOS_RT_WAIT_TAKE_READS | TALOS_RT_WAIT_REAL_BITS |
                     TALOS_RT_WAIT_CLOCK_OCCURRENCE |
                     TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL |
                     TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS |
                     TALOS_RT_WAIT_CONDITION)) == 0 &&
                      (!signalFlags ||
                       (signalWait &&
                        (behaviorFlags == 0 ||
                         behaviorFlags == TALOS_RT_WAIT_CONDITION ||
                         action.suspend_kind == TALOS_RT_SUSPEND_EDGE))) &&
                      (behaviorFlags == TALOS_RT_WAIT_FLAGS_NONE ||
                       ((action.suspend_kind == TALOS_RT_SUSPEND_EVENT ||
                         signalWait) &&
                        behaviorFlags == TALOS_RT_WAIT_CONDITION) ||
                       (action.suspend_kind == TALOS_RT_SUSPEND_EDGE &&
                        (behaviorFlags == TALOS_RT_WAIT_EDGE_IFF ||
                         behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE)));
        uint32_t occurrenceConditions =
            behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE
                ? static_cast<uint32_t>(__builtin_popcountll(wait->auxiliary))
                : 0;
        uint32_t occurrencePrimaries = occurrenceConditions < wait->count
                                           ? wait->count - occurrenceConditions
                                           : 0;
        bool validOccurrence =
            behaviorFlags != TALOS_RT_WAIT_CLOCK_OCCURRENCE ||
            (talos_rt_is_clock_occurrence_wait_flags(wait->flags) &&
             wait->payload != 0 && occurrencePrimaries >= 1 &&
             occurrencePrimaries <= 64 &&
             (occurrencePrimaries == 64 ||
              (wait->auxiliary >> occurrencePrimaries) == 0));
        if (!validFlags || !validOccurrence ||
            (slotFinal && behaviorFlags != TALOS_RT_WAIT_CLOCK_OCCURRENCE) ||
            (action.suspend_kind == TALOS_RT_SUSPEND_EDGE &&
             behaviorFlags == TALOS_RT_WAIT_EDGE_IFF && wait->count != 2) ||
            (action.suspend_kind == TALOS_RT_SUSPEND_FOREVER &&
             wait->count != 0) ||
            (eventOrderWait && (wait->count == 0 || wait->payload != 0 ||
                                wait->auxiliary != 0)) ||
            (mailboxWait && wait->count != 1) ||
            (semaphoreWait && (wait->flags != 0 || wait->count != 1 ||
                               wait->payload > UINT32_MAX ||
                               static_cast<int32_t>(wait->payload) < 0))) {
          finalizeStatus = TALOS_RT_INVALID_FRAME;
          break;
        }
        uint64_t waitSize = sizeof(talos_rt_wait_record_v1) + entries;
        // A direct subscription was installed only after checking its
        // entries. Matching all of them in order proves the same handle,
        // width and edge checks again. Conditional and occurrence records
        // have additional payloads that must still be inspected.
        // Events that a loop has reported belong to this new wait alone.
        bool sameDirect = signalWait &&
                          !(wait->flags & TALOS_RT_WAIT_TAKE_READS) &&
                          behaviorFlags != TALOS_RT_WAIT_CLOCK_OCCURRENCE &&
                          hasSameDirectSignalWait(task, wait);
        bool checked = sameDirect && behaviorFlags == TALOS_RT_WAIT_FLAGS_NONE;
        bool hasObserverCondition = false;
        for (uint32_t index = 0; !checked && index != wait->count; ++index) {
          bool validEdge =
              waitEntries[index].edge >= TALOS_RT_WAIT_EDGE_CHANGE &&
              waitEntries[index].edge <= TALOS_RT_WAIT_EDGE_BOTH;
          bool iffCondition =
              behaviorFlags == TALOS_RT_WAIT_EDGE_IFF && index == 1;
          if (behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE)
            iffCondition = index >= occurrencePrimaries;
          bool validClockPrimary =
              validEdge || ((waitEntries[index].edge &
                             ~TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) ==
                                TALOS_RT_WAIT_EDGE_TRANSITION_MASK &&
                            (waitEntries[index].edge &
                             TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) != 0);
          bool validClockCondition =
              waitEntries[index].edge == TALOS_RT_WAIT_EDGE_NONE ||
              (waitEntries[index].edge >= TALOS_RT_WAIT_CONDITION_KNOWN_ONE &&
               waitEntries[index].edge <=
                   TALOS_RT_WAIT_CONDITION_CASE_NE_ONE) ||
              (waitEntries[index].edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
               waitEntries[index].edge <=
                   TALOS_RT_WAIT_CONDITION_OBSERVER_LAST);
          bool observerCondition =
              iffCondition &&
              waitEntries[index].edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
              waitEntries[index].edge <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST;
          if (observerCondition) {
            const talos_rt_observer_descriptor_v1 *descriptor =
                talos::process::findObserverDescriptor(
                    context->execution, waitEntries[index].stable_id);
            uint64_t captureBytes = uint64_t{waitEntries[index].reserved} *
                                    sizeof(talos_rt_computed_capture_v1);
            if (!descriptor || descriptor->result_width != 1 ||
                descriptor->capture_count != waitEntries[index].reserved ||
                captureBytes > task.scratchOffset - action.payload - waitSize) {
              finalizeStatus = TALOS_RT_INVALID_FRAME;
              break;
            }
            waitSize += captureBytes;
            hasObserverCondition = true;
          }
          bool managed =
              signalWait && !iffCondition &&
              waitEntries[index].reserved == TALOS_RT_WAIT_WIDTH_MANAGED;
          talos_rt_stable_handle_v1 decodedSignal;
          bool validSignalHandle =
              !signalWait ||
              (observerCondition || managed
                   ? true
                   : waitEntries[index].stable_id == UINT64_MAX ||
                         talos_rt_stable_handle_decode(
                             waitEntries[index].stable_id, &decodedSignal));
          if (signalWait
                  ? (!validSignalHandle ||
                     (managed &&
                      waitEntries[index].edge != TALOS_RT_WAIT_EDGE_CHANGE) ||
                     (!(behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE
                            ? iffCondition ? validClockCondition
                                           : validClockPrimary
                            : validEdge || iffCondition ||
                                  waitEntries[index].edge ==
                                      TALOS_RT_WAIT_CHANGE_TO_BITS)) ||
                     (behaviorFlags != TALOS_RT_WAIT_CLOCK_OCCURRENCE &&
                      iffCondition &&
                      waitEntries[index].edge != TALOS_RT_WAIT_EDGE_NONE) ||
                     (!managed && !observerCondition &&
                      waitEntries[index].reserved == 0))
                  : (waitEntries[index].edge != TALOS_RT_WAIT_EDGE_NONE ||
                     waitEntries[index].reserved != 0)) {
            finalizeStatus = TALOS_RT_INVALID_FRAME;
            break;
          }
        }
        if (finalizeStatus == TALOS_RT_OK &&
            (((wait->flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS) != 0) !=
             hasObserverCondition))
          finalizeStatus = TALOS_RT_INVALID_FRAME;
        if (finalizeStatus != TALOS_RT_OK)
          break;
        bool sameSignalWait =
            signalWait && (behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE
                               ? talos_rt_same_clock_occurrence_wait_unlocked(
                                     context, wait, task.id, true)
                               : sameDirect);
        if (!signalWait && (!task.signalSubscriptions.empty() ||
                            task.computedObserverWaitRegistered))
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
        task.suspendKind = action.suspend_kind;
        task.waitOffset = action.payload;
        task.waitSize = waitSize;
        noteDesignWaitUnlocked(context, task, action.suspend_kind, wait);
        if (context->wakeupCheck) [[unlikely]]
          talos_rt_note_sleep_unlocked(context, task.id, action.suspend_kind,
                                       wait);
        if (semaphoreWait || mailboxWait) {
          if (context->nextWaitSequence == 0) {
            finalizeStatus = TALOS_RT_OUT_OF_RESOURCES;
            break;
          }
          task.waitSequence = context->nextWaitSequence++;
          if (mailboxWait) {
            finalizeStatus = talos_rt_mailbox_wait_enqueue(
                context,
                {talos_rt_object_from_managed_word(waitEntries[0].stable_id),
                 task.waitSequence, task.id, wait->flags, false});
            if (finalizeStatus != TALOS_RT_OK)
              break;
          }
        } else {
          task.waitSequence = 0;
        }
        task.waitGenerations.clear();
        task.waitOrderIndex = 0;
        task.waitOrderReady = false;
        task.waitOrderFailed = false;
        task.signalTriggered = false;
        task.startupProcess = false;
        task.urgent = false;
        if (!talos_rt_next_queued_region(
                task.homeRegion, action.suspend_kind, wait->payload,
                action.flags, task.queuedRegion, task.observedResumption)) {
          finalizeStatus = TALOS_RT_INVALID_BYTECODE;
          break;
        }
        task.activeHandoff = talos_rt_is_active_handoff(
            task.homeRegion, action.suspend_kind, wait->payload, action.flags);
        if (task.activeHandoff)
          talos_rt_record_active_handoff(context, task.id);
        if (task.postObserved())
          context->postObservedResumptions.push_back(task.id);
        if (action.suspend_kind == TALOS_RT_SUSPEND_EVENT) {
          task.waitGenerations.reserve(wait->count);
          for (uint32_t index = 0; index != wait->count; ++index) {
            auto event = context->events.find(waitEntries[index].stable_id);
            task.waitGenerations.push_back(
                event == context->events.end() ? 0 : event->second.generation);
          }
        }
        if (action.suspend_kind == TALOS_RT_SUSPEND_EVENT_ORDER &&
            !talos_rt_initialize_event_order_wait_unlocked(
                context, wait, task.waitOrderIndex, task.waitOrderReady,
                task.waitOrderFailed)) {
          finalizeStatus = TALOS_RT_INVALID_FRAME;
          break;
        }
        if (action.suspend_kind == TALOS_RT_SUSPEND_DELAY)
          task.wakeTime = wait->payload > UINT64_MAX - context->schedulerTime
                              ? UINT64_MAX
                              : context->schedulerTime + wait->payload;
        if (signalWait && !sameSignalWait &&
            !talos_rt_register_signal_wait_unlocked(
                context, wait, task.signalSubscriptions, task.signalLatch,
                task.id, true))
          finalizeStatus = context->schedulerStatus;
        if (sameSignalWait)
          talos_rt_signal_wait_begins_unlocked(context, wait);
        if (signalWait && task.signalLatch)
          task.signalLatch->armed = true;
        // Without a live child, a wait fork does not suspend the process
        // (see adoptScheduledSuspendUnlocked).
        if (action.suspend_kind == TALOS_RT_SUSPEND_CHILDREN &&
            !hasLiveChildUnlocked(context, task.id)) {
          task.suspendKind = TALOS_RT_SUSPEND_NONE;
          task.waitOffset = 0;
          task.waitSize = 0;
        }
        break;
      }
      case TALOS_RT_FRAGMENT_PROCESS_SUSPEND:
        if (!task.signalSubscriptions.empty() ||
            task.computedObserverWaitRegistered)
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
        task.suspendKind = TALOS_RT_SUSPEND_NONE;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
        task.explicitlySuspended = true;
        task.urgent = false;
        task.queuedRegion = task.homeRegion;
        break;
      case TALOS_RT_FRAGMENT_TASK_CALL: {
        if (!pendingActivation) {
          finalizeStatus = TALOS_RT_INVALID_BYTECODE;
          break;
        }
        uint64_t frameDepth = 0;
        if (context->vpiState) {
          finalizeStatus =
              talos_rt_vpi_frame_depth_process(context, task.id, &frameDepth);
          if (finalizeStatus != TALOS_RT_OK)
            break;
        }
        task.callers.reserve(checkedSizeSum(task.callers.size(), 1));
        if (!task.signalSubscriptions.empty() ||
            task.computedObserverWaitRegistered)
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
        task.callers.push_back(
            {task.function, task.continuation, std::move(task.frame),
             task.scratchOffset, task.scratchSize, task.scheduleRank,
             task.controls.size(), frameDepth, task.vpiSourceCallID,
             context->nextNativeAutomaticID});
        DesignActivation activation = std::move(pendingActivation->activation);
        task.function = activation.function;
        task.continuation = activation.continuation;
        task.frame = std::move(activation.frame);
        task.scratchOffset = activation.scratchOffset;
        task.scratchSize = activation.scratchSize;
        task.vpiSourceCallID = activation.vpiSourceCallID;
        task.suspendKind = TALOS_RT_SUSPEND_NONE;
        task.waitOffset = 0;
        task.waitSize = 0;
        task.waitGenerations.clear();
        task.signalTriggered = false;
        task.urgent = true;
        task.queuedRegion = task.homeRegion;
        pendingActivation->disarm();
        currentFrameReleased = false;
        break;
      }
      case TALOS_RT_FRAGMENT_TERMINATE:
        if (!task.signalSubscriptions.empty() ||
            task.computedObserverWaitRegistered)
          talos_rt_unregister_signal_wait_unlocked(
              context, task.signalSubscriptions, task.id, true);
        if (!task.callers.empty()) {
          if (context->vpiState) {
            finalizeStatus = talos_rt_vpi_frame_unwind_process(
                context, task.id, task.callers.back().vpiFrameDepth);
            if (finalizeStatus != TALOS_RT_OK)
              break;
          }
          DesignActivation caller = std::move(task.callers.back());
          task.callers.pop_back();
          context->designTaskFrames.release(std::move(task.frame));
          task.function = caller.function;
          task.continuation = caller.continuation;
          task.frame = std::move(caller.frame);
          task.scratchOffset = caller.scratchOffset;
          task.scratchSize = caller.scratchSize;
          task.vpiSourceCallID = caller.vpiSourceCallID;
          task.scheduleRank = caller.scheduleRank;
          task.suspendKind = TALOS_RT_SUSPEND_NONE;
          task.waitOffset = 0;
          task.waitSize = 0;
          task.waitGenerations.clear();
          task.signalTriggered = false;
          task.urgent = true;
          task.queuedRegion = task.homeRegion;
          currentFrameReleased = false;
        } else {
          talos_rt_program_complete_unlocked(context, task.id,
                                             task.programOwner);
          talos_rt_retire_process_parent_unlocked(context, task.id,
                                                  task.parent);
          talos_rt_record_termination_unlocked(context, task.id, task.random);
          releaseDesignTaskOwnedStatesUnlocked(context, task.id);
          talos_rt_release_controls_unlocked(context, task.controls);
          task.controls.clear();
          if (context->vpiState)
            (void)talos_rt_vpi_frame_unwind_process(context, task.id, 0);
          noteDesignTaskEndUnlocked(context, task);
          task.terminated = true;
          task.waitOffset = 0;
          task.waitSize = 0;
          task.waitGenerations.clear();
          task.signalTriggered = false;
          task.urgent = false;
          if (++context->schedulerEpoch == 0)
            context->schedulerEpoch = 1;
        }
        break;
      default:
        finalizeStatus = TALOS_RT_INVALID_BYTECODE;
        break;
      }
      if (finalizeStatus == TALOS_RT_OK) {
        if (task.terminated)
          context->designTaskFrames.release(std::move(task.frame));
        else {
          context->scheduledDesignTasks.push_back(std::move(task));
          noteDesignTaskQueuedUnlocked(context);
          uint64_t scheduledID = context->scheduledDesignTasks.back().id;
          TALOS_RT_TRY {
            context->scheduledDesignTaskIndices[scheduledID] =
                context->scheduledDesignTasks.size() - 1;
            talos_rt_index_design_task_unlocked(
                context, context->scheduledDesignTasks.back());
            if (context->wakeupCheck) [[unlikely]]
              talos_rt_check_design_wait_unlocked(
                  context, context->scheduledDesignTasks.back());
          }
          TALOS_RT_CATCH_ALL {
            context->scheduledDesignTaskIndices.erase(scheduledID);
            context->designPollCandidates.erase(scheduledID);
            task = std::move(context->scheduledDesignTasks.back());
            context->scheduledDesignTasks.pop_back();
            TALOS_RT_RETHROW;
          }
        }
        // Keep the dequeued task addressable through finalization and requeue
        // so a computed wait with only event/managed dependencies can attach
        // its owner-local registration bit. On allocation failure,
        // abandonTask still sees the owner and removes that registration.
        context->activeDesignTaskID = 0;
        context->activeDesignTask = nullptr;
        context->activeRandom = nullptr;
        context->activeDesignTaskPhase = 0;
        context->activeHomeRegion = UINT32_MAX;
        context->activeExecRegion = UINT32_MAX;
        context->activeLogicalProcessToken = 0;
        context->activeProgramOwner = 0;
        context->controlEscapePending = false;
        context->activeLogicalProcessParent = 0;
        context->activeWaitOrderFailed = false;
        context->designTaskExecuting = false;
        taskDequeued = false;
      }
    }
    if (finalizeStatus != TALOS_RT_OK)
      return abandonTask(finalizeStatus);
    *outProgress = true;
    if (disabledControl != 0 && !killRequested && !terminationRequested) {
      status = talos_rt_disable_import_caller(context, disabledControl);
      if (status != TALOS_RT_OK)
        return status;
    }
    return talos_rt_end_programs_if_any(context);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    return abandonTask(TALOS_RT_OUT_OF_MEMORY);
  }
  TALOS_RT_CATCH_ALL { return abandonTask(TALOS_RT_INVALID_BYTECODE); }
}

TALOS_RT_FEATURE_TEXT talos_rt_status
runOneDesignTaskCohort(talos_rt_context *context, uint32_t maximumRegion,
                       uint32_t maximumRank, uint64_t maximumInsertionSequence,
                       bool *outProgress, bool stopBeforeExecution) noexcept {
  return runOneDesignTaskImpl<true>(context, maximumRegion, maximumRank,
                                    maximumInsertionSequence, outProgress,
                                    stopBeforeExecution);
}

talos_rt_status talos_rt_run_one_design_task(
    talos_rt_context *context, uint32_t maximumRegion, uint32_t maximumRank,
    uint64_t maximumInsertionSequence, bool *outProgress,
    bool stopBeforeExecution) noexcept {
  bool enableReadyCohort = false;
  if (context && !context->designReadyCohortExactScan &&
      !context->nativeScheduleDesignTaskFilterActive) {
    DesignReadyCohortState *cohort = context->designReadyCohort.get();
    if (!cohort)
      enableReadyCohort =
          context->designPollCandidates.size() > minCachedDesignSignalCohort;
    else
      enableReadyCohort = !designReadyCohortSuppressed(context);
  }
  if (enableReadyCohort)
    return runOneDesignTaskCohort(context, maximumRegion, maximumRank,
                                  maximumInsertionSequence, outProgress,
                                  stopBeforeExecution);
  return runOneDesignTaskImpl<false>(context, maximumRegion, maximumRank,
                                     maximumInsertionSequence, outProgress,
                                     stopBeforeExecution);
}

talos_rt_status talos_rt_prime_design_task(talos_rt_context *context,
                                           uint64_t taskID,
                                           bool restart) noexcept {
  if (!context || taskID == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  struct ActiveStateGuard {
    talos_rt_context *context;
    talos_rt_process_instance_v1 *native = context->activeNativeProcess;
    uint64_t logical = context->activeLogicalProcessToken;
    uint64_t programOwner = context->activeProgramOwner;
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
    bool drainingReactive = context->schedulerDrainingReactive;
    bool runningFinals = context->schedulerRunningFinals;
    std::vector<uint64_t> controls = std::move(context->activeControls);

    talos_rt_context::PrimingDesignTask priming{designTask,
                                                context->primingDesignTask};

    explicit ActiveStateGuard(talos_rt_context *context) : context(context) {
      if (designTask)
        context->primingDesignTask = &priming;
    }

    ~ActiveStateGuard() noexcept {
      context->primingDesignTask = priming.outer;
      context->schedulerDrainingReactive = drainingReactive;
      context->schedulerRunningFinals = runningFinals;
      context->activeControls = std::move(controls);
      context->activeNativeProcess = native;
      context->activeLogicalProcessToken = logical;
      context->activeProgramOwner = programOwner;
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
    // A primed child executes inside its parent's SPAWN intrinsic. Temporarily
    // lend the active-context fields to the child, force scheduler selection
    // to that one task, and restore the parent before returning from the
    // intrinsic. This establishes the wait atomically with the source
    // statement without yielding to unrelated work.
    context->activeNativeProcess = nullptr;
    context->activeLogicalProcessToken = 0;
    context->activeProgramOwner = 0;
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
    talos_rt_set_design_task_filter_unlocked(context, true, taskID);
    if (restart) {
      // It runs as part of the calling statement, also when that is in a
      // program (IEEE 1800-2023 24.3.1) or a final procedure.
      context->schedulerDrainingReactive = false;
      context->schedulerRunningFinals = false;
    }

    for (uint32_t step = 0; step != 1024; ++step) {
      bool progress = false;
      talos_rt_status status = talos_rt_run_one_design_task(
          context, UINT32_MAX, UINT32_MAX, UINT64_MAX, &progress);
      if (status != TALOS_RT_OK || !progress)
        return status != TALOS_RT_OK ? status : TALOS_RT_INVALID_LIFECYCLE;
      // It ended the simulation (IEEE 1800-2023 20.2), and itself.
      if (restart && context->schedulerFinishRequested.load(
                         std::memory_order_relaxed) != 0)
        return TALOS_RT_OK;
      auto indexed = context->scheduledDesignTaskIndices.find(taskID);
      if (indexed == context->scheduledDesignTaskIndices.end() ||
          indexed->second >= context->scheduledDesignTasks.size())
        return TALOS_RT_INVALID_LIFECYCLE;
      const ScheduledDesignTask &task =
          context->scheduledDesignTasks[indexed->second];
      if (task.id != taskID || task.terminated || task.explicitlySuspended)
        return TALOS_RT_INVALID_LIFECYCLE;
      if (task.started && task.suspendKind != TALOS_RT_SUSPEND_NONE)
        return TALOS_RT_OK;
    }
    return TALOS_RT_OUT_OF_RESOURCES;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}
