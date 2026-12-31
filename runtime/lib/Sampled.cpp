//===- Sampled.cpp - Preponed sampled-value history ---------------------===//

#include "ProcessContext.h"
#include "MonitorWaits.h"
#include "RuntimeInternal.h"

#include "talos/Runtime/StableHandle.h"

#include <cstring>
#include <limits>
#include <optional>

namespace {

bool checkedBytes(uint64_t bits, size_t &bytes) {
  if (bits == 0 || bits > UINT64_MAX - 7)
    return false;
  uint64_t count = (bits + 7) / 8;
  if (count > std::numeric_limits<size_t>::max())
    return false;
  bytes = static_cast<size_t>(count);
  return true;
}

const talos_rt_execution_extension_v1 *
executionExtension(const talos_rt_execution_descriptor_v1 &execution) {
  return reinterpret_cast<const talos_rt_execution_extension_v1 *>(
      reinterpret_cast<const uint8_t *>(&execution) + execution.reserved);
}

void copyPackedRange(uint8_t *destination, const uint8_t *source,
                     uint64_t sourceBytes, uint64_t sourceBit,
                     uint64_t bitWidth) {
  size_t bytes = static_cast<size_t>((bitWidth + 7) / 8);
  unsigned shift = static_cast<unsigned>(sourceBit % 8);
  uint64_t sourceByte = sourceBit / 8;
  if (shift == 0) {
    if (bytes == 1)
      destination[0] = source[sourceByte];
    else
      std::memcpy(destination, source + sourceByte, bytes);
  } else {
    for (size_t index = 0; index != bytes; ++index) {
      uint16_t value = source[sourceByte + index];
      if (sourceByte + index + 1 < sourceBytes)
        value |= static_cast<uint16_t>(source[sourceByte + index + 1]) << 8;
      destination[index] = static_cast<uint8_t>(value >> shift);
    }
  }
  if (bitWidth % 8 != 0)
    destination[bytes - 1] &= static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
}

void writePackedRange(uint8_t *destination, uint64_t destinationBytes,
                      uint64_t destinationBit, const uint8_t *source,
                      uint64_t bitWidth) {
  size_t bytes = static_cast<size_t>((bitWidth + 7) / 8);
  unsigned shift = static_cast<unsigned>(destinationBit % 8);
  uint64_t destinationByte = destinationBit / 8;
  if (shift == 0 && bitWidth % 8 == 0) {
    std::memcpy(destination + destinationByte, source, bytes);
    return;
  }
  for (uint64_t bit = 0; bit != bitWidth; ++bit) {
    uint64_t dstBit = destinationBit + bit;
    uint64_t dstByte = dstBit / 8;
    if (dstByte >= destinationBytes)
      break;
    uint8_t dstMask = static_cast<uint8_t>(1u << (dstBit % 8));
    if ((source[bit / 8] >> (bit % 8)) & 1u)
      destination[dstByte] |= dstMask;
    else
      destination[dstByte] &= static_cast<uint8_t>(~dstMask);
  }
}

bool resolveCanonicalRange(const talos_rt_context *context, uint64_t handle,
                           uint64_t width, uint64_t &start) {
  talos_rt_stable_handle_v1 decoded{};
  if (!talos_rt_stable_handle_decode(handle, &decoded) || decoded.offset < 0)
    return false;
  uint64_t offset = static_cast<uint64_t>(decoded.offset);
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_GLOBAL) {
    start = offset;
  } else if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    const NativeStaticState *state = nullptr;
    if (decoded.id < context->nativeScheduleStaticStateIndex.size() &&
        context->nativeScheduleStaticStateIndex[decoded.id].bitWidth != 0)
      state = &context->nativeScheduleStaticStateIndex[decoded.id];
    else if (auto found = context->nativeStaticStates.find(decoded.id);
             found != context->nativeStaticStates.end())
      state = &found->second;
    if (!state || offset > state->bitWidth || width > state->bitWidth - offset)
      return false;
    start = state->bitOffset + offset;
  } else {
    return false;
  }
  uint64_t total = context->execution ? context->execution->state_bit_count : 0;
  return start <= total && width <= total - start;
}

