//===- ProcessState.cpp - Native automatic state ownership --------------===//

#include "ContainerStorageInternal.h"
#include "PrivateEntries.h"
#include "ProcessContext.h"
#include "ProcessPacking.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/StableHandle.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <tuple>
#include <vector>

namespace {

bool decodeAutomatic(uint64_t handle, uint32_t &id, int64_t &offset) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return false;
  id = decoded.id;
  offset = decoded.offset;
  return true;
}

// The caller holds the context lock. Automatic state may outlive its owner
// because executable references retain it, so frame-handle lifetime is checked
// separately by VPI before reaching this storage helper.
talos_rt_status resolveVPIAutomaticSlice(talos_rt_context *context,
                                         uint64_t reference, uint64_t bitOffset,
                                         uint64_t bitWidth,
                                         const NativeAutomaticState *&outState,
                                         uint64_t &outOffset) {
  uint32_t id = 0;
  int64_t base = 0;
  if (!decodeAutomatic(reference, id, base))
    return TALOS_RT_INVALID_HANDLE;
  auto found = context->nativeAutomaticStates.find(id);
  if (found == context->nativeAutomaticStates.end() ||
      found->second.referenceCount == 0)
    return TALOS_RT_INVALID_HANDLE;
  const auto &state = found->second;
  if (base < 0 || bitOffset > UINT64_MAX - static_cast<uint64_t>(base))
    return TALOS_RT_INVALID_ARGUMENT;
  const uint64_t offset = static_cast<uint64_t>(base) + bitOffset;
  if (offset > state.bitWidth || bitWidth > state.bitWidth - offset)
    return TALOS_RT_INVALID_ARGUMENT;
  if (state.managedRootRegistered) {
    if (state.bitWidth != 64 || offset != 0 || bitWidth != 64)
      return TALOS_RT_INVALID_ARGUMENT;
  } else {
    if (state.bitWidth > UINT64_MAX - 7)
      return TALOS_RT_INVALID_FRAME;
    const uint64_t bytes = (state.bitWidth + 7) / 8;
    if (state.value.size() < bytes ||
        (!state.unknown.empty() && state.unknown.size() < bytes))
      return TALOS_RT_INVALID_FRAME;
  }
  outState = &state;
  outOffset = offset;
  return TALOS_RT_OK;
}

bool validNonAutomaticHandle(uint64_t handle) {
  talos_rt_stable_handle_v1 decoded;
  return talos_rt_stable_handle_decode(handle, &decoded) &&
         decoded.kind != TALOS_RT_STABLE_HANDLE_AUTOMATIC;
}

bool managedRootWordBelongsTo(talos_rt_context *context,
                              talos_rt_managed_word_v1 word) {
  if (word == 0)
    return true;
  if ((word & UINT64_C(3)) == UINT64_C(1))
    return talos_rt_validate_string(context, word) == TALOS_RT_OK;
  if ((word & UINT64_C(3)) != 0)
    return false;
  return talos_rt_managed_object_belongs_to(
      context, talos_rt_object_from_managed_word(word));
}

talos_rt_status publishNativeAutomaticState(talos_rt_context *context,
                                            NativeAutomaticState state,
                                            uint64_t *outHandle) {
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    state.owner = context->activeNativeProcess;
    if (!state.owner)
      state.designOwner = context->activeDesignTaskID;
    uint32_t id = context->nextNativeAutomaticID;
    if (id == 0 || id > TALOS_RT_STABLE_HANDLE_MAX_AUTOMATIC_ID) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    // Index before publishing: a failed publication leaves a stale entry only.
    if (state.owner) {
      // A long-lived process may publish and release states forever. Drop the
      // ids it no longer owns once its list doubles the survivors of the last
      // pass, so the list stays proportional to its live states at amortized
      // constant cost.
      auto &owned = context->nativeProcessAutomaticStates[state.owner];
      if (owned.ids.size() >= owned.compactAt) {
        auto stale = [&](uint32_t old) {
          auto live = context->nativeAutomaticStates.find(old);
          return live == context->nativeAutomaticStates.end() ||
                 live->second.owner != state.owner;
        };
        owned.ids.erase(
            std::remove_if(owned.ids.begin(), owned.ids.end(), stale),
            owned.ids.end());
        owned.compactAt = std::max<size_t>(64, 2 * owned.ids.size());
      }
      owned.ids.push_back(id);
    }
    if (state.designOwner != 0) {
      // As for a native process above.
      auto &owned = context->designTaskAutomaticStates[state.designOwner];
      if (owned.ids.size() >= owned.compactAt) {
        auto stale = [&](uint32_t old) {
          auto live = context->nativeAutomaticStates.find(old);
          return live == context->nativeAutomaticStates.end() ||
                 live->second.designOwner != state.designOwner;
        };
        owned.ids.erase(
            std::remove_if(owned.ids.begin(), owned.ids.end(), stale),
            owned.ids.end());
        owned.compactAt = std::max<size_t>(64, 2 * owned.ids.size());
      }
      owned.ids.push_back(id);
    }
    if (!context->nativeAutomaticStates.emplace(id, std::move(state)).second)
      return TALOS_RT_INVALID_LIFECYCLE;
    ++context->nextNativeAutomaticID;
    *outHandle =
        talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_AUTOMATIC, id, 0);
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

} // namespace

