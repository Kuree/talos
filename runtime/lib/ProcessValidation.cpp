//===- ProcessValidation.cpp - Process ABI validation helpers -----------===//

#include "ProcessValidation.h"
#include "ComputedWaits.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <vector>

namespace talos::process {

bool isPowerOfTwo(uint64_t value) {
  return value != 0 && (value & (value - 1)) == 0;
}

bool addOverflow(uint64_t lhs, uint64_t rhs, uint64_t &result) {
  if (lhs > std::numeric_limits<uint64_t>::max() - rhs)
    return true;
  result = lhs + rhs;
  return false;
}

bool alignUp(uint64_t value, uint64_t alignment, uint64_t &result) {
  uint64_t padded;
  return addOverflow(value, alignment - 1, padded) ||
         (result = padded & ~(alignment - 1), false);
}

uint64_t layoutChecksum(const talos_rt_frame_layout_v1 &layout) {
  uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
  hash = talos_stable_hash_append_uint_le(hash, layout.version, 4);
  hash = talos_stable_hash_append_uint_le(hash, layout.flags, 4);
  hash = talos_stable_hash_append_uint_le(hash, layout.frame_size, 8);
  hash = talos_stable_hash_append_uint_le(hash, layout.frame_alignment, 8);
  hash = talos_stable_hash_append_uint_le(hash, layout.field_count, 4);
  hash = talos_stable_hash_append_uint_le(hash, layout.continuation_count, 4);
  for (uint32_t index = 0; index != layout.field_count; ++index) {
    const talos_rt_frame_field_v1 &field = layout.fields[index];
    hash = talos_stable_hash_append_uint_le(hash, field.kind, 4);
    hash = talos_stable_hash_append_uint_le(hash, field.flags, 4);
    hash = talos_stable_hash_append_uint_le(hash, field.offset, 8);
    hash = talos_stable_hash_append_uint_le(hash, field.size, 8);
    hash = talos_stable_hash_append_uint_le(hash, field.alignment, 4);
    hash = talos_stable_hash_append_uint_le(hash, field.reserved, 4);
  }
  for (uint32_t index = 0; index != layout.continuation_count; ++index)
    hash =
        talos_stable_hash_append_uint_le(hash, layout.continuations[index], 4);
  return hash;
}

bool validContinuation(const talos_rt_frame_layout_v1 &layout,
                       uint32_t continuation) {
  const uint32_t *begin = layout.continuations;
  return std::binary_search(begin, begin + layout.continuation_count,
                            continuation);
}

const talos_rt_frame_field_v1 *
findWaitField(const talos_rt_frame_layout_v1 &layout, uint64_t offset) {
  // validateLayout admits only fields at strictly increasing offsets, so a
  // process with a large frame finds its wait without visiting every local.
  const talos_rt_frame_field_v1 *begin = layout.fields;
  const talos_rt_frame_field_v1 *end = begin + layout.field_count;
  const talos_rt_frame_field_v1 *field =
      std::lower_bound(begin, end, offset,
                       [](const talos_rt_frame_field_v1 &field,
                          uint64_t offset) { return field.offset < offset; });
  if (field == end || field->offset != offset ||
      field->kind != TALOS_RT_FRAME_WAIT)
    return nullptr;
  return field;
}

talos_rt_status
validateLayout(const talos_rt_process_descriptor_v1 &descriptor) {
  if (descriptor.handle.kind != TALOS_RT_DESCRIPTOR_PROCESS ||
      descriptor.version != TALOS_RT_VERSION ||
      (descriptor.flags &
       ~(TALOS_RT_PROCESS_UNMANAGED_NATIVE | TALOS_RT_PROCESS_TABLE_NATIVE |
         TALOS_RT_PROCESS_BYTECODE_READ_ONLY)) != 0 ||
      descriptor.reserved != 0 || !descriptor.frame_layout)
    return TALOS_RT_LAYOUT_MISMATCH;
  const talos_rt_frame_layout_v1 &layout = *descriptor.frame_layout;
  if (layout.version != TALOS_RT_VERSION || layout.flags != 0 ||
      !isPowerOfTwo(layout.frame_alignment) ||
      layout.frame_alignment > UINT64_C(4096) ||
      layout.frame_size % layout.frame_alignment != 0 ||
      (layout.field_count != 0 && !layout.fields) ||
      layout.continuation_count == 0 || !layout.continuations ||
      layout.continuations[0] != 0 || layout.checksum == 0 ||
      layout.checksum != layoutChecksum(layout))
    return TALOS_RT_LAYOUT_MISMATCH;

  for (uint32_t index = 0; index != layout.continuation_count; ++index)
    if ((index != 0 &&
         layout.continuations[index - 1] >= layout.continuations[index]))
      return TALOS_RT_LAYOUT_MISMATCH;

  uint64_t previousEnd = 0;
  for (uint32_t index = 0; index != layout.field_count; ++index) {
    const talos_rt_frame_field_v1 &field = layout.fields[index];
    uint64_t end;
    if (field.kind < TALOS_RT_FRAME_CAPTURE ||
        field.kind > TALOS_RT_FRAME_WAIT || field.size == 0 ||
        !isPowerOfTwo(field.alignment) ||
        field.alignment > layout.frame_alignment ||
        field.offset % field.alignment != 0 ||
        addOverflow(field.offset, field.size, end) || end > layout.frame_size ||
        field.offset < previousEnd)
      return TALOS_RT_LAYOUT_MISMATCH;
    if (field.kind == TALOS_RT_FRAME_WAIT &&
        (field.flags != TALOS_RT_FRAME_FIELD_FLAGS_NONE ||
         field.alignment < alignof(talos_rt_wait_record_v1) ||
         field.size < kWaitHeaderSize ||
         (field.size - kWaitHeaderSize) % kWaitEntrySize != 0))
      return TALOS_RT_LAYOUT_MISMATCH;
    if (field.flags == TALOS_RT_FRAME_FOUR_STATE_VALUE) {
      if (++index == layout.field_count)
        return TALOS_RT_LAYOUT_MISMATCH;
      const talos_rt_frame_field_v1 &unknown = layout.fields[index];
      uint64_t unknownEnd;
      if (unknown.kind != field.kind ||
          unknown.flags != TALOS_RT_FRAME_FOUR_STATE_UNKNOWN ||
          unknown.offset < end || unknown.size != field.size ||
          unknown.alignment != field.alignment || unknown.reserved != 0 ||
          unknown.offset % unknown.alignment != 0 ||
          addOverflow(unknown.offset, unknown.size, unknownEnd) ||
          unknownEnd > layout.frame_size)
        return TALOS_RT_LAYOUT_MISMATCH;
      previousEnd = unknownEnd;
    } else if (field.flags == TALOS_RT_FRAME_FOUR_STATE_UNKNOWN) {
      // Managed-root instrumentation may retain only precise word-sized
      // pieces of a value plane while the corresponding unknown plane remains
      // live as a whole. In that case there is deliberately no adjacent
      // FOUR_STATE_VALUE record to pair with this field.
      bool followsRoot =
          index != 0 &&
          (layout.fields[index - 1].flags == TALOS_RT_FRAME_MANAGED_ROOT ||
           layout.fields[index - 1].flags == TALOS_RT_FRAME_CANDIDATE_ROOT);
      if (field.reserved != 0 || !followsRoot)
        return TALOS_RT_LAYOUT_MISMATCH;
      previousEnd = end;
    } else if (field.flags == TALOS_RT_FRAME_MANAGED_ROOT) {
      if (field.reserved != 0 ||
          field.size != sizeof(talos_rt_managed_word_v1) ||
          field.alignment < alignof(talos_rt_managed_word_v1))
        return TALOS_RT_LAYOUT_MISMATCH;
      previousEnd = end;
    } else if (field.flags == TALOS_RT_FRAME_CANDIDATE_ROOT) {
      if (field.reserved == 0 ||
          (field.reserved & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0 ||
          field.size != sizeof(talos_rt_managed_word_v1) ||
          field.alignment < alignof(talos_rt_managed_word_v1))
        return TALOS_RT_LAYOUT_MISMATCH;
      previousEnd = end;
    } else if (field.flags == TALOS_RT_FRAME_OWNED_REFERENCE) {
      if (field.kind != TALOS_RT_FRAME_CAPTURE || field.reserved != 0 ||
          field.size != sizeof(uint64_t))
        return TALOS_RT_LAYOUT_MISMATCH;
      previousEnd = end;
    } else if (field.flags != TALOS_RT_FRAME_FIELD_FLAGS_NONE ||
               field.reserved != 0) {
      return TALOS_RT_LAYOUT_MISMATCH;
    } else {
      previousEnd = end;
    }
  }
  return TALOS_RT_OK;
}

namespace {
// A design's process descriptors and everything they reach are immutable
// (Runtime.h), and validating a native-only one depends on nothing else.
// Remember the last ones validated on this thread so a spawn does not
// recompute its layout checksum. Another descriptor at a reused address
// misses on its words or its layout's checksum. A table process is not
// remembered: its plan lies past the words compared.
struct ValidatedProcessDescriptor {
  const talos_rt_process_descriptor_v1 *address = nullptr;
  talos_rt_process_descriptor_v1 descriptor{};
  uint64_t layoutChecksum = 0;
  uint64_t nativeSize = 0;
  uint64_t nativeAlignment = 0;
  uint64_t scratchOffset = 0;
  uint64_t scratchSize = 0;
};
thread_local std::array<ValidatedProcessDescriptor, 16>
    validatedProcessDescriptors;
thread_local size_t nextValidatedProcessDescriptor = 0;

bool cacheableDescriptor(const talos_rt_process_descriptor_v1 &descriptor) {
  return descriptor.execution && descriptor.frame_layout &&
         (descriptor.available_tiers & TALOS_RT_TIER_MASK_BYTECODE) == 0 &&
         (descriptor.flags & TALOS_RT_PROCESS_TABLE_NATIVE) == 0;
}

ValidatedProcessDescriptor *
findValidatedDescriptor(const talos_rt_process_descriptor_v1 &descriptor) {
  for (ValidatedProcessDescriptor &entry : validatedProcessDescriptors)
    if (entry.address == &descriptor &&
        entry.layoutChecksum == descriptor.frame_layout->checksum &&
        std::memcmp(&entry.descriptor, &descriptor, sizeof(descriptor)) == 0)
      return &entry;
  return nullptr;
}
} // namespace

static talos_rt_status
validateDescriptorUncached(const talos_rt_process_descriptor_v1 &descriptor,
                           talos_rt_context *context, uint64_t &nativeSize,
                           uint64_t &nativeAlignment, uint64_t &scratchOffset,
                           uint64_t &scratchSize);

talos_rt_status
validateDescriptor(const talos_rt_process_descriptor_v1 &descriptor,
                   talos_rt_context *context, uint64_t &nativeSize,
                   uint64_t &nativeAlignment, uint64_t &scratchOffset,
                   uint64_t &scratchSize) {
  bool cacheable = cacheableDescriptor(descriptor);
  if (cacheable)
    if (const ValidatedProcessDescriptor *entry =
            findValidatedDescriptor(descriptor)) {
      nativeSize = entry->nativeSize;
      nativeAlignment = entry->nativeAlignment;
      scratchOffset = entry->scratchOffset;
      scratchSize = entry->scratchSize;
      return TALOS_RT_OK;
    }
  talos_rt_status status =
      validateDescriptorUncached(descriptor, context, nativeSize,
                                 nativeAlignment, scratchOffset, scratchSize);
  if (status == TALOS_RT_OK && cacheable) {
    ValidatedProcessDescriptor &entry =
        validatedProcessDescriptors[nextValidatedProcessDescriptor];
    nextValidatedProcessDescriptor = (nextValidatedProcessDescriptor + 1) %
                                     validatedProcessDescriptors.size();
    entry.address = &descriptor;
    std::memcpy(&entry.descriptor, &descriptor, sizeof(descriptor));
    entry.layoutChecksum = descriptor.frame_layout->checksum;
    entry.nativeSize = nativeSize;
    entry.nativeAlignment = nativeAlignment;
    entry.scratchOffset = scratchOffset;
    entry.scratchSize = scratchSize;
  }
  return status;
}

static talos_rt_status
validateDescriptorUncached(const talos_rt_process_descriptor_v1 &descriptor,
                           talos_rt_context *context, uint64_t &nativeSize,
                           uint64_t &nativeAlignment, uint64_t &scratchOffset,
                           uint64_t &scratchSize) {
  talos_rt_status status = validateLayout(descriptor);
  if (status != TALOS_RT_OK)
    return status;
  constexpr uint32_t validTiers =
      TALOS_RT_TIER_MASK_NATIVE | TALOS_RT_TIER_MASK_BYTECODE;
  if (descriptor.available_tiers == 0 ||
      (descriptor.available_tiers & ~validTiers) != 0)
    return TALOS_RT_TIER_UNAVAILABLE;

  nativeSize = 0;
  nativeAlignment = 1;
  if (descriptor.flags & TALOS_RT_PROCESS_TABLE_NATIVE) {
    status = validateTableProcess(descriptor);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (descriptor.available_tiers & TALOS_RT_TIER_MASK_NATIVE) {
    if (!descriptor.native_requirements || !descriptor.native_execute ||
        !descriptor.native_destroy)
      return TALOS_RT_TIER_UNAVAILABLE;
    status = descriptor.native_requirements(&nativeSize, &nativeAlignment);
    if (status != TALOS_RT_OK)
      return status;
    if ((descriptor.flags & TALOS_RT_PROCESS_TABLE_NATIVE) &&
        (nativeSize != 0 || nativeAlignment != 1))
      return TALOS_RT_INVALID_FRAME;
    if (!isPowerOfTwo(nativeAlignment) || nativeAlignment > UINT64_C(4096))
      return TALOS_RT_INVALID_FRAME;
  } else if (descriptor.native_requirements || descriptor.native_execute ||
             descriptor.native_destroy) {
    return TALOS_RT_TIER_UNAVAILABLE;
  }

  uint64_t bytecodeSize = 0;
  uint64_t tailAlignment = std::max<uint64_t>(nativeAlignment, 16);
  if (descriptor.available_tiers & TALOS_RT_TIER_MASK_BYTECODE) {
    if ((descriptor.bytecode == nullptr) ==
        (descriptor.design_bytecode == nullptr))
      return TALOS_RT_TIER_UNAVAILABLE;
    if (descriptor.bytecode) {
      if (descriptor.bytecode->reserved != 0)
        return TALOS_RT_TIER_UNAVAILABLE;
      status = talos_rt_validate_bytecode_program(*descriptor.bytecode, 0);
      if (status != TALOS_RT_OK)
        return status;
      bytecodeSize = uint64_t{descriptor.bytecode->register_count} *
                     TALOS_RT_BYTECODE_REGISTER_SIZE;
    } else {
      if (!descriptor.execution ||
          descriptor.design_bytecode->execution != descriptor.execution)
        return TALOS_RT_TIER_UNAVAILABLE;
      uint64_t bytecodeAlignment = 1;
      status = talos_rt_validate_design_bytecode(*descriptor.design_bytecode,
                                                 context, &bytecodeSize,
                                                 &bytecodeAlignment);
      if (status != TALOS_RT_OK)
        return status;
      tailAlignment = std::max(tailAlignment, bytecodeAlignment);
    }
  } else if (descriptor.bytecode || descriptor.design_bytecode) {
    return TALOS_RT_TIER_UNAVAILABLE;
  }

  if (alignUp(descriptor.frame_layout->frame_size, tailAlignment,
              scratchOffset))
    return TALOS_RT_INVALID_FRAME;
  scratchSize = std::max(nativeSize, bytecodeSize);
  if (descriptor.bytecode &&
      descriptor.bytecode->register_offset != scratchOffset)
    return TALOS_RT_LAYOUT_MISMATCH;
  return TALOS_RT_OK;
}

const talos_rt_observer_descriptor_v1 *
findObserverDescriptor(const talos_rt_execution_descriptor_v1 *execution,
                       uint64_t codeUnitID) {
  if (!execution || !execution->observers)
    return nullptr;
  uint64_t first = 0;
  uint64_t count = execution->observer_count;
  while (count != 0) {
    uint64_t step = count / 2;
    uint64_t index = first + step;
    if (execution->observers[index].code_unit_id < codeUnitID) {
      first = index + 1;
      count -= step + 1;
    } else {
      count = step;
    }
  }
  return first < execution->observer_count &&
                 execution->observers[first].code_unit_id == codeUnitID
             ? &execution->observers[first]
             : nullptr;
}

talos_rt_status
validateComputedWait(talos_rt_process_instance_v1 &instance,
                     const talos_rt_fragment_action_v1 &action) {
  if (action.auxiliary < sizeof(talos_rt_computed_wait_record_v1))
    return TALOS_RT_INVALID_FRAME;
  const auto *wait = reinterpret_cast<const talos_rt_computed_wait_record_v1 *>(
      static_cast<const uint8_t *>(instance.frame) + action.payload);
  return talos_rt_validate_computed_wait_record(instance.descriptor->execution,
                                                wait, action.auxiliary)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_FRAME;
}

talos_rt_status validateWait(talos_rt_process_instance_v1 &instance,
                             talos_rt_fragment_action_v1 &action,
                             bool allowLegacyBytecode) {
  const talos_rt_frame_layout_v1 &layout = *instance.descriptor->frame_layout;
  const talos_rt_frame_field_v1 *field = findWaitField(layout, action.payload);
  if (!field)
    return TALOS_RT_INVALID_FRAME;
  if (allowLegacyBytecode && (action.flags & ~kResumeActionFlags) == 0) {
    action.flags |= TALOS_RT_ACTION_FRAME_WAIT_RECORD;
    action.auxiliary = field->size;
  }
  uint64_t end;
  if ((action.flags & ~kResumeActionFlags) !=
          TALOS_RT_ACTION_FRAME_WAIT_RECORD ||
      !talos_rt_valid_resume_action_flags(action.flags) ||
      action.auxiliary != field->size ||
      addOverflow(action.payload, action.auxiliary, end) ||
      end > instance.frame_size || action.payload % field->alignment != 0)
    return TALOS_RT_INVALID_FRAME;
  if (action.suspend_kind == TALOS_RT_SUSPEND_OBSERVER)
    return validateComputedWait(instance, action);
  const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
      static_cast<const uint8_t *>(instance.frame) + action.payload);
  uint64_t entriesSize;
  uint64_t required;
  if (uint64_t{wait->count} >
          (std::numeric_limits<uint64_t>::max() - kWaitHeaderSize) /
              kWaitEntrySize ||
      (entriesSize = uint64_t{wait->count} * kWaitEntrySize,
       addOverflow(kWaitHeaderSize, entriesSize, required)) ||
      wait->version != TALOS_RT_VERSION || wait->kind != action.suspend_kind ||
      required > action.auxiliary)
    return TALOS_RT_INVALID_FRAME;

  const auto *entries = reinterpret_cast<const talos_rt_wait_entry_v1 *>(
      reinterpret_cast<const uint8_t *>(wait) + kWaitHeaderSize);
  auto validEdge = [](talos_rt_wait_edge_kind edge) {
    return edge >= TALOS_RT_WAIT_EDGE_CHANGE && edge <= TALOS_RT_WAIT_EDGE_BOTH;
  };
  auto validClockEdge = [&](uint32_t edge) {
    return validEdge(static_cast<talos_rt_wait_edge_kind>(edge)) ||
           ((edge & ~TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) ==
                TALOS_RT_WAIT_EDGE_TRANSITION_MASK &&
            (edge & TALOS_RT_WAIT_EDGE_TRANSITION_CLASSES) != 0);
  };
  auto validClockCondition = [](uint32_t predicate) {
    return predicate == TALOS_RT_WAIT_EDGE_NONE ||
           (predicate >= TALOS_RT_WAIT_CONDITION_KNOWN_ONE &&
            predicate <= TALOS_RT_WAIT_CONDITION_CASE_NE_ONE) ||
           (predicate >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
            predicate <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST);
  };
  auto validSignalHandle = [](uint64_t stableID) {
    talos_rt_stable_handle_v1 decoded;
    return talos_rt_stable_handle_decode(stableID, &decoded);
  };
  auto entriesMatch = [&](bool requireEdge, talos_rt_wait_edge_kind exactEdge,
                          bool requireSignalHandle = false) {
    for (uint32_t index = 0; index != wait->count; ++index) {
      const talos_rt_wait_entry_v1 &entry = entries[index];
      bool managed = requireEdge && requireSignalHandle &&
                     entry.reserved == TALOS_RT_WAIT_WIDTH_MANAGED;
      if (requireSignalHandle) {
        if (managed ? entry.edge != TALOS_RT_WAIT_EDGE_CHANGE
                    : entry.stable_id != UINT64_MAX &&
                          !validSignalHandle(entry.stable_id))
          return false;
      }
      if (requireEdge ? (!managed && entry.reserved == 0) : entry.reserved != 0)
        return false;
      if (requireEdge ? (exactEdge == TALOS_RT_WAIT_EDGE_NONE
                             ? entry.edge > TALOS_RT_WAIT_CHANGE_TO_BITS
                             : entry.edge != exactEdge)
                      : entry.edge != TALOS_RT_WAIT_EDGE_NONE)
        return false;
    }
    return true;
  };
  bool valid = false;
  bool slotFinal =
      (wait->flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL) != 0;
  uint32_t behaviorFlags =
      wait->flags &
      ~(TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF |
        TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES | TALOS_RT_WAIT_TAKE_READS |
        TALOS_RT_WAIT_STATE_ONLY | TALOS_RT_WAIT_TAKE_CLIENT_CHANGES |
        TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL |
        TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS);
  uint32_t signalFlags =
      wait->flags &
      (TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF | TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES |
       TALOS_RT_WAIT_STATE_ONLY | TALOS_RT_WAIT_TAKE_CLIENT_CHANGES |
       TALOS_RT_WAIT_TAKE_READS);
  switch (wait->kind) {
  case TALOS_RT_SUSPEND_DELAY:
    valid = wait->flags == 0 && wait->count == 0 && wait->auxiliary == 0;
    break;
  case TALOS_RT_SUSPEND_CHANGE:
    valid = (behaviorFlags == 0 || behaviorFlags == TALOS_RT_WAIT_CONDITION) &&
            (wait->flags & ~(behaviorFlags | signalFlags)) == 0 &&
            wait->count == 1 && wait->payload == 0 && wait->auxiliary == 0 &&
            entriesMatch(true, TALOS_RT_WAIT_EDGE_CHANGE, true);
    break;
  case TALOS_RT_SUSPEND_EDGE:
    if (behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE) {
      uint32_t conditions =
          static_cast<uint32_t>(__builtin_popcountll(wait->auxiliary));
      uint32_t primaries =
          conditions < wait->count ? wait->count - conditions : 0;
      valid = talos_rt_is_clock_occurrence_wait_flags(wait->flags) &&
              wait->payload != 0 && primaries >= 1 && primaries <= 64 &&
              (primaries == 64 || (wait->auxiliary >> primaries) == 0);
      for (uint32_t index = 0; valid && index != wait->count; ++index) {
        bool condition = index >= primaries;
        bool observer =
            condition &&
            entries[index].edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
            entries[index].edge <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST;
        valid = (observer || validSignalHandle(entries[index].stable_id)) &&
                (!condition || observer || entries[index].reserved != 0) &&
                (condition ? validClockCondition(entries[index].edge)
                           : validClockEdge(entries[index].edge));
        if (!valid || !observer)
          continue;
        const talos_rt_observer_descriptor_v1 *descriptor =
            findObserverDescriptor(instance.descriptor->execution,
                                   entries[index].stable_id);
        valid = descriptor && descriptor->result_width == 1 &&
                descriptor->capture_count == entries[index].reserved;
        uint64_t bytes = uint64_t{entries[index].reserved} *
                         sizeof(talos_rt_computed_capture_v1);
        valid &= !addOverflow(required, bytes, required) &&
                 required <= action.auxiliary;
      }
      bool hasObserver = false;
      for (uint32_t index = primaries; index != wait->count; ++index)
        hasObserver |=
            entries[index].edge >= TALOS_RT_WAIT_CONDITION_OBSERVER &&
            entries[index].edge <= TALOS_RT_WAIT_CONDITION_OBSERVER_LAST;
      valid &= ((wait->flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS) !=
                0) == hasObserver;
    } else if (behaviorFlags == TALOS_RT_WAIT_EDGE_IFF)
      valid = wait->count == 2 && wait->payload == 0 && wait->auxiliary == 0 &&
              (wait->flags & ~(TALOS_RT_WAIT_EDGE_IFF |
                               TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF)) == 0 &&
              validEdge(entries[0].edge) && entries[0].reserved != 0 &&
              entries[1].edge == TALOS_RT_WAIT_EDGE_NONE &&
              entries[1].reserved != 0 &&
              validSignalHandle(entries[0].stable_id) &&
              validSignalHandle(entries[1].stable_id);
    else
      valid = (wait->flags & ~(TALOS_RT_WAIT_CONDITION | signalFlags)) == 0 &&
              wait->count != 0 && wait->payload == 0 && wait->auxiliary == 0 &&
              entriesMatch(true, TALOS_RT_WAIT_EDGE_NONE, true);
    break;
  case TALOS_RT_SUSPEND_EVENT:
  case TALOS_RT_SUSPEND_AWAIT:
    valid = (wait->flags == 0 || (wait->kind == TALOS_RT_SUSPEND_EVENT &&
                                  wait->flags == TALOS_RT_WAIT_CONDITION)) &&
            wait->count == 1 && wait->payload == 0 && wait->auxiliary == 0 &&
            entriesMatch(false, 0);
    break;
  case TALOS_RT_SUSPEND_EVENT_ORDER:
    valid = wait->flags == 0 && wait->count != 0 && wait->payload == 0 &&
            wait->auxiliary == 0 && entriesMatch(false, 0);
    break;
  case TALOS_RT_SUSPEND_MAILBOX:
    valid = wait->flags <= TALOS_RT_WAIT_MAILBOX_PEEK && wait->count == 1 &&
            wait->payload == 0 && wait->auxiliary == 0 &&
            entriesMatch(false, 0);
    break;
  case TALOS_RT_SUSPEND_SEMAPHORE:
    valid = wait->flags == 0 && wait->count == 1 &&
            wait->payload <= UINT32_MAX &&
            static_cast<int32_t>(wait->payload) >= 0 && wait->auxiliary == 0 &&
            entriesMatch(false, 0);
    break;
  case TALOS_RT_SUSPEND_JOIN:
    valid = wait->flags <= 1 && wait->count != 0 && wait->payload == 0 &&
            wait->auxiliary == 0 && entriesMatch(false, 0);
    break;
  case TALOS_RT_SUSPEND_FOREVER:
  case TALOS_RT_SUSPEND_CHILDREN:
    valid = wait->flags == 0 && wait->count == 0 && wait->payload == 0 &&
            wait->auxiliary == 0;
    break;
  case TALOS_RT_SUSPEND_FRONTIER:
    valid = wait->flags == 0 && wait->count != 0 && wait->payload == 0 &&
            wait->auxiliary == 0 && entriesMatch(false, 0);
    break;
  default:
    break;
  }
  // `suspend.any` shares the EDGE action kind and is distinguished by more
  // than one per-watcher edge entry.
  if (wait->kind == TALOS_RT_SUSPEND_EDGE && wait->count > 1 &&
      behaviorFlags == 0)
    valid = wait->payload == 0 && wait->auxiliary == 0 &&
            (wait->flags & ~signalFlags) == 0 &&
            entriesMatch(true, TALOS_RT_WAIT_EDGE_NONE, true);
  valid &= !slotFinal || behaviorFlags == TALOS_RT_WAIT_CLOCK_OCCURRENCE;
  return valid ? TALOS_RT_OK : TALOS_RT_INVALID_FRAME;
}

talos_rt_status validateAction(talos_rt_process_instance_v1 &instance,
                               talos_rt_fragment_action_v1 &action,
                               bool bytecode,
                               std::unique_ptr<ValidatedSuspension> *cache) {
  const talos_rt_frame_layout_v1 &layout = *instance.descriptor->frame_layout;
  ValidatedSuspension *cached = cache ? cache->get() : nullptr;
  if (cached && !cached->disabled && instance.frame &&
      action.kind == TALOS_RT_FRAGMENT_SUSPEND)
    for (const ValidatedSuspension::Entry &entry : cached->entries)
      if (entry.valid && action.continuation == entry.continuation &&
          action.suspend_kind == entry.kind && action.flags == entry.flags &&
          action.payload == entry.payload &&
          action.auxiliary == entry.auxiliary && bytecode == entry.bytecode &&
          entry.validatedAuxiliary <= instance.frame_size &&
          action.payload <= instance.frame_size - entry.validatedAuxiliary &&
          std::memcmp(entry.record,
                      static_cast<const uint8_t *>(instance.frame) +
                          action.payload,
                      static_cast<size_t>(entry.validatedAuxiliary)) == 0) {
        cached->fillsWithoutHit = 0;
        action.flags = entry.validatedFlags;
        action.auxiliary = entry.validatedAuxiliary;
        return TALOS_RT_OK;
      }
  switch (action.kind) {
  case TALOS_RT_FRAGMENT_CONTINUE:
    if (action.flags != 0 || action.suspend_kind != TALOS_RT_SUSPEND_NONE ||
        action.payload != 0 || action.auxiliary != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    break;
  case TALOS_RT_FRAGMENT_SUSPEND: {
    if (action.suspend_kind < TALOS_RT_SUSPEND_DELAY ||
        action.suspend_kind > TALOS_RT_SUSPEND_EVENT_ORDER)
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t inputFlags = action.flags;
    uint64_t inputAuxiliary = action.auxiliary;
    talos_rt_status status = validateWait(instance, action, bytecode);
    if (status != TALOS_RT_OK)
      return status;
    if (!validContinuation(layout, action.continuation))
      return TALOS_RT_INVALID_CONTINUATION;
    // validateWait proved [payload, payload + auxiliary) inside the frame.
    if (cache && action.suspend_kind != TALOS_RT_SUSPEND_OBSERVER &&
        action.auxiliary <= ValidatedSuspension::kMaxBytes &&
        (!cached || !cached->disabled)) {
      if (!cached) {
        TALOS_RT_TRY { *cache = std::make_unique<ValidatedSuspension>(); }
        TALOS_RT_CATCH_ALL {}
        cached = cache->get();
      } else if (++cached->fillsWithoutHit >= ValidatedSuspension::kMissLimit) {
        cached->disabled = true;
        cached = nullptr;
      }
      if (cached) {
        ValidatedSuspension::Entry &entry = cached->entries[cached->nextFill];
        cached->nextFill =
            (cached->nextFill + 1) % ValidatedSuspension::kEntries;
        std::memcpy(entry.record,
                    static_cast<const uint8_t *>(instance.frame) +
                        action.payload,
                    static_cast<size_t>(action.auxiliary));
        entry.valid = true;
        entry.bytecode = bytecode;
        entry.kind = action.suspend_kind;
        entry.continuation = action.continuation;
        entry.flags = inputFlags;
        entry.auxiliary = inputAuxiliary;
        entry.payload = action.payload;
        entry.validatedFlags = action.flags;
        entry.validatedAuxiliary = action.auxiliary;
      }
    }
    return TALOS_RT_OK;
  }
  case TALOS_RT_FRAGMENT_TERMINATE:
    if (action.flags != 0 || action.suspend_kind != TALOS_RT_SUSPEND_NONE ||
        action.continuation != 0 || action.payload != 0 ||
        action.auxiliary != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    return TALOS_RT_OK;
  case TALOS_RT_FRAGMENT_TASK_CALL:
    if ((action.flags & ~TALOS_RT_ACTION_VPI_CALL_SITE) != 0 ||
        action.suspend_kind != TALOS_RT_SUSPEND_NONE ||
        action.continuation == 0 || action.payload == 0 ||
        action.payload > std::numeric_limits<uintptr_t>::max() ||
        ((action.flags & TALOS_RT_ACTION_VPI_CALL_SITE)
             ? (!action.auxiliary || action.auxiliary > INT64_MAX)
             : action.auxiliary != 0))
      return TALOS_RT_INVALID_ARGUMENT;
    break;
  case TALOS_RT_FRAGMENT_PROCESS_SUSPEND:
    if (action.flags != 0 || action.suspend_kind != TALOS_RT_SUSPEND_NONE ||
        action.continuation == 0 || action.payload != 0 ||
        action.auxiliary != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    break;
  default:
    return TALOS_RT_INVALID_ARGUMENT;
  }
  return validContinuation(layout, action.continuation)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_CONTINUATION;
}

const talos_rt_wait_record_v1 *currentWait(const ScheduledProcess &process) {
  // A virtual owner without a frame waits at its started continuation with
  // the static wait record its spawn describes.
  if (const talos_rt_process_start_v1 *start =
          virtualOwnerStart(process.instance))
    return process.waitSize != 0 && process.waitOffset == start->wait_offset &&
                   process.instance->continuation == start->continuation
               ? start->wait_record
               : nullptr;
  if (!process.instance || !process.instance->descriptor ||
      !process.instance->descriptor->frame_layout || !process.instance->frame)
    return nullptr;
  const talos_rt_frame_layout_v1 &layout =
      *process.instance->descriptor->frame_layout;
  if (process.waitSize != 0) {
    const talos_rt_frame_field_v1 *field = nullptr;
    if (process.waitFieldIndex < layout.field_count) {
      const auto &cached = layout.fields[process.waitFieldIndex];
      if (cached.kind == TALOS_RT_FRAME_WAIT &&
          cached.offset == process.waitOffset)
        field = &cached;
    }
    if (!field) {
      field = findWaitField(layout, process.waitOffset);
      if (field)
        process.waitFieldIndex = static_cast<uint32_t>(field - layout.fields);
    }
    if (!field || field->size != process.waitSize ||
        process.waitOffset > process.instance->frame_size ||
        process.waitSize > process.instance->frame_size - process.waitOffset)
      return nullptr;
    return reinterpret_cast<const talos_rt_wait_record_v1 *>(
        static_cast<const uint8_t *>(process.instance->frame) +
        process.waitOffset);
  }
  for (uint32_t index = 0; index != layout.field_count; ++index) {
    const talos_rt_frame_field_v1 &field = layout.fields[index];
    if (field.kind != TALOS_RT_FRAME_WAIT ||
        field.size < sizeof(talos_rt_wait_record_v1) ||
        field.offset > process.instance->frame_size ||
        field.size > process.instance->frame_size - field.offset)
      continue;
    return reinterpret_cast<const talos_rt_wait_record_v1 *>(
        static_cast<const uint8_t *>(process.instance->frame) + field.offset);
  }
  return nullptr;
}

const talos_rt_wait_entry_v1 *waitEntries(const talos_rt_wait_record_v1 *wait) {
  return reinterpret_cast<const talos_rt_wait_entry_v1 *>(wait + 1);
}

} // namespace talos::process

using namespace talos::process;

bool talos_rt_validate_computed_wait_record(
    const talos_rt_execution_descriptor_v1 *execution,
    const talos_rt_computed_wait_record_v1 *wait, uint64_t available) {
  if (!execution || !wait || available < sizeof(*wait) ||
      wait->version != TALOS_RT_VERSION ||
      wait->kind != TALOS_RT_SUSPEND_OBSERVER ||
      (wait->flags & ~(TALOS_RT_COMPUTED_WAIT_SUPPRESS_OWN_UPDATES |
                       TALOS_RT_WAIT_STATE_ONLY | TALOS_RT_WAIT_TAKE_READS)) !=
          TALOS_RT_COMPUTED_WAIT_INTERLEAVED ||
      wait->clause_count == 0 || wait->observer_count < wait->clause_count ||
      wait->reserved != 0 || wait->total_size > available)
    return false;
  uint64_t observersEnd, capturesEnd, dependenciesEnd, clausesEnd,
      previousValuesEnd;
  if (addOverflow(wait->observers_offset,
                  uint64_t{wait->observer_count} *
                      sizeof(talos_rt_computed_observer_v1),
                  observersEnd) ||
      addOverflow(wait->captures_offset,
                  uint64_t{wait->capture_count} *
                      sizeof(talos_rt_computed_capture_v1),
                  capturesEnd) ||
      addOverflow(wait->dependencies_offset,
                  uint64_t{wait->dependency_count} *
                      sizeof(talos_rt_computed_dependency_v1),
                  dependenciesEnd) ||
      addOverflow(wait->clauses_offset,
                  uint64_t{wait->clause_count} *
                      sizeof(talos_rt_computed_clause_v1),
                  clausesEnd) ||
      addOverflow(wait->previous_value_offset,
                  uint64_t{wait->previous_limb_count} * sizeof(uint64_t) * 2,
                  previousValuesEnd) ||
      wait->observers_offset != sizeof(*wait) ||
      wait->captures_offset != observersEnd ||
      wait->dependencies_offset != capturesEnd ||
      wait->clauses_offset != dependenciesEnd ||
      wait->previous_value_offset != clausesEnd ||
      wait->previous_unknown_offset != 0 ||
      wait->total_size != previousValuesEnd || wait->total_size > available)
    return false;
  const auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      wait, wait->observers_offset, wait->observer_count);
  const auto *captures = computedWaitSpan<talos_rt_computed_capture_v1>(
      wait, wait->captures_offset, wait->capture_count);
  const auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      wait, wait->dependencies_offset, wait->dependency_count);
  const auto *clauses = computedWaitSpan<talos_rt_computed_clause_v1>(
      wait, wait->clauses_offset, wait->clause_count);
  if (!observers || !captures || !dependencies || !clauses)
    return false;

  // A monitor has no condition observers. Only the trailing observers
  // need marks for the one-to-one condition check.
  std::vector<bool> usedConditions(wait->observer_count - wait->clause_count);
  uint64_t expectedPrevious = wait->previous_value_offset;
  for (uint32_t index = 0; index != wait->observer_count; ++index) {
    const talos_rt_computed_observer_v1 &observer = observers[index];
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, observer.code_unit_id);
    if (!descriptor || observer.capture_begin > wait->capture_count ||
        observer.capture_count > wait->capture_count - observer.capture_begin ||
        observer.dependency_begin > wait->dependency_count ||
        observer.dependency_count >
            wait->dependency_count - observer.dependency_begin ||
        observer.capture_count != descriptor->capture_count ||
        observer.reserved != 0)
      return false;
    if (index < wait->clause_count) {
      uint64_t limbs = (uint64_t{descriptor->result_width} + 63) / 64;
      if (observer.previous_offset != expectedPrevious ||
          limbs > (wait->total_size - expectedPrevious) / 16)
        return false;
      expectedPrevious += limbs * 16;
    } else if (observer.previous_offset != UINT32_MAX ||
               descriptor->result_width != 1) {
      return false;
    }
    for (uint32_t capture = 0; capture != observer.capture_count; ++capture) {
      const talos_rt_observer_capture_abi_v1 &abi =
          descriptor->capture_abi[capture];
      const talos_rt_computed_capture_v1 &value =
          captures[observer.capture_begin + capture];
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF) {
        if (value.payload1 > 2 || value.payload2 != 0 ||
            (value.payload1 == 0 && value.stable_id != 0) ||
            (value.payload1 != 0 && value.stable_id == 0))
          return false;
        if (value.payload1 == 0) {
          talos_rt_stable_handle_v1 decoded;
          if (!talos_rt_stable_handle_decode(value.payload0, &decoded))
            return false;
        }
        continue;
      }
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_MANAGED ||
          abi.kind == TALOS_RT_OBSERVER_CAPTURE_COVERGROUP)
        continue;
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_VALUE) {
        if (value.payload0 != 0 || value.payload1 != 0 || value.payload2 != 0)
          return false;
        continue;
      }
      uint64_t stable = value.stable_id;
      // Runtime-created named events use the disjoint dynamic-event
      // namespace, not the state-handle namespace. They are nevertheless a
      // canonical event capture and the observer evaluator reconstructs the
      // event handle from this exact word. So is the null event, all ones,
      // which never triggers.
      if (abi.kind == TALOS_RT_OBSERVER_CAPTURE_EVENT &&
          (stable == UINT64_MAX ||
           talos_rt_stable_handle_is_dynamic_event(stable)))
        continue;
      talos_rt_stable_handle_v1 decoded;
      if (!talos_rt_stable_handle_decode(stable, &decoded))
        return false;
    }
    bool absentSignal = false;
    for (uint32_t dependency = 0; dependency != observer.dependency_count;
         ++dependency) {
      const talos_rt_computed_dependency_v1 &entry =
          dependencies[observer.dependency_begin + dependency];
      bool isSignal =
          entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL ||
          entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL ||
          entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL_TO_BITS;
      if ((!isSignal && entry.kind != TALOS_RT_OBSERVER_DEPENDENCY_EVENT &&
           entry.kind != TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
           entry.kind != TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF) ||
          entry.width == 0 ||
          ((entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT ||
            entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED) &&
           entry.width != 1))
        return false;
      if (isSignal) {
        if (entry.stable_id == UINT64_MAX) {
          absentSignal = true;
          continue;
        }
        talos_rt_stable_handle_v1 decoded;
        if (!talos_rt_stable_handle_decode(entry.stable_id, &decoded))
          return false;
      } else if (entry.kind == TALOS_RT_OBSERVER_DEPENDENCY_ARGUMENT_REF) {
        if (entry.stable_id < observer.capture_begin ||
            entry.stable_id >=
                uint64_t{observer.capture_begin} + observer.capture_count)
          return false;
        uint32_t localCapture =
            static_cast<uint32_t>(entry.stable_id - observer.capture_begin);
        if (descriptor->capture_abi[localCapture].kind !=
                TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF ||
            descriptor->capture_abi[localCapture].width != entry.width)
          return false;
      }
    }
    // A wait that reports dynamic reads can leave a signal slot dormant
    // when a virtual interface is null (9.4.2.2, 25.9). A fixed list
    // requires a signal for every slot.
    if (absentSignal &&
        !talos::runtime::watchesManagedValues(observer, dependencies))
      return false;
  }
  if (expectedPrevious != wait->total_size)
    return false;
  for (uint32_t index = 0; index != wait->clause_count; ++index) {
    const talos_rt_computed_clause_v1 &clause = clauses[index];
    if (clause.primary_observer != index ||
        clause.edge > TALOS_RT_WAIT_EDGE_BOTH ||
        (clause.flags & ~(TALOS_RT_COMPUTED_CLAUSE_EVENT_PRIMARY |
                          TALOS_RT_COMPUTED_CLAUSE_LEVEL_TRUE |
                          TALOS_RT_COMPUTED_CLAUSE_CONDITION |
                          TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT |
                          TALOS_RT_COMPUTED_CLAUSE_BLOCK_EVENT_PENDING |
                          talos::runtime::kComputedClauseRuntimeState)) != 0 ||
        ((clause.flags & TALOS_RT_COMPUTED_CLAUSE_EVENT_PRIMARY) != 0 &&
         (clause.flags & TALOS_RT_COMPUTED_CLAUSE_LEVEL_TRUE) != 0))
      return false;
    if (clause.condition_observer != TALOS_RT_OBSERVER_CONDITION_NONE) {
      if (clause.condition_observer < wait->clause_count ||
          clause.condition_observer >= wait->observer_count ||
          usedConditions[clause.condition_observer - wait->clause_count])
        return false;
      usedConditions[clause.condition_observer - wait->clause_count] = true;
    }
  }
  for (uint32_t index = wait->clause_count; index != wait->observer_count;
       ++index)
    if (!usedConditions[index - wait->clause_count])
      return false;
  return true;
}