bool resolveSnapshotRange(const talos_rt_context *context,
                          uint64_t canonicalStart, uint64_t width,
                          uint64_t &snapshotStart) {
  const talos_rt_execution_descriptor_v1 *execution = context->execution;
  const talos_rt_execution_extension_v1 *extension =
      execution ? executionExtension(*execution) : nullptr;
  uint64_t low = 0, high = extension ? extension->sampled_range_count : 0;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    if (extension->sampled_ranges[middle].source_bit_offset <= canonicalStart)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == 0)
    return false;
  const talos_rt_sampled_range_v1 &range = extension->sampled_ranges[low - 1];
  uint64_t relative = canonicalStart - range.source_bit_offset;
  if (relative > range.bit_width || width > range.bit_width - relative)
    return false;
  snapshotStart = range.snapshot_byte_offset * 8 + relative;
  return true;
}

} // namespace

static void prepareSampledCapturePlanUnlocked(
    talos_rt_context *context,
    std::vector<talos_rt_context::SampledManagedRoot> managedRoots = {},
    std::vector<talos_rt_context::SampledContainerSlot> containerSlots = {}) {
  const talos_rt_execution_extension_v1 &extension =
      *executionExtension(*context->execution);
  auto plan = std::make_unique<talos_rt_context::SampledCapturePlan>();
  for (uint64_t i = 0; i < extension.sampled_range_count; ++i) {
    auto range = extension.sampled_ranges[i];
    unsigned shift = range.source_bit_offset % 8;
    if (range.bit_width <= 8 - shift) {
      plan->bytes.push_back({range.source_bit_offset / 8,
                             range.snapshot_byte_offset, uint8_t(shift),
                             uint8_t((1u << range.bit_width) - 1)});
      continue;
    }
    // Adjacent whole bytes have the same layout in both planes. A
    // partial range keeps its own mask and public sampled bounds.
    if (!plan->ranges.empty() && shift == 0 && range.bit_width % 8 == 0) {
      auto &prev = plan->ranges.back();
      if (prev.source_bit_offset % 8 == 0 && prev.bit_width % 8 == 0 &&
          prev.source_bit_offset + prev.bit_width ==
              range.source_bit_offset &&
          prev.snapshot_byte_offset + prev.bit_width / 8 ==
              range.snapshot_byte_offset) {
        prev.bit_width += range.bit_width;
        continue;
      }
    }
    plan->ranges.push_back(range);
  }
  const auto &last =
      extension.sampled_ranges[extension.sampled_range_count - 1];
  uint64_t snapshotBytes =
      last.snapshot_byte_offset + (last.bit_width + 7) / 8;
  size_t words = static_cast<size_t>((snapshotBytes + 7) / 8);
  context->preponedValue.resize(words);
  if (!context->twoState())
    context->preponedUnknown.resize(words);
  context->preponedPlanes = {context->preponedValue.data(),
                             context->preponedUnknown.data()};

  plan->managedRoots = std::move(managedRoots);
  plan->containerSlots = std::move(containerSlots);
  context->sampledCapturePlan = std::move(plan);
}