talos_rt_status talos_rt_vpi_automatic_validate(talos_rt_context *context,
                                                uint64_t reference,
                                                uint64_t bitWidth) noexcept {
  if (!context || !bitWidth || bitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    const NativeAutomaticState *state = nullptr;
    uint64_t offset = 0;
    return resolveVPIAutomaticSlice(context, reference, 0, bitWidth, state,
                                    offset);
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status
talos_rt_vpi_automatic_read(talos_rt_context *context, uint64_t reference,
                            uint64_t bitOffset, uint64_t bitWidth,
                            uint8_t *outValue, uint8_t *outUnknown) noexcept {
  if (!context || !outValue || !outUnknown || !bitWidth ||
      bitWidth > UINT64_MAX - 7 || (bitWidth + 7) / 8 > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  const size_t bytes = static_cast<size_t>((bitWidth + 7) / 8);
  std::memset(outValue, 0, bytes);
  std::memset(outUnknown, 0, bytes);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    const NativeAutomaticState *state = nullptr;
    uint64_t offset = 0;
    auto status = resolveVPIAutomaticSlice(context, reference, bitOffset,
                                           bitWidth, state, offset);
    if (status != TALOS_RT_OK)
      return status;
    if (state->managedRootRegistered) {
      const auto word = talos_rt_managed_word_from_object(state->managedValue);
      std::memcpy(outValue, &word, sizeof(word));
      return TALOS_RT_OK;
    }
    for (uint64_t copied = 0; copied < bitWidth; copied += 8) {
      const uint64_t width = std::min<uint64_t>(8, bitWidth - copied);
      outValue[copied / 8] = static_cast<uint8_t>(
          loadPackedBytes(state->value.data(), offset + copied, width));
      if (!state->unknown.empty())
        outUnknown[copied / 8] = static_cast<uint8_t>(
            loadPackedBytes(state->unknown.data(), offset + copied, width));
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

uint64_t
talos_rt_canonical_state_handle_unlocked(const talos_rt_context *context,
                                         uint64_t bitOffset,
                                         uint64_t bitWidth) noexcept {
  if (!context || bitWidth == 0 || bitOffset > UINT64_MAX - bitWidth)
    return UINT64_MAX;
  uint32_t selectedID = UINT32_MAX;
  uint64_t selectedOffset = 0;
  if (!context->nativeStaticStateRangesValid) {
    TALOS_RT_TRY {
      std::vector<NativeStaticStateRange> ranges;
      ranges.reserve(context->nativeStaticStates.size());
      for (const auto &[id, state] : context->nativeStaticStates)
        ranges.push_back(
            {state.bitOffset, state.bitOffset + state.bitWidth, 0, id});
      std::sort(ranges.begin(), ranges.end(),
                [](const NativeStaticStateRange &left,
                   const NativeStaticStateRange &right) {
                  return std::tie(left.bitOffset, left.id) <
                         std::tie(right.bitOffset, right.id);
                });
      uint64_t prefixEnd = 0;
      for (NativeStaticStateRange &range : ranges) {
        prefixEnd = std::max(prefixEnd, range.bitEnd);
        range.prefixEnd = prefixEnd;
      }
      context->nativeStaticStateRanges = std::move(ranges);
      context->nativeStaticStateRangesValid = true;
    }
    TALOS_RT_CATCH_ALL {
      // This lookup is noexcept and has always had an allocation-free linear
      // implementation. Preserve that fallback if building the cache fails.
    }
  }
  if (context->nativeStaticStateRangesValid) {
    uint64_t bitEnd = bitOffset + bitWidth;
    const auto &ranges = context->nativeStaticStateRanges;
    auto upper = std::upper_bound(
        ranges.begin(), ranges.end(), bitOffset,
        [](uint64_t offset, const NativeStaticStateRange &range) {
          return offset < range.bitOffset;
        });
    size_t index = static_cast<size_t>(upper - ranges.begin());
    while (index != 0) {
      const NativeStaticStateRange &range = ranges[--index];
      if (range.bitEnd >= bitEnd && range.id < selectedID) {
        selectedID = range.id;
        selectedOffset = bitOffset - range.bitOffset;
      }
      if (index == 0 || ranges[index - 1].prefixEnd < bitEnd)
        break;
    }
  } else {
    for (const auto &[id, state] : context->nativeStaticStates) {
      if (state.bitOffset > bitOffset ||
          bitOffset - state.bitOffset > state.bitWidth ||
          bitWidth > state.bitWidth - (bitOffset - state.bitOffset) ||
          id >= selectedID)
        continue;
      selectedID = id;
      selectedOffset = bitOffset - state.bitOffset;
    }
  }
  if (selectedID != UINT32_MAX) {
    if (selectedOffset > static_cast<uint64_t>(INT64_MAX))
      return UINT64_MAX;
    return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                         selectedID,
                                         static_cast<int64_t>(selectedOffset));
  }
  if (bitOffset > static_cast<uint64_t>(INT64_MAX))
    return UINT64_MAX;
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_GLOBAL, 0,
                                       static_cast<int64_t>(bitOffset));
}

extern "C" uint64_t talos_rt_v1_native_state_static_handle(uint32_t id) {
  return talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC, id, 0);
}

extern "C" uint64_t talos_rt_v1_native_handle_offset(uint64_t handle,
                                                     int64_t offset) {
  return talos_rt_stable_handle_offset(handle, offset);
}

talos_rt_status talos_rt_native_state_alloc_managed(talos_rt_context *context,
                                                    talos_rt_object_v1 *value,
                                                    uint64_t *outHandle) {
  if (!outHandle)
    return TALOS_RT_INVALID_ARGUMENT;
  *outHandle = UINT64_MAX;
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!talos_rt_managed_object_belongs_to(context, value))
    return TALOS_RT_INVALID_HANDLE;
  NativeAutomaticState state;
  state.bitWidth = 64;
  state.managedValue = value;
  state.managedRootRegistered = true;
  return publishNativeAutomaticState(context, std::move(state), outHandle);
}

talos_rt_status talos_rt_native_state_alloc_with_root_offsets(
    talos_rt_context *context, uint64_t bitWidth, const uint8_t *value,
    const uint8_t *unknown, std::vector<uint64_t> bitOffsets,
    uint64_t *outHandle) {
  if (!outHandle)
    return TALOS_RT_INVALID_ARGUMENT;
  *outHandle = UINT64_MAX;
  if (!context || !value || bitWidth == 0 || bitWidth > INT32_MAX ||
      bitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (byteCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    for (size_t index = 0; index != bitOffsets.size(); ++index) {
      uint64_t bitOffset = bitOffsets[index];
      if ((bitOffset & 63) != 0 || bitOffset > bitWidth ||
          64 > bitWidth - bitOffset)
        return TALOS_RT_INVALID_ARGUMENT;
      bitOffsets[index] = bitOffset / 8;
    }
    std::sort(bitOffsets.begin(), bitOffsets.end());
    if (std::adjacent_find(bitOffsets.begin(), bitOffsets.end()) !=
        bitOffsets.end())
      return TALOS_RT_INVALID_ARGUMENT;

    NativeAutomaticState state;
    state.bitWidth = bitWidth;
    for (uint64_t byteOffset : bitOffsets) {
      talos_rt_managed_word_v1 managed = 0;
      std::memcpy(&managed, value + byteOffset, sizeof(managed));
      if (!managedRootWordBelongsTo(context, managed))
        return TALOS_RT_INVALID_HANDLE;
    }
    state.managedRootByteOffsets = std::move(bitOffsets);
    state.value.assign(value, value + static_cast<size_t>(byteCount));
    if (unknown)
      state.unknown.assign(unknown, unknown + static_cast<size_t>(byteCount));
    return publishNativeAutomaticState(context, std::move(state), outHandle);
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
talos_rt_v1_native_state_alloc(talos_rt_context *context, uint64_t bitWidth,
                               const uint8_t *value, const uint8_t *unknown,
                               uint64_t *outHandle) {
  return talos_rt_native_state_alloc_with_root_offsets(context, bitWidth, value,
                                                       unknown, {}, outHandle);
}

extern "C" talos_rt_status
talos_rt_v1_native_state_retain(talos_rt_context *context, uint64_t handle) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (handle == UINT64_MAX)
    return TALOS_RT_OK;
  uint32_t id = 0;
  int64_t offset = 0;
  if (!decodeAutomatic(handle, id, offset))
    return validNonAutomaticHandle(handle) ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_HANDLE;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    auto found = context->nativeAutomaticStates.find(id);
    if (found == context->nativeAutomaticStates.end())
      return TALOS_RT_INVALID_HANDLE;
    if (found->second.referenceCount == UINT64_MAX) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    ++found->second.referenceCount;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status talos_rt_v1_native_state_register_managed_roots(
    talos_rt_context *context, uint64_t handle, const uint64_t *bitOffsets,
    uint64_t count) {
  if (!context || !bitOffsets || count == 0 ||
      count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  uint32_t id = 0;
  int64_t handleOffset = 0;
  if (!decodeAutomatic(handle, id, handleOffset) || handleOffset != 0)
    return TALOS_RT_INVALID_HANDLE;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    auto found = context->nativeAutomaticStates.find(id);
    if (found == context->nativeAutomaticStates.end())
      return TALOS_RT_INVALID_HANDLE;
    NativeAutomaticState &state = found->second;
    if (state.managedRootRegistered || !state.managedRootByteOffsets.empty())
      return TALOS_RT_INVALID_LIFECYCLE;
    std::vector<uint64_t> byteOffsets;
    byteOffsets.reserve(static_cast<size_t>(count));
    for (uint64_t index = 0; index != count; ++index) {
      uint64_t bitOffset = bitOffsets[index];
      if ((bitOffset & 63) != 0 || bitOffset > state.bitWidth ||
          64 > state.bitWidth - bitOffset)
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t byteOffset = bitOffset / 8;
      if (byteOffset > state.value.size() ||
          sizeof(talos_rt_managed_word_v1) > state.value.size() - byteOffset)
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, state.value.data() + byteOffset, sizeof(word));
      if (!managedRootWordBelongsTo(context, word))
        return TALOS_RT_INVALID_HANDLE;
      byteOffsets.push_back(byteOffset);
    }
    std::sort(byteOffsets.begin(), byteOffsets.end());
    if (std::adjacent_find(byteOffsets.begin(), byteOffsets.end()) !=
        byteOffsets.end())
      return TALOS_RT_INVALID_ARGUMENT;
    state.managedRootByteOffsets = std::move(byteOffsets);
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

extern "C" talos_rt_status talos_rt_v1_native_state_alloc_with_roots(
    talos_rt_context *context, uint64_t bitWidth, const uint8_t *value,
    const uint8_t *unknown, const uint64_t *bitOffsets, uint64_t count,
    uint64_t *outHandle) {
  if (!outHandle)
    return TALOS_RT_INVALID_ARGUMENT;
  *outHandle = UINT64_MAX;
  if (!bitOffsets || count == 0 || count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::vector<uint64_t> offsets(bitOffsets, bitOffsets + count);
    return talos_rt_native_state_alloc_with_root_offsets(
        context, bitWidth, value, unknown, std::move(offsets), outHandle);
  });
}

extern "C" talos_rt_status talos_rt_v1_native_state_alloc_with_typed_roots(
    talos_rt_context *context, uint64_t bitWidth, const uint8_t *value,
    const uint8_t *unknown, const talos_rt_managed_root_slot_v1 *slots,
    uint64_t count, uint64_t *outHandle) {
  if (!outHandle)
    return TALOS_RT_INVALID_ARGUMENT;
  *outHandle = UINT64_MAX;
  if (!context || !value || !slots || count == 0 || bitWidth == 0 ||
      bitWidth > INT32_MAX || count > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (bitWidth + 7) / 8;
  TALOS_RT_TRY {
    NativeAutomaticState state;
    state.bitWidth = bitWidth;
    state.value.assign(value, value + static_cast<size_t>(byteCount));
    if (unknown)
      state.unknown.assign(unknown, unknown + static_cast<size_t>(byteCount));
    uint64_t previousBitOffset = 0;
    bool havePrevious = false;
    for (uint64_t index = 0; index != count; ++index) {
      const talos_rt_managed_root_slot_v1 &slot = slots[index];
      if ((slot.bit_offset & 63) != 0 || slot.bit_offset > bitWidth ||
          64 > bitWidth - slot.bit_offset || slot.kind_mask == 0 ||
          (slot.kind_mask & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0 ||
          (slot.flags & ~TALOS_RT_MANAGED_ROOT_SLOT_CANDIDATE) != 0 ||
          (havePrevious && slot.bit_offset <= previousBitOffset))
        return TALOS_RT_INVALID_ARGUMENT;
      previousBitOffset = slot.bit_offset;
      havePrevious = true;
      uint64_t byteOffset = slot.bit_offset / 8;
      if ((slot.flags & TALOS_RT_MANAGED_ROOT_SLOT_CANDIDATE) != 0) {
        state.candidateRootByteOffsets.push_back({byteOffset, slot.kind_mask});
      } else {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, value + byteOffset, sizeof(word));
        if (talos_rt_v1_gc_candidate_root(context, word, slot.kind_mask) !=
            word)
          return TALOS_RT_INVALID_HANDLE;
        state.managedRootByteOffsets.push_back(byteOffset);
      }
    }
    std::sort(state.managedRootByteOffsets.begin(),
              state.managedRootByteOffsets.end());
    std::sort(state.candidateRootByteOffsets.begin(),
              state.candidateRootByteOffsets.end(),
              [](const auto &lhs, const auto &rhs) {
                return lhs.byteOffset < rhs.byteOffset;
              });
    return publishNativeAutomaticState(context, std::move(state), outHandle);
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
talos_rt_v1_native_state_release(talos_rt_context *context, uint64_t handle,
                                 uint32_t ownerReference) {
  if (!context || ownerReference > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (handle == UINT64_MAX)
    return TALOS_RT_OK;
  uint32_t id = 0;
  int64_t offset = 0;
  if (!decodeAutomatic(handle, id, offset))
    return validNonAutomaticHandle(handle) ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_HANDLE;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    auto found = context->nativeAutomaticStates.find(id);
    if (found == context->nativeAutomaticStates.end() ||
        found->second.referenceCount == 0)
      return TALOS_RT_INVALID_HANDLE;
    if (ownerReference) {
      bool nativeOwner = found->second.owner &&
                         found->second.owner == context->activeNativeProcess;
      bool designOwner =
          found->second.designOwner != 0 &&
          found->second.designOwner == context->activeDesignTaskID;
      // Code that runs outside of a process, as the operand of a sampled value
      // function or an event expression, has no owner to name.
      bool noOwner = found->second.ownerHeld && !found->second.owner &&
                     found->second.designOwner == 0 &&
                     !context->activeNativeProcess &&
                     context->activeDesignTaskID == 0;
      if (!nativeOwner && !designOwner && !noOwner)
        return TALOS_RT_INVALID_LIFECYCLE;
      // Keep alloc/release loops from growing the owner's index.
      auto popOwned = [id](std::vector<uint32_t> &ids) {
        if (!ids.empty() && ids.back() == id)
          ids.pop_back();
      };
      if (designOwner)
        if (auto owned = context->designTaskAutomaticStates.find(
                found->second.designOwner);
            owned != context->designTaskAutomaticStates.end())
          popOwned(owned->second.ids);
      if (nativeOwner)
        if (auto owned =
                context->nativeProcessAutomaticStates.find(found->second.owner);
            owned != context->nativeProcessAutomaticStates.end())
          popOwned(owned->second.ids);
      found->second.endOwnership();
    }
    if (--found->second.referenceCount == 0) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
      context->nativeAutomaticStates.erase(found);
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

void talos_rt_drop_frame_reference_holds_unlocked(
    talos_rt_context *context,
    const talos_rt_context::FrameReferenceHolds &holds) {
  for (auto [id, count] : holds) {
    auto state = context->nativeAutomaticStates.find(id);
    if (state == context->nativeAutomaticStates.end() ||
        state->second.referenceCount < count) {
      context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
      continue;
    }
    state->second.referenceCount -= count;
    if (state->second.referenceCount == 0) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
      context->nativeAutomaticStates.erase(state);
    }
  }
}

static talos_rt_status updateFrameReferenceHold(talos_rt_context *context,
                                                uint64_t handle, bool retain) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  if (handle == UINT64_MAX)
    return TALOS_RT_OK;
  uint32_t id = 0;
  int64_t offset = 0;
  if (!decodeAutomatic(handle, id, offset))
    return validNonAutomaticHandle(handle) ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_HANDLE;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    auto state = context->nativeAutomaticStates.find(id);
    if (state == context->nativeAutomaticStates.end())
      return TALOS_RT_INVALID_HANDLE;
    if (retain && state->second.referenceCount == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    if (!context->frameReferences) {
      if (!retain)
        return TALOS_RT_INVALID_LIFECYCLE;
      context->frameReferences =
          std::make_unique<talos_rt_context::FrameReferences>();
    }
    auto getHolds = [&](auto &map,
                        auto key) -> talos_rt_context::FrameReferenceHolds * {
      if (retain)
        return &map.try_emplace(key).first->second;
      auto entry = map.find(key);
      return entry == map.end() ? nullptr : &entry->second;
    };
    auto *holds = context->activeNativeProcess
                      ? getHolds(context->frameReferences->nativeProcesses,
                                 context->activeNativeProcess)
                      : getHolds(context->frameReferences->designTasks,
                                 context->activeDesignTaskID);
    if (!holds)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (retain) {
      uint64_t &count = (*holds)[id];
      ++count;
      ++state->second.referenceCount;
      return TALOS_RT_OK;
    }
    auto hold = holds->find(id);
    if (hold == holds->end() || hold->second == 0 ||
        state->second.referenceCount == 0)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (--hold->second == 0)
      holds->erase(hold);
    if (--state->second.referenceCount == 0) {
      talos_rt_erase_automatic_bookkeeping_unlocked(context, id);
      context->nativeAutomaticStates.erase(state);
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

extern "C" talos_rt_status
talos_rt_v1_native_state_frame_retain(talos_rt_context *context,
                                      uint64_t handle) {
  return updateFrameReferenceHold(context, handle, true);
}

extern "C" talos_rt_status
talos_rt_v1_native_state_frame_release(talos_rt_context *context,
                                       uint64_t handle) {
  return updateFrameReferenceHold(context, handle, false);
}

// Automatic storage of a two-state variable has no unknown plane.
static bool hasUnknownPlane(talos_rt_context *context, uint64_t handle) {
  uint32_t id = 0;
  int64_t offset = 0;
  if (!decodeAutomatic(handle, id, offset))
    return true;
  ContextMutexLock lock(context);
  auto found = context->nativeAutomaticStates.find(id);
  return found != context->nativeAutomaticStates.end() &&
         !found->second.unknown.empty();
}

extern "C" talos_rt_status talos_rt_v1_argument_ref_load(
    talos_rt_context *context, const uint8_t *stateValue,
    const uint8_t *stateUnknown, uint64_t stateBitCount,
    talos_rt_object_v1 *owner, uint64_t payload, uint32_t managed,
    uint64_t bitWidth, uint64_t planeSize, uint32_t fourState,
    uint32_t valueKind, void *outValue, void *outUnknown) {
  if (!context || !outValue || bitWidth == 0 || planeSize == 0 ||
      planeSize > std::numeric_limits<size_t>::max() || managed > 2 ||
      fourState > 1 || valueKind > TALOS_RT_ARGUMENT_VALUE_STRING ||
      (fourState && !outUnknown) ||
      (valueKind != TALOS_RT_ARGUMENT_VALUE_BITS && fourState) ||
      (!managed && (!stateValue || (fourState && !stateUnknown))))
    return TALOS_RT_INVALID_ARGUMENT;
  std::memset(outValue, 0, static_cast<size_t>(planeSize));
  if (outUnknown)
    std::memset(outUnknown, 0, static_cast<size_t>(planeSize));
  if (managed == 2) {
    talos_rt_status shape = talos_rt_reference_path_shape(
        owner, planeSize, bitWidth, fourState,
        valueKind != TALOS_RT_ARGUMENT_VALUE_BITS);
    if (shape != TALOS_RT_OK)
      return shape;
    uint32_t present = 0;
    talos_rt_status status =
        talos_rt_v1_reference_path_load(owner, outValue, outUnknown, &present);
    if (status != TALOS_RT_OK || valueKind != TALOS_RT_ARGUMENT_VALUE_STRING)
      return status;
    talos_rt_string_v1 string = 0;
    std::memcpy(&string, outValue, sizeof(string));
    return talos_rt_validate_string(context, string);
  }
  if (managed == 1) {
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_CLASS) {
      if (bitWidth != sizeof(talos_rt_managed_word_v1) * 8 ||
          planeSize != sizeof(talos_rt_managed_word_v1))
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_status status =
          talos_rt_v1_object_read(owner, payload, outValue, planeSize);
      if (status != TALOS_RT_OK)
        return status;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, outValue, sizeof(word));
      talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
      return word == talos_rt_managed_word_from_object(object)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) {
      if (bitWidth != sizeof(talos_rt_string_v1) * 8 ||
          planeSize != sizeof(talos_rt_string_v1))
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_status status =
          talos_rt_v1_object_read(owner, payload, outValue, planeSize);
      if (status != TALOS_RT_OK)
        return status;
      talos_rt_string_v1 string = 0;
      std::memcpy(&string, outValue, sizeof(string));
      return talos_rt_validate_string(context, string);
    }
    if (fourState && payload > UINT64_MAX - planeSize)
      return TALOS_RT_INVALID_ARGUMENT;
    if (fourState)
      return talos_rt_v1_object_read_planes(owner, payload, outValue,
                                            outUnknown, planeSize);
    return talos_rt_v1_object_read(owner, payload, outValue, planeSize);
  }
  ContextTransaction transaction(context);
  talos_rt_status status = talos_rt_v1_native_state_load_plane(
      context, stateValue, stateBitCount, payload, bitWidth, 0, 0,
      static_cast<uint8_t *>(outValue));
  if (status != TALOS_RT_OK)
    return status;
  if (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) {
    if (bitWidth != sizeof(talos_rt_string_v1) * 8 ||
        planeSize != sizeof(talos_rt_string_v1))
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_string_v1 string = 0;
    std::memcpy(&string, outValue, sizeof(string));
    return talos_rt_validate_string(context, string);
  }
  if (fourState)
    return talos_rt_v1_native_state_load_plane(
        context, stateUnknown, stateBitCount, payload, bitWidth, 1, 1,
        static_cast<uint8_t *>(outUnknown));
  if (valueKind != TALOS_RT_ARGUMENT_VALUE_BITS || !stateUnknown ||
      context->twoState() || !hasUnknownPlane(context, payload))
    return TALOS_RT_OK;
  // A two-state formal can alias a member of an untagged union with four-state
  // members, whose X and Z bits it reads as zeros (IEEE 1800-2023 6.11.2).
  uint8_t word[8];
  std::unique_ptr<uint8_t[]> large;
  uint8_t *unknown = word;
  if (planeSize > sizeof(word)) {
    large.reset(new (std::nothrow) uint8_t[static_cast<size_t>(planeSize)]);
    if (!large)
      return TALOS_RT_OUT_OF_MEMORY;
    unknown = large.get();
  }
  status = talos_rt_v1_native_state_load_plane(
      context, stateUnknown, stateBitCount, payload, bitWidth, 1, 0, unknown);
  if (status == TALOS_RT_OK)
    for (uint64_t index = 0; index != (bitWidth + 7) / 8; ++index)
      static_cast<uint8_t *>(outValue)[index] &=
          static_cast<uint8_t>(~unknown[index]);
  return status;
}

// A selection through a ref retains its own write mask (11.5.1, 13.5.2).
// Use the selected handle for ordinary storage, so no surrounding visible
// bit becomes a request to cancel a pending transition (30.7).
extern "C" talos_rt_status talos_rt_v1_argument_ref_store_masked(
    talos_rt_context *context, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 *owner, uint64_t payload,
    uint32_t managed, uint64_t bitWidth, uint64_t planeSize, uint32_t fourState,
    uint32_t valueKind, const void *value, const void *unknown,
    const void *writeMask) {
  if (!context || !writeMask || !value || (fourState && !unknown) ||
      valueKind != TALOS_RT_ARGUMENT_VALUE_BITS || !bitWidth ||
      bitWidth > INT64_MAX || (bitWidth + 7) / 8 > planeSize)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *mask = static_cast<const uint8_t *>(writeMask);
  TALOS_RT_TRY {
    std::vector<uint8_t> data(planeSize), x(fourState ? planeSize : 0);
    auto store = [&](uint64_t handle, uint64_t width, uint64_t bytes) {
      return talos_rt_v1_argument_ref_store(
          context, stateValue, stateUnknown, stateBitCount, owner, handle,
          managed, width, bytes, fourState, valueKind, data.data(), x.data());
    };
    if (managed) {
      // The same formal can bind to a class property or container element.
      auto status = talos_rt_v1_argument_ref_load(
          context, stateValue, stateUnknown, stateBitCount, owner, payload,
          managed, bitWidth, planeSize, fourState, valueKind, data.data(),
          x.data());
      if (status != TALOS_RT_OK)
        return status;
      for (uint64_t i = 0; i < (bitWidth + 7) / 8; ++i) {
        auto merge = [&](uint8_t &to, const void *from) {
          to = (to & ~mask[i]) |
               (static_cast<const uint8_t *>(from)[i] & mask[i]);
        };
        merge(data[i], value);
        if (fourState)
          merge(x[i], unknown);
      }
      return store(payload, bitWidth, planeSize);
    }
    for (uint64_t i = 0; i < bitWidth;) {
      if (!(mask[i / 8] & (1u << (i % 8)))) {
        ++i;
        continue;
      }
      uint64_t low = i++;
      while (i < bitWidth && (mask[i / 8] & (1u << (i % 8))))
        ++i;
      for (uint64_t j = low; j < i; j += 64) {
        auto copy = [&](uint8_t *to, const void *from) {
          uint64_t n = std::min<uint64_t>(64, i - j);
          storePackedBytes(
              to, j - low, n,
              loadPackedBytes(static_cast<const uint8_t *>(from), j, n));
        };
        copy(data.data(), value);
        if (fourState)
          copy(x.data(), unknown);
      }
      auto status = store(talos_rt_stable_handle_offset(payload, low), i - low,
                          (i - low + 7) / 8);
      if (status != TALOS_RT_OK)
        return status;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

// `spans` and `count` say where the value holds reals that this store assigns
// (IEEE 1800-2023 6.12, 9.4.2).
static talos_rt_status
storeArgumentRef(talos_rt_context *context, uint8_t *stateValue,
                 uint8_t *stateUnknown, uint64_t stateBitCount,
                 talos_rt_object_v1 *owner, uint64_t payload, uint32_t managed,
                 uint64_t bitWidth, uint64_t planeSize, uint32_t fourState,
                 uint32_t valueKind, const void *value, const void *unknown,
                 const talos_rt_real_span_v1 *spans, uint32_t count) {
  if (!context || !value || bitWidth == 0 || planeSize == 0 ||
      planeSize > std::numeric_limits<size_t>::max() || managed > 2 ||
      fourState > 1 || valueKind > TALOS_RT_ARGUMENT_VALUE_STRING ||
      (fourState && !unknown) ||
      (valueKind != TALOS_RT_ARGUMENT_VALUE_BITS && fourState) ||
      (!managed && (!stateValue || (fourState && !stateUnknown))))
    return TALOS_RT_INVALID_ARGUMENT;
  // Nothing changes a variable of the design in the Postponed region
  // (IEEE 1800-2023 4.4.2.9). The compiler refuses each write; what is left is
  // the entry that a reference to an element of an array makes (7.8.7).
  if (talos_rt_runs_postponed(context) &&
      talos_rt_refers_to_design(context, owner, payload, managed))
    return talos_rt_refuse_postponed(
        context, managed == 2 ? "changes an array of the design"
                              : "changes a variable or net");
  if (managed == 2) {
    talos_rt_status shape = talos_rt_reference_path_shape(
        owner, planeSize, bitWidth, fourState,
        valueKind != TALOS_RT_ARGUMENT_VALUE_BITS);
    if (shape != TALOS_RT_OK)
      return shape;
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) {
      talos_rt_string_v1 string = 0;
      std::memcpy(&string, value, sizeof(string));
      talos_rt_status status = talos_rt_validate_string(context, string);
      if (status != TALOS_RT_OK)
        return status;
    }
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    return talos::runtime_detail::storeReferencePath(
        lane, owner, value, unknown,
        TALOS_RT_CONTAINER_WRITE_OWNED | TALOS_RT_CONTAINER_WRITE_PART, spans,
        count);
  }
  if (managed == 1) {
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_CLASS) {
      if (bitWidth != sizeof(talos_rt_managed_word_v1) * 8 ||
          planeSize != sizeof(talos_rt_managed_word_v1))
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, value, sizeof(word));
      talos_rt_object_v1 *stored = talos_rt_object_from_managed_word(word);
      if (word != talos_rt_managed_word_from_object(stored))
        return TALOS_RT_INVALID_HANDLE;
      return talos_rt_v1_object_write(owner, payload, value, planeSize);
    }
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) {
      if (bitWidth != sizeof(talos_rt_string_v1) * 8 ||
          planeSize != sizeof(talos_rt_string_v1))
        return TALOS_RT_INVALID_ARGUMENT;
      talos_rt_string_v1 string = 0;
      std::memcpy(&string, value, sizeof(string));
      talos_rt_status status = talos_rt_validate_string(context, string);
      if (status != TALOS_RT_OK)
        return status;
      return talos_rt_v1_object_write(owner, payload, value, planeSize);
    }
    if (count)
      return talos_rt_v1_object_write_real(owner, payload, value,
                                           fourState ? unknown : nullptr,
                                           planeSize, spans, count);
    if (fourState && payload > UINT64_MAX - planeSize)
      return TALOS_RT_INVALID_ARGUMENT;
    if (fourState)
      return talos_rt_v1_object_write_planes(owner, payload, value, unknown,
                                             planeSize);
    return talos_rt_v1_object_write(owner, payload, value, planeSize);
  }
  if (valueKind == TALOS_RT_ARGUMENT_VALUE_BITS &&
      context->proceduralSpecifyPaths) {
    uint32_t staticID = 0;
    int64_t offset = 0;
    if (decodeNativeStatic(payload, staticID, offset)) {
      ProceduralSpecifyPathDest *dest = nullptr;
      {
        ContextMutexLock lock(context);
        if (context->proceduralSpecifyPaths)
          dest = context->proceduralSpecifyPaths->findDest(staticID);
      }
      if (dest)
        return talos_rt_v1_scheduler_procedural_path_store(
            context, stateValue, stateUnknown, stateBitCount, payload, bitWidth,
            bitWidth, 0, /*nonblocking=*/0, /*nbaDelay=*/0,
            static_cast<const uint8_t *>(value),
            fourState ? static_cast<const uint8_t *>(unknown) : nullptr);
    }
  }
  // Keep one reusable transition snapshot per host thread. This avoids a heap
  // allocation for each language `ref` write while preserving exact signal
  // change and edge notification for ordinary simulation storage.
  struct TransitionScratch {
    std::vector<uint8_t> value;
    std::vector<uint8_t> unknown;
    std::vector<uint8_t> known;
  };
  thread_local TransitionScratch scratch;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    // A two-state formal stores known bits, also over the X and Z bits of a
    // four-state member of the same untagged union.
    if (!fourState && valueKind == TALOS_RT_ARGUMENT_VALUE_BITS &&
        stateUnknown && !context->twoState() &&
        hasUnknownPlane(context, payload)) {
      scratch.known.assign(static_cast<size_t>(planeSize), 0);
      unknown = scratch.known.data();
      fourState = 1;
    }
    scratch.value.resize(static_cast<size_t>(planeSize));
    if (fourState)
      scratch.unknown.resize(static_cast<size_t>(planeSize));
    ContextMutexLock lock(context);
    talos_rt_status status = talos_rt_v1_argument_ref_load(
        context, stateValue, stateUnknown, stateBitCount, nullptr, payload, 0,
        bitWidth, planeSize, fourState, valueKind, scratch.value.data(),
        fourState ? scratch.unknown.data() : nullptr);
    if (status != TALOS_RT_OK)
      return status;
    bool equalStringContents = false;
    if (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) {
      talos_rt_string_v1 previous = 0;
      talos_rt_string_v1 next = 0;
      std::memcpy(&previous, scratch.value.data(), sizeof(previous));
      std::memcpy(&next, value, sizeof(next));
      status = talos_rt_validate_string(context, next);
      if (status != TALOS_RT_OK)
        return status;
      equalStringContents = talos_rt_v1_string_compare(previous, next) == 0;
    }
    uint8_t changed = 0;
    status = talos_rt_v1_native_state_store_plane(
        context, stateValue, stateBitCount, payload, bitWidth, 0,
        static_cast<const uint8_t *>(value), &changed);
    if (status != TALOS_RT_OK)
      return status;
    if (fourState) {
      status = talos_rt_v1_native_state_store_plane(
          context, stateUnknown, stateBitCount, payload, bitWidth, 1,
          static_cast<const uint8_t *>(unknown), &changed);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (count)
      talos_rt_v1_scheduler_real_aggregate_transition(
          context, payload, bitWidth, scratch.value.data(),
          fourState ? scratch.unknown.data() : nullptr,
          static_cast<const uint8_t *>(value),
          fourState ? static_cast<const uint8_t *>(unknown) : nullptr, spans,
          count);
    else if (!equalStringContents)
      talos_rt_v1_scheduler_signal_transition(
          context, payload, bitWidth, scratch.value.data(),
          fourState ? scratch.unknown.data() : nullptr,
          static_cast<const uint8_t *>(value),
          fourState ? static_cast<const uint8_t *>(unknown) : nullptr);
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

extern "C" talos_rt_status talos_rt_v1_argument_ref_store(
    talos_rt_context *context, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 *owner, uint64_t payload,
    uint32_t managed, uint64_t bitWidth, uint64_t planeSize, uint32_t fourState,
    uint32_t valueKind, const void *value, const void *unknown) {
  return storeArgumentRef(context, stateValue, stateUnknown, stateBitCount,
                          owner, payload, managed, bitWidth, planeSize,
                          fourState, valueKind, value, unknown,
                          /*spans=*/nullptr, /*count=*/0);
}

extern "C" talos_rt_status talos_rt_v1_argument_ref_store_reals(
    talos_rt_context *context, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 *owner, uint64_t payload,
    uint32_t managed, uint64_t bitWidth, uint64_t planeSize, uint32_t fourState,
    const void *value, const void *unknown, const talos_rt_real_span_v1 *spans,
    uint32_t count) {
  if (count == 0 || !validateRealSpans(spans, count, bitWidth))
    return TALOS_RT_INVALID_ARGUMENT;
  return storeArgumentRef(context, stateValue, stateUnknown, stateBitCount,
                          owner, payload, managed, bitWidth, planeSize,
                          fourState, TALOS_RT_ARGUMENT_VALUE_BITS, value,
                          unknown, spans, count);
}