extern "C" talos_rt_status talos_rt_v1_sampled_string_roots_register(
    talos_rt_context *context, const uint64_t *offsets, uint64_t count) {
  if (!context || !offsets || count == 0 ||
      count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!context->execution ||
        !(context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT))
      return TALOS_RT_INVALID_DESIGN;
    if (context->sampledCapturePlan)
      return TALOS_RT_INVALID_LIFECYCLE;
    constexpr uint64_t width = sizeof(talos_rt_string_v1) * 8;
    std::vector<talos_rt_context::SampledManagedRoot> resolved;
    resolved.reserve(static_cast<size_t>(count));
    for (size_t index = 0; index != count; ++index) {
      uint64_t snapshot = 0;
      if ((index && offsets[index - 1] >= offsets[index]) ||
          !resolveSnapshotRange(context, offsets[index], width, snapshot))
        return TALOS_RT_INVALID_DESIGN;
      resolved.push_back({snapshot, TALOS_RT_MANAGED_ROOT_KIND_STRING});
    }
    prepareSampledCapturePlanUnlocked(context, std::move(resolved));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_sampled_managed_roots_register(
    talos_rt_context *context, const talos_rt_sampled_managed_root_v1 *roots,
    uint64_t count) {
  if (!context || !roots || count == 0 ||
      count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!context->execution ||
        !(context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT))
      return TALOS_RT_INVALID_DESIGN;
    if (context->sampledCapturePlan)
      return TALOS_RT_INVALID_LIFECYCLE;
    constexpr uint64_t width = sizeof(talos_rt_managed_word_v1) * 8;
    std::vector<talos_rt_context::SampledManagedRoot> managedRoots;
    std::vector<talos_rt_context::SampledContainerSlot> containerSlots;
    managedRoots.reserve(static_cast<size_t>(count));
    for (size_t index = 0; index != count; ++index) {
      const auto &root = roots[index];
      uint64_t snapshot = 0;
      if ((index && roots[index - 1].bit_offset >= root.bit_offset) ||
          root.kind_mask == 0 ||
          (root.kind_mask & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0 ||
          (root.flags & ~TALOS_RT_SAMPLED_MANAGED_ROOT_CONTAINER_VALUE) != 0 ||
          !resolveSnapshotRange(context, root.bit_offset, width, snapshot))
        return TALOS_RT_INVALID_DESIGN;
      managedRoots.push_back({snapshot, root.kind_mask});
      if (root.flags & TALOS_RT_SAMPLED_MANAGED_ROOT_CONTAINER_VALUE)
        containerSlots.push_back({snapshot, 0, 0, nullptr});
    }
    prepareSampledCapturePlanUnlocked(context, std::move(managedRoots),
                                      std::move(containerSlots));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status talos_rt_v1_sampled_defaults_register(
    talos_rt_context *context, const talos_rt_native_state_fill_v1 *fills,
    uint64_t count) {
  if (!context || !fills || count == 0 ||
      count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!context->execution ||
        !(context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT))
      return TALOS_RT_INVALID_DESIGN;
    if (!context->sampledTime0Defaults.empty() ||
        context->schedulerPreponedTime != UINT64_MAX)
      return TALOS_RT_INVALID_LIFECYCLE;
    std::vector<talos_rt_native_state_fill_v1> resolved;
    resolved.reserve(static_cast<size_t>(count));
    uint64_t previousEnd = 0;
    for (size_t index = 0; index != count; ++index) {
      const talos_rt_native_state_fill_v1 &fill = fills[index];
      if (fill.bit_width == 0 || fill.value > 1 || fill.unknown > 1 ||
          fill.bit_offset > UINT64_MAX - fill.bit_width ||
          (index != 0 && fill.bit_offset < previousEnd))
        return TALOS_RT_INVALID_DESIGN;
      uint64_t snapshotBit = 0;
      if (!resolveSnapshotRange(context, fill.bit_offset, fill.bit_width,
                                snapshotBit))
        return TALOS_RT_INVALID_DESIGN;
      previousEnd = fill.bit_offset + fill.bit_width;
      resolved.push_back(
          {snapshotBit, fill.bit_width, fill.value, fill.unknown});
    }
    context->sampledTime0Defaults = std::move(resolved);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_managed_word_v1 talos_rt_sampled_managed_root_at(
    const talos_rt_context *context, uint64_t snapshotBitOffset) noexcept {
  if (context->preponedValue.empty())
    return 0;
  constexpr uint64_t width = sizeof(talos_rt_managed_word_v1) * 8;
  const auto &plane = context->preponedValue;
  uint64_t planeBytes = plane.size() * sizeof(uint64_t);
  if (snapshotBitOffset > planeBytes * 8 ||
      width > planeBytes * 8 - snapshotBitOffset)
    return 0;
  talos_rt_managed_word_v1 saved = 0;
  copyPackedRange(reinterpret_cast<uint8_t *>(&saved),
                  reinterpret_cast<const uint8_t *>(plane.data()), planeBytes,
                  snapshotBitOffset, width);
  return saved;
}

talos_rt_managed_word_v1 talos_rt_sampled_string_root(
    const talos_rt_context *context, uint64_t canonicalBitOffset) noexcept {
  constexpr uint64_t width = sizeof(talos_rt_string_v1) * 8;
  uint64_t snapshotStart = 0;
  if (!resolveSnapshotRange(context, canonicalBitOffset, width, snapshotStart))
    return 0;
  return talos_rt_sampled_managed_root_at(context, snapshotStart);
}

// Value-semantics containers in static storage and in class properties
// share the same epoch check and recursive copy (16.5.1).
static talos_rt_status
captureContainer(talos_rt_context *context, talos_rt_managed_word_v1 word,
                 talos_rt_context::SampledContainerSlot &slot,
                 std::optional<ManagedExecutionScope> &managedExecution,
                 bool *nested = nullptr) {
  auto candidate = talos_rt_v1_gc_candidate_root(
      context, word, TALOS_RT_MANAGED_ROOT_KIND_CONTAINER);
  auto *live = talos_rt_object_from_managed_word(candidate);
  uint64_t epoch = 0;
  bool hasNested = false, isEmpty = false;
  if (!candidate ||
      !talos_rt_container_snapshot_info(live, epoch, hasNested, isEmpty)) {
    slot.liveIdentity = 0;
    slot.liveEpoch = 0;
    slot.snapshotObject = nullptr;
    return TALOS_RT_OK;
  }
  if (nested)
    *nested = hasNested && !isEmpty;
  uint64_t identity = talos_rt_managed_object_identity(live);
  if (identity && slot.snapshotObject && slot.liveIdentity == identity &&
      slot.liveEpoch == epoch && (!hasNested || isEmpty))
    return TALOS_RT_OK;
  if (!managedExecution) {
    managedExecution.emplace(context);
    if (managedExecution->getStatus() != TALOS_RT_OK)
      return managedExecution->getStatus();
  }
  talos_rt_object_v1 *cloned = nullptr;
  auto status =
      talos_rt_v1_container_clone(managedExecution->getLane(), live, &cloned);
  if (status != TALOS_RT_OK)
    return status;
  slot.liveIdentity = identity;
  slot.liveEpoch = epoch;
  slot.snapshotObject = cloned;
  return TALOS_RT_OK;
}

static talos_rt_status
captureContainers(talos_rt_context *context, uint8_t *sampledValue,
                  uint64_t planeBytes,
                  std::vector<talos_rt_context::SampledContainerSlot> &slots,
                  std::optional<ManagedExecutionScope> &managedExecution) {
  constexpr uint64_t wordBits = sizeof(talos_rt_managed_word_v1) * 8;
  for (auto &slot : slots) {
    talos_rt_managed_word_v1 word = 0;
    copyPackedRange(reinterpret_cast<uint8_t *>(&word), sampledValue,
                    planeBytes, slot.snapshotBitOffset, wordBits);
    auto status = captureContainer(context, word, slot, managedExecution);
    if (status != TALOS_RT_OK)
      return status;
    if (slot.snapshotObject) {
      word = talos_rt_managed_word_from_object(slot.snapshotObject);
      writePackedRange(sampledValue, planeBytes, slot.snapshotBitOffset,
                       reinterpret_cast<const uint8_t *>(&word), wordBits);
    }
  }
  return TALOS_RT_OK;
}

// An in-place mutation may have no class store. Refresh only slots whose
// handle or contents changed since the last capture. An owner can die while
// another slot is being cloned, so detach the queue and resolve each identity
// just before use.
static talos_rt_status
captureProperties(talos_rt_context *context,
                  std::optional<ManagedExecutionScope> &managedExecution) {
  managedExecution.emplace(context);
  if (managedExecution->getStatus() != TALOS_RT_OK)
    return managedExecution->getStatus();
  auto *lane = managedExecution->getLane();
  std::vector<talos_rt_context::SampledSlotKey> dirty;
  dirty.swap(context->dirtySampledContainers);
  for (auto key : dirty) {
    auto found = context->sampledObjects.find(key.first);
    if (found == context->sampledObjects.end())
      continue;
    auto &sample = found->second;
    auto &slot = sample.containerSlots[key.second];
    auto previous = slot.liveIdentity;
    talos_rt_managed_word_v1 word;
    std::memcpy(&word,
                reinterpret_cast<uint8_t *>(sample.owner) +
                    slot.snapshotBitOffset / 8,
                sizeof(word));
    talos_rt_gc_root_v1 root{};
    auto status = talos_rt_v1_gc_root_push(lane, &root, &sample.owner);
    if (status != TALOS_RT_OK)
      return status;
    bool nested = false;
    status = captureContainer(context, word, slot, managedExecution, &nested);
    auto popped = talos_rt_v1_gc_root_pop(lane, &root);
    if (status != TALOS_RT_OK || popped != TALOS_RT_OK)
      return status != TALOS_RT_OK ? status : popped;
    talos_rt_sampled_container_watch(
        context, key, slot, previous,
        slot.liveIdentity ? talos_rt_object_from_managed_word(word) : nullptr,
        nested);
    slot.dirty.store(false, std::memory_order_release);
  }
  if (context->dirtySampledContainers.empty()) {
    if (dirty.capacity() <= 64) {
      dirty.clear();
      context->dirtySampledContainers.swap(dirty);
    }
    if (!context->execution ||
        !(context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT))
      context->preponedSlotHooks &= ~kPreponedSnapshotSlotHook;
  }
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_capture_preponed_unlocked(talos_rt_context *context,
                                   talos_rt_sampled_plane_copy copy) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::optional<ManagedExecutionScope> managedExecution;
    // At zero the type default applies. Keep initialization writes queued
    // for the first positive time step (16.5.1).
    if (context->schedulerTime && !context->dirtySampledContainers.empty()) {
      auto status = captureProperties(context, managedExecution);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (!context->execution ||
        (context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT) == 0)
      return TALOS_RT_OK;
    const talos_rt_execution_descriptor_v1 &execution = *context->execution;
    if (!context->sampledCapturePlan)
      prepareSampledCapturePlanUnlocked(context);

    const uint8_t *value = nullptr;
    const uint8_t *unknown = nullptr;
    if (context->nativeSchedulePlan &&
        context->nativeSchedulePlan->state_bit_count ==
            execution.state_bit_count) {
      value = context->nativeSchedulePlan->state_value;
      unknown = context->nativeSchedulePlan->state_unknown;
    } else if (context->nativeStateBitCount == execution.state_bit_count) {
      value = context->nativeStateValue;
      unknown = context->nativeStateUnknown;
    }
    if (!value || (!unknown && !context->twoState())) {
      size_t stateWords =
          static_cast<size_t>((execution.state_bit_count + 63) / 64);
      if (context->stateValue.size() != stateWords ||
          context->stateUnknown.size() != stateWords)
        return TALOS_RT_INVALID_DESIGN;
      value = reinterpret_cast<const uint8_t *>(context->stateValue.data());
      unknown = reinterpret_cast<const uint8_t *>(context->stateUnknown.data());
    }
    uint8_t *sampledValue =
        reinterpret_cast<uint8_t *>(context->preponedValue.data());
    uint8_t *sampledUnknown =
        reinterpret_cast<uint8_t *>(context->preponedUnknown.data());
    if (copy) {
      copy(value, sampledValue);
      if (sampledUnknown)
        copy(unknown, sampledUnknown);
    } else {
      uint64_t stateBytes = (execution.state_bit_count + 7) / 8;
      for (const auto &entry : context->sampledCapturePlan->bytes) {
        sampledValue[entry.destination] =
            (value[entry.source] >> entry.shift) & entry.mask;
        if (sampledUnknown)
          sampledUnknown[entry.destination] =
              (unknown[entry.source] >> entry.shift) & entry.mask;
      }
      for (const auto &range : context->sampledCapturePlan->ranges) {
        copyPackedRange(sampledValue + range.snapshot_byte_offset, value,
                        stateBytes, range.source_bit_offset, range.bit_width);
        if (sampledUnknown)
          copyPackedRange(sampledUnknown + range.snapshot_byte_offset, unknown,
                          stateBytes, range.source_bit_offset, range.bit_width);
      }
    }
    if (!context->sampledCapturePlan->containerSlots.empty()) {
      auto status = captureContainers(
          context, sampledValue,
          context->preponedValue.size() * sizeof(uint64_t),
          context->sampledCapturePlan->containerSlots, managedExecution);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (context->schedulerTime == 0 && !context->sampledTime0Defaults.empty())
        [[unlikely]] {
      auto fillBits = [](uint8_t *plane, uint64_t begin, uint64_t width,
                         bool one) {
        uint64_t end = begin + width;
        size_t first = static_cast<size_t>(begin / 8);
        size_t last = static_cast<size_t>(end / 8);
        unsigned low = static_cast<unsigned>(begin % 8);
        unsigned high = static_cast<unsigned>(end % 8);
        if (first == last) {
          uint8_t mask = static_cast<uint8_t>(((1u << width) - 1u) << low);
          if (one)
            plane[first] |= mask;
          else
            plane[first] &= static_cast<uint8_t>(~mask);
          return;
        }
        if (low) {
          uint8_t mask = static_cast<uint8_t>(0xffu << low);
          if (one)
            plane[first++] |= mask;
          else
            plane[first++] &= static_cast<uint8_t>(~mask);
        }
        if (last > first)
          std::memset(plane + first, one ? 0xff : 0x00, last - first);
        if (high) {
          uint8_t mask = static_cast<uint8_t>((1u << high) - 1u);
          if (one)
            plane[last] |= mask;
          else
            plane[last] &= static_cast<uint8_t>(~mask);
        }
      };
      const bool twoState = !sampledUnknown;
      for (const auto &fill : context->sampledTime0Defaults) {
        bool bitValue = fill.value != 0 && (!twoState || fill.unknown == 0);
        fillBits(sampledValue, fill.bit_offset, fill.bit_width, bitValue);
        if (sampledUnknown)
          fillBits(sampledUnknown, fill.bit_offset, fill.bit_width,
                   fill.unknown != 0);
      }
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

talos_rt_status
talos_rt_recapture_initialized_preponed_unlocked(talos_rt_context *context) {
  if (context->schedulerTime != 0 || context->preponedValue.empty())
    return TALOS_RT_OK;
  return talos_rt_capture_preponed_unlocked(context);
}

extern "C" const uint64_t *
talos_rt_v1_sampled_plane(const talos_rt_context *context, uint32_t unknown) {
  if (!context)
    return nullptr;
  return unknown ? context->preponedPlanes.unknown
                 : context->preponedPlanes.value;
}

extern "C" uint64_t talos_rt_v1_sampled_word(talos_rt_context *context,
                                             uint64_t word, uint32_t unknown) {
  if (!context)
    return 0;
  ContextMutexLock lock(context);
  if (word < context->preponedValue.size()) {
    if (!unknown)
      return context->preponedValue[word];
    if (word < context->preponedUnknown.size())
      return context->preponedUnknown[word];
    if (context->twoState())
      return 0;
  }
  talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_HANDLE);
  return 0;
}

extern "C" talos_rt_status talos_rt_v1_sampled_read(talos_rt_context *context,
                                                    uint64_t stableID,
                                                    uint64_t bitWidth,
                                                    uint8_t *outValue,
                                                    uint8_t *outUnknown) {
  size_t bytes = 0;
  if (!context || !outValue || !outUnknown || !checkedBytes(bitWidth, bytes))
    return TALOS_RT_INVALID_ARGUMENT;
  // Fixed-array selection uses this sentinel for an unknown or out-of-range
  // index. Its read is X (zero after conversion to two-state), just as an
  // ordinary invalid array read; it is not a missing runtime object.
  if (stableID == UINT64_MAX) {
    std::memset(outValue, 0, bytes);
    std::memset(outUnknown, UINT8_MAX, bytes);
    if (bitWidth % 8)
      outUnknown[bytes - 1] &= static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
    return TALOS_RT_OK;
  }
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint64_t canonicalStart = 0, snapshotStart = 0;
    if (!resolveCanonicalRange(context, stableID, bitWidth, canonicalStart) ||
        !resolveSnapshotRange(context, canonicalStart, bitWidth,
                              snapshotStart) ||
        context->preponedValue.empty() ||
        (context->preponedUnknown.empty() && !context->twoState()))
      return TALOS_RT_INVALID_HANDLE;
    auto copy = [&](uint8_t *destination, const std::vector<uint64_t> &plane) {
      copyPackedRange(destination,
                      reinterpret_cast<const uint8_t *>(plane.data()),
                      plane.size() * sizeof(uint64_t), snapshotStart, bitWidth);
    };
    copy(outValue, context->preponedValue);
    if (context->preponedUnknown.empty())
      std::memset(outUnknown, 0, bytes);
    else
      copy(outUnknown, context->preponedUnknown);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status talos_rt_v1_sampled_history(
    talos_rt_context *context, uint64_t siteID, uint64_t bitWidth,
    uint64_t depth, uint32_t fourState, uint32_t gate,
    const uint8_t *currentValue, const uint8_t *currentUnknown,
    uint8_t *outValue, uint8_t *outUnknown) {
  size_t bytes = 0;
  if (!context || siteID == 0 || depth == 0 || fourState > 1 || gate > 1 ||
      !currentValue || (fourState && !currentUnknown) || !outValue ||
      !outUnknown || !checkedBytes(bitWidth, bytes) ||
      depth > std::numeric_limits<size_t>::max() / bytes)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (context->activeLogicalProcessToken == 0)
      return TALOS_RT_INVALID_LIFECYCLE;
    SampledHistoryState &history =
        context->sampledHistories[context->activeLogicalProcessToken][siteID];
    if (history.bitWidth == 0) {
      history.bitWidth = bitWidth;
      history.depth = depth;
      history.value.assign(static_cast<size_t>(depth) * bytes, 0);
      if (fourState)
        history.unknown.assign(static_cast<size_t>(depth) * bytes,
                               fourState ? UINT8_MAX : 0);
      if (bitWidth % 8 != 0 && fourState)
        for (uint64_t index = 0; index != depth; ++index)
          history.unknown[index * bytes + bytes - 1] &=
              static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
    } else if (history.bitWidth != bitWidth || history.depth != depth) {
      return TALOS_RT_LAYOUT_MISMATCH;
    }

    uint64_t selected = history.count < depth ? history.count : history.next;
    std::memcpy(outValue, history.value.data() + selected * bytes, bytes);
    if (fourState)
      std::memcpy(outUnknown, history.unknown.data() + selected * bytes, bytes);
    else
      std::memset(outUnknown, 0, bytes);
    if (gate) {
      std::memcpy(history.value.data() + history.next * bytes, currentValue,
                  bytes);
      if (fourState)
        std::memcpy(history.unknown.data() + history.next * bytes,
                    currentUnknown, bytes);
      history.next = (history.next + 1) % depth;
      if (history.count < depth)
        ++history.count;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status talos_rt_v1_clocked_sample_update(
    talos_rt_context *context, uint64_t siteID, uint64_t bitWidth,
    uint64_t depth, uint32_t fourState, uint32_t gate,
    const uint8_t *currentValue, const uint8_t *currentUnknown) {
  size_t bytes = 0;
  if (!context || siteID == 0 || depth == UINT64_MAX || fourState > 1 ||
      gate > 1 || !currentValue || (fourState && !currentUnknown) ||
      !checkedBytes(bitWidth, bytes) ||
      depth + 1 > std::numeric_limits<size_t>::max() / bytes)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint64_t capacity = depth + 1;
    SampledHistoryState &history = context->clockedSampleHistories[siteID];
    if (history.bitWidth == 0) {
      history.bitWidth = bitWidth;
      history.depth = capacity;
      history.value.assign(static_cast<size_t>(capacity) * bytes, 0);
      if (fourState)
        history.unknown.assign(static_cast<size_t>(capacity) * bytes,
                               fourState ? UINT8_MAX : 0);
      if (bitWidth % 8 != 0 && fourState)
        for (uint64_t index = 0; index != capacity; ++index)
          history.unknown[index * bytes + bytes - 1] &=
              static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
    } else if (history.bitWidth != bitWidth || history.depth != capacity) {
      return TALOS_RT_LAYOUT_MISMATCH;
    }
    if (!gate)
      return TALOS_RT_OK;
    const uint64_t slot = history.next;
    std::memcpy(history.value.data() + slot * bytes, currentValue, bytes);
    if (fourState)
      std::memcpy(history.unknown.data() + slot * bytes, currentUnknown, bytes);
    history.next = (slot + 1) % capacity;
    // A dynamic sampler seeds both slots at time zero (16.5.1). Keep
    // one further count to distinguish a source change at time zero from
    // those seeds, including when a monitor starts later in the same slot.
    if (history.count <= capacity)
      ++history.count;
    history.updateTime = context->schedulerTime;
    if (!context->monitorWaiters.empty())
      talos_rt_notify_clocked_sample_monitors_unlocked(context, siteID,
                                                       history);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_clocked_sample_read(talos_rt_context *context, uint64_t siteID,
                                uint64_t bitWidth, uint64_t depth, uint64_t age,
                                uint32_t fourState, uint8_t *outValue,
                                uint8_t *outUnknown) {
  const bool strictlyPrior = age & TALOS_RT_SAMPLE_STRICTLY_PRIOR;
  age &= ~TALOS_RT_SAMPLE_STRICTLY_PRIOR;
  size_t bytes = 0;
  if (!context || siteID == 0 || depth == UINT64_MAX || age > depth ||
      (strictlyPrior && age == depth) || fourState > 1 || !outValue ||
      !outUnknown || !checkedBytes(bitWidth, bytes))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto fillMissing = [&] {
      std::memset(outValue, 0, bytes);
      std::memset(outUnknown, fourState ? UINT8_MAX : 0, bytes);
      if (bitWidth % 8 != 0 && fourState)
        outUnknown[bytes - 1] &=
            static_cast<uint8_t>((1u << (bitWidth % 8)) - 1);
    };
    auto found = context->clockedSampleHistories.find(siteID);
    if (found == context->clockedSampleHistories.end()) {
      fillMissing();
      return TALOS_RT_OK;
    }
    const SampledHistoryState &history = found->second;
    uint64_t capacity = depth + 1;
    if (history.bitWidth != bitWidth || history.depth != capacity)
      return TALOS_RT_LAYOUT_MISMATCH;
    if (strictlyPrior && history.count != 0 &&
        history.updateTime == context->schedulerTime)
      ++age;
    if (age >= capacity || age >= history.count) {
      fillMissing();
      return TALOS_RT_OK;
    }
    uint64_t index = (history.next + capacity - 1 - age) % capacity;
    std::memcpy(outValue, history.value.data() + index * bytes, bytes);
    // A sampler whose operand folded to a two-state constant keeps no unknown
    // plane, and its samples are fully known to a four-state reader.
    if (fourState && !history.unknown.empty())
      std::memcpy(outUnknown, history.unknown.data() + index * bytes, bytes);
    else if (bytes <= 8) {
      uint64_t zero = 0;
      std::memcpy(outUnknown, &zero, bytes);
    } else
      std::memset(outUnknown, 0, bytes);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}
