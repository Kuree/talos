//===- DesignDatabaseState.cpp - Design state access ----------------------===//
//
// Packed design state access: reading, writing, forcing and releasing design
// values and delay cells.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseShared.h"

using namespace talos::runtime::design;

namespace {

uint32_t transitionEdges(bool oldValue, bool oldUnknown, bool newValue,
                         bool newUnknown) {
  if (oldValue == newValue && oldUnknown == newUnknown)
    return 0;
  uint32_t result = TALOS_RT_SIGNAL_CHANGE;
  bool oldZero = !oldUnknown && !oldValue;
  bool oldOne = !oldUnknown && oldValue;
  bool newZero = !newUnknown && !newValue;
  bool newOne = !newUnknown && newValue;
  if ((oldZero && !newZero) || (oldUnknown && newOne))
    result |= TALOS_RT_SIGNAL_POSEDGE;
  if ((oldOne && !newOne) || (oldUnknown && newZero))
    result |= TALOS_RT_SIGNAL_NEGEDGE;
  return result;
}

} // namespace

uint64_t packedMask(uint64_t width) {
  return width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
}

template <typename Plane>
uint64_t loadPackedState(const Plane &plane, uint64_t offset, uint64_t width) {
  size_t word = static_cast<size_t>(offset / 64);
  unsigned shift = static_cast<unsigned>(offset % 64);
  uint64_t result = plane[word] >> shift;
  if (shift != 0 && width > 64 - shift)
    result |= plane[word + 1] << (64 - shift);
  return result & packedMask(width);
}

template <typename Plane>
void storePackedState(Plane &plane, uint64_t offset, uint64_t width,
                      uint64_t value) {
  size_t word = static_cast<size_t>(offset / 64);
  unsigned shift = static_cast<unsigned>(offset % 64);
  uint64_t mask = packedMask(width);
  value &= mask;
  uint64_t lowMask = mask << shift;
  plane[word] = (plane[word] & ~lowMask) | (value << shift);
  if (shift != 0 && width > 64 - shift) {
    unsigned lowBits = 64 - shift;
    uint64_t highMask = mask >> lowBits;
    plane[word + 1] = (plane[word + 1] & ~highMask) | (value >> lowBits);
  }
}

void storePackedBytes(uint8_t *bytes, uint64_t value) {
  for (unsigned byte = 0; byte != 8; ++byte)
    bytes[byte] = static_cast<uint8_t>(value >> (byte * 8));
}

void setPackedByte(uint8_t *bytes, uint64_t bit, bool value) {
  uint8_t mask = static_cast<uint8_t>(1u << (bit % 8));
  if (value)
    bytes[bit / 8] |= mask;
  else
    bytes[bit / 8] &= static_cast<uint8_t>(~mask);
}

// The authoritative planes a read of [stateOffset, stateOffset + width) uses:
// a generated plan's own planes while they are direct and clean for that
// range, else the context's canonical store (both null). Caller holds the
// context mutex.
static void selectCanonicalReadPlanesUnlocked(const talos_rt_context *context,
                                              uint64_t stateOffset,
                                              uint64_t width,
                                              const uint8_t *&valuePlane,
                                              const uint8_t *&unknownPlane) {
  valuePlane = nullptr;
  unknownPlane = nullptr;
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (plan && !context->vpiObservationDemand &&
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) != 0 &&
      !context->nativeScheduleDeoptimized &&
      plan->state_bit_count == context->execution->state_bit_count &&
      plan->state_value && plan->state_unknown) {
    bool dirty = context->nativeScheduleDirtyRootsPresent;
    if (dirty) {
      dirty = false;
      __int128 accessEnd = static_cast<__int128>(stateOffset) + width;
      for (const auto &[id, state] : context->nativeStaticStates)
        if (static_cast<__int128>(state.bitOffset) < accessEnd &&
            static_cast<__int128>(stateOffset) <
                static_cast<__int128>(state.bitOffset) + state.bitWidth &&
            (context->nativeScheduleTransientDirtyRoots.find(id) !=
                 context->nativeScheduleTransientDirtyRoots.end() ||
             context->nativeSchedulePersistentDirtyRoots.find(id) !=
                 context->nativeSchedulePersistentDirtyRoots.end())) {
          dirty = true;
          break;
        }
    }
    if (!dirty) {
      valuePlane = plan->state_value;
      unknownPlane = plan->state_unknown;
    }
  }
}

static talos_rt_status accessStateRange(
    talos_rt_context *context, uint32_t kind, uint64_t stateOffset,
    uint64_t width, bool fourState, uint64_t *value, uint64_t *unknown,
    bool write, bool overrideForce = false,
    DesignWritePropagation propagation = DesignWritePropagation::Notify) {
  uint64_t limbs = (width + 63) / 64;
  const bool notify = propagation == DesignWritePropagation::Notify;
  if (write && !overrideForce && kind == TALOS_RT_DESIGN_RECORD_NET) {
    bool connected = false;
    talos_rt_status status = talos_rt_design_net_is_connected(
        context, stateOffset, stateOffset + width, &connected);
    if (status != TALOS_RT_OK)
      return status;
    // IEEE 1800-2023 38.34: a direct write to a net with drivers or port
    // aliases puts the value on every alias and holds it until a driver of
    // the net changes value.
    if (connected)
      return talos_rt_deposit_design_nets(
          context, stateOffset, width, /*offset=*/0, width,
          reinterpret_cast<const uint8_t *>(value),
          reinterpret_cast<const uint8_t *>(unknown), propagation);
  }
  std::optional<PackedSignalTransitionBuffer> wideTransitions;
  constexpr size_t inlinePublishedBytes = 32;
  std::array<uint8_t, inlinePublishedBytes * 4> inlinePublishedPlanes;
  std::vector<uint8_t> overflowPublishedPlanes;
  uint8_t *publishedPlanes = nullptr;
  if (write && width > 64) {
    if (width > UINT64_MAX - 7 ||
        (width + 7) / 8 > std::numeric_limits<size_t>::max() / 4)
      return TALOS_RT_OUT_OF_RESOURCES;
    TALOS_RT_TRY {
      wideTransitions.emplace(width);
      size_t bytes = static_cast<size_t>((width + 7) / 8);
      if (bytes <= inlinePublishedBytes) {
        std::fill_n(inlinePublishedPlanes.data(), bytes * 4, uint8_t{0});
        publishedPlanes = inlinePublishedPlanes.data();
      } else {
        overflowPublishedPlanes.assign(bytes * 4, 0);
        publishedPlanes = overflowPublishedPlanes.data();
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
  }
  bool stateChanged = false;
  bool runClockCoordinator = false;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint64_t signalBase = UINT64_MAX;
    if (write) {
      signalBase =
          talos_rt_canonical_state_handle_unlocked(context, stateOffset, width);
      if (signalBase == UINT64_MAX)
        return TALOS_RT_INVALID_HANDLE;
      // The change test below and the deposit's whole-root hand-back read
      // the runtime's planes: take the current clean roots first.
      refreshCleanRootsFromGeneratedPlanesUnlocked(context, stateOffset, width);
      if (overrideForce) {
        if (context->forceMask.empty())
          context->forceMask.assign(context->stateValue.size(), 0);
        for (uint64_t bit = stateOffset; bit != stateOffset + width; ++bit)
          context->setForceBits(bit / 64, uint64_t{1} << (bit % 64));
      }
    }
    const uint8_t *canonicalValuePlane = nullptr;
    const uint8_t *canonicalUnknownPlane = nullptr;
    if (!write)
      selectCanonicalReadPlanesUnlocked(context, stateOffset, width,
                                        canonicalValuePlane,
                                        canonicalUnknownPlane);
    if (!write && width <= 64) {
      value[0] = canonicalValuePlane
                     ? loadPackedBytes(canonicalValuePlane, stateOffset, width)
                     : loadPackedState(context->stateValue, stateOffset, width);
      if (unknown)
        unknown[0] = fourState ? (canonicalUnknownPlane
                                      ? loadPackedBytes(canonicalUnknownPlane,
                                                        stateOffset, width)
                                      : loadPackedState(context->stateUnknown,
                                                        stateOffset, width))
                               : 0;
      return TALOS_RT_OK;
    }
    if (write && width <= 64) {
      uint64_t mask = packedMask(width);
      uint64_t oldValue =
          loadPackedState(context->stateValue, stateOffset, width);
      uint64_t oldUnknown =
          loadPackedState(context->stateUnknown, stateOffset, width);
      uint64_t blocked = 0;
      if (!overrideForce) {
        if (!context->forceMask.empty())
          blocked |= loadPackedState(context->forceMask, stateOffset, width);
        if (!context->assignMask.empty())
          blocked |= loadPackedState(context->assignMask, stateOffset, width);
      }
      uint64_t writable = mask & ~blocked;
      uint64_t newValue = (oldValue & ~writable) | (value[0] & writable);
      uint64_t inputUnknown = fourState && unknown ? unknown[0] : 0;
      uint64_t newUnknown =
          (oldUnknown & ~writable) | (inputUnknown & writable);
      uint64_t changed = (oldValue ^ newValue) | (oldUnknown ^ newUnknown);
      if (changed != 0) {
        uint64_t oldZero = ~oldUnknown & ~oldValue & mask;
        uint64_t oldOne = ~oldUnknown & oldValue & mask;
        uint64_t newZero = ~newUnknown & ~newValue & mask;
        uint64_t newOne = ~newUnknown & newValue & mask;
        uint64_t posedge =
            ((oldZero & ~newZero) | (oldUnknown & newOne)) & mask;
        uint64_t negedge = ((oldOne & ~newOne) | (oldUnknown & newZero)) & mask;
        std::array<uint8_t, 8> changedBytes{}, posedgeBytes{}, negedgeBytes{};
        std::array<uint8_t, 8> oldValueBytes{}, oldUnknownBytes{};
        std::array<uint8_t, 8> valueBytes{}, unknownBytes{};
        storePackedBytes(changedBytes.data(), changed);
        storePackedBytes(posedgeBytes.data(), posedge);
        storePackedBytes(negedgeBytes.data(), negedge);
        storePackedBytes(oldValueBytes.data(), oldValue);
        storePackedBytes(oldUnknownBytes.data(), oldUnknown);
        storePackedBytes(valueBytes.data(), newValue);
        storePackedBytes(unknownBytes.data(), newUnknown);
        storePackedState(context->stateValue, stateOffset, width, newValue);
        storePackedState(context->stateUnknown, stateOffset, width, newUnknown);
        talos_rt_sync_native_state_range_unlocked(context, stateOffset, width);
        // Force/release changes the persistent override state and must retain
        // the transactional generic handoff. Only an exact deposit may enter
        // the generated clock coordinator directly.
        bool synchronized =
            !overrideForce && talos_rt_aot_external_deposit_unlocked(
                                  context, signalBase, stateOffset, width);
        if (!synchronized)
          talos_rt_aot_external_write_handle_unlocked(
              context, signalBase, stateOffset, width, overrideForce);
        if (notify) {
          if (!talos_rt_publish_native_signal_transition_unlocked(
                  context, signalBase, width, changedBytes.data(),
                  posedgeBytes.data(), negedgeBytes.data(),
                  oldValueBytes.data(), oldUnknownBytes.data(),
                  valueBytes.data(), unknownBytes.data(), synchronized,
                  overrideForce))
            return context->schedulerStatus;
          runClockCoordinator |=
              synchronized && context->nativeSchedulePlan &&
              context->nativeSchedulePlan->clock_kernel_count != 0;
        } else {
          talos_rt_invalidate_signal_snapshots_unlocked(context, signalBase,
                                                        width);
        }
        stateChanged = true;
      }
    } else {
      size_t publishedBytes = static_cast<size_t>((width + 7) / 8);
      uint8_t *publishedOldValue =
          write ? publishedPlanes : static_cast<uint8_t *>(nullptr);
      uint8_t *publishedOldUnknown = write ? publishedPlanes + publishedBytes
                                           : static_cast<uint8_t *>(nullptr);
      uint8_t *publishedValue = write ? publishedPlanes + publishedBytes * 2
                                      : static_cast<uint8_t *>(nullptr);
      uint8_t *publishedUnknown = write ? publishedPlanes + publishedBytes * 3
                                        : static_cast<uint8_t *>(nullptr);
      for (uint64_t bit = 0; bit != width; ++bit) {
        uint64_t sourceLimb = bit / 64;
        uint64_t sourceMask = uint64_t{1} << (bit % 64);
        uint64_t absolute = stateOffset + bit;
        uint64_t stateMask = uint64_t{1} << (absolute % 64);
        auto stateValue = context->stateValue[absolute / 64];
        auto stateUnknown = context->stateUnknown[absolute / 64];
        if (write) {
          bool oldValue = (stateValue & stateMask) != 0;
          bool oldUnknown = (stateUnknown & stateMask) != 0;
          setPackedByte(publishedOldValue, bit, oldValue);
          setPackedByte(publishedOldUnknown, bit, oldUnknown);
          bool forced = absolute / 64 < context->forceMask.size() &&
                        (context->forceMask[absolute / 64] & stateMask) != 0;
          bool assigned = absolute / 64 < context->assignMask.size() &&
                          (context->assignMask[absolute / 64] & stateMask) != 0;
          if ((forced || assigned) && !overrideForce) {
            setPackedByte(publishedValue, bit, oldValue);
            setPackedByte(publishedUnknown, bit, oldUnknown);
            continue;
          }
          bool newValue = (value[sourceLimb] & sourceMask) != 0;
          bool newUnknown =
              fourState && unknown && (unknown[sourceLimb] & sourceMask) != 0;
          stateValue =
              newValue ? stateValue | stateMask : stateValue & ~stateMask;
          stateUnknown =
              newUnknown ? stateUnknown | stateMask : stateUnknown & ~stateMask;
          uint32_t edges =
              transitionEdges(oldValue, oldUnknown, newValue, newUnknown);
          if (edges != 0) {
            wideTransitions->record(bit, edges);
            stateChanged = true;
          }
          setPackedByte(publishedValue, bit, newValue);
          setPackedByte(publishedUnknown, bit, newUnknown);
        } else {
          bool readValue =
              canonicalValuePlane
                  ? ((canonicalValuePlane[absolute / 8] >> (absolute % 8)) &
                     1) != 0
                  : (stateValue & stateMask) != 0;
          bool readUnknown =
              canonicalUnknownPlane
                  ? ((canonicalUnknownPlane[absolute / 8] >> (absolute % 8)) &
                     1) != 0
                  : (stateUnknown & stateMask) != 0;
          value[sourceLimb] =
              (value[sourceLimb] & ~sourceMask) | (readValue ? sourceMask : 0);
          if (unknown && fourState)
            unknown[sourceLimb] = (unknown[sourceLimb] & ~sourceMask) |
                                  (readUnknown ? sourceMask : 0);
          else if (unknown)
            unknown[sourceLimb] &= ~sourceMask;
        }
      }
      if (write && stateChanged) {
        talos_rt_sync_native_state_range_unlocked(context, stateOffset, width);
        bool synchronized =
            !overrideForce && talos_rt_aot_external_deposit_unlocked(
                                  context, signalBase, stateOffset, width);
        if (!synchronized)
          talos_rt_aot_external_write_handle_unlocked(
              context, signalBase, stateOffset, width, overrideForce);
        if (notify) {
          if (!talos_rt_publish_native_signal_transition_unlocked(
                  context, signalBase, width, wideTransitions->changed(),
                  wideTransitions->posedge(), wideTransitions->negedge(),
                  publishedOldValue, publishedOldUnknown, publishedValue,
                  publishedUnknown, synchronized, overrideForce))
            return context->schedulerStatus;
          runClockCoordinator |=
              synchronized && context->nativeSchedulePlan &&
              context->nativeSchedulePlan->clock_kernel_count != 0;
        } else {
          talos_rt_invalidate_signal_snapshots_unlocked(context, signalBase,
                                                        width);
        }
      }
    }
    // A force still has to protect the range when the value is unchanged.
    if (overrideForce && !stateChanged)
      talos_rt_aot_external_write_handle_unlocked(
          context, signalBase, stateOffset, width, /*persistent=*/true);
  }
  if (!write && width % 64 != 0) {
    uint64_t mask = (uint64_t{1} << (width % 64)) - 1;
    value[limbs - 1] &= mask;
    if (unknown)
      unknown[limbs - 1] &= mask;
  }
  if (write && kind == TALOS_RT_DESIGN_RECORD_DRIVER) {
    talos_rt_status status = talos_rt_resolve_design_drivers(
        context, stateOffset, stateOffset + width);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (write && !overrideForce) {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto *feature = context->exactEvents.get();
    if (feature && !feature->snapshots.empty()) {
      auto flush = feature->snapshotFlush;
      talos_rt_status status = flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
      if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        return status;
      }
    }
  }
  if (runClockCoordinator) {
    talos_rt_status status =
        talos_rt_v1_scheduler_run_clock_coordinator(context);
    if (status != TALOS_RT_OK)
      return status;
  }
  return TALOS_RT_OK;
}

static talos_rt_status accessState(
    talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t *value, uint64_t *unknown, uint64_t bitWidth, bool write,
    DesignWritePropagation propagation = DesignWritePropagation::Notify) {
  if (!context || !value || bitWidth == 0 || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  const Database *database = cachedDatabase(context);
  const uint8_t *record;
  uint32_t kind;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      kind < TALOS_RT_DESIGN_RECORD_STORAGE ||
      (kind > TALOS_RT_DESIGN_RECORD_DRIVER &&
       kind != TALOS_RT_DESIGN_RECORD_PORT))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t capabilities = read32(record + 4);
  if ((capabilities &
       (write ? TALOS_RT_DESIGN_CAP_WRITE : TALOS_RT_DESIGN_CAP_READ)) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  uint64_t stateOffset = read64(record + 80);
  uint64_t width = read64(record + 56);
  if (bitWidth != width || stateOffset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - stateOffset)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *typeRecord = database->data + read64(record + 48);
  bool fourState =
      ((read32(typeRecord + 4) >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  return accessStateRange(context, kind, stateOffset, width, fourState, value,
                          unknown, write, /*overrideForce=*/false, propagation);
}

talos_rt_status talos_rt_read_delay_cell(talos_rt_context *context,
                                         uint64_t stateBit, uint64_t &ticks) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  uint64_t stateBits = context->execution->state_bit_count;
  if (stateBit > stateBits || stateBits - stateBit < 64)
    return TALOS_RT_INVALID_HANDLE;
  ticks = loadPackedState(context->stateValue, stateBit, 64);
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_write_delay_cell(talos_rt_context *context,
                                          uint64_t stateBit, uint64_t ticks) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  uint64_t stateBits = context->execution->state_bit_count;
  if (stateBit > stateBits || stateBits - stateBit < 64)
    return TALOS_RT_INVALID_HANDLE;
  // Only this store writes a cell, so the runtime's planes and the generated
  // ones, which compiled code loads the cell from without a publication
  // guard, always agree: store both.
  storePackedState(context->stateValue, stateBit, 64, ticks);
  storePackedState(context->stateUnknown, stateBit, 64, 0);
  talos_rt_sync_native_state_range_unlocked(context, stateBit, 64);
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_design_state_offset(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t bitOffset, uint64_t *outStateOffset) noexcept {
  if (!context || !context->execution || !outStateOffset)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  const uint8_t *record = nullptr;
  uint32_t kind = 0;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      (kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       kind != TALOS_RT_DESIGN_RECORD_NET &&
       kind != TALOS_RT_DESIGN_RECORD_PORT))
    return TALOS_RT_INVALID_HANDLE;
  const uint64_t width = read64(record + 56);
  const uint64_t stateOffset = read64(record + 80);
  if (bitOffset >= width || stateOffset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - stateOffset)
    return TALOS_RT_INVALID_HANDLE;
  *outStateOffset = stateOffset + bitOffset;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_read_design_slice(talos_rt_context *context,
                                           talos_rt_design_cursor_v1 cursor,
                                           uint64_t bitOffset,
                                           uint64_t bitWidth, uint64_t *value,
                                           uint64_t *unknown) noexcept {
  if (!context || !value || bitWidth == 0 || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  const Database *database = cachedDatabase(context);
  const uint8_t *record = nullptr;
  uint32_t kind = 0;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      kind < TALOS_RT_DESIGN_RECORD_STORAGE ||
      (kind > TALOS_RT_DESIGN_RECORD_DRIVER &&
       kind != TALOS_RT_DESIGN_RECORD_PORT) ||
      (read32(record + 4) & TALOS_RT_DESIGN_CAP_READ) == 0)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t stateOffset = read64(record + 80);
  uint64_t rootWidth = read64(record + 56);
  if (bitOffset > rootWidth || bitWidth > rootWidth - bitOffset ||
      stateOffset > context->execution->state_bit_count ||
      rootWidth > context->execution->state_bit_count - stateOffset)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *typeRecord = database->data + read64(record + 48);
  bool fourState =
      ((read32(typeRecord + 4) >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  uint64_t selectedOffset = stateOffset + bitOffset;

  std::lock_guard<TalosContextMutex> lock(context->mutex);
  const uint8_t *canonicalValuePlane = nullptr;
  const uint8_t *canonicalUnknownPlane = nullptr;
  selectCanonicalReadPlanesUnlocked(context, selectedOffset, bitWidth,
                                    canonicalValuePlane, canonicalUnknownPlane);

  uint64_t limbs = (bitWidth - 1) / 64 + 1;
  for (uint64_t limb = 0; limb != limbs; ++limb) {
    uint64_t width = std::min<uint64_t>(64, bitWidth - limb * 64);
    uint64_t offset = selectedOffset + limb * 64;
    value[limb] = canonicalValuePlane
                      ? loadPackedBytes(canonicalValuePlane, offset, width)
                      : loadPackedState(context->stateValue, offset, width);
    if (unknown)
      unknown[limb] =
          fourState
              ? (canonicalUnknownPlane
                     ? loadPackedBytes(canonicalUnknownPlane, offset, width)
                     : loadPackedState(context->stateUnknown, offset, width))
              : 0;
  }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_design_read(talos_rt_context *context,
                        talos_rt_design_cursor_v1 cursor, uint64_t *value,
                        uint64_t *unknown, uint64_t bitWidth) {
  talos_rt_status status =
      accessState(context, cursor, value, unknown, bitWidth, false);
  if (status != TALOS_RT_OK)
    return status;
  // A driver record reads its contribution slot; native drives leave a mirror
  // driver's slot stale (TALOS_RT_DB_DRIVER_MIRRORS_NET).
  const Database *database = cachedDatabase(context);
  const uint8_t *record;
  uint32_t kind;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      kind != TALOS_RT_DESIGN_RECORD_DRIVER)
    return TALOS_RT_OK;
  return talos_rt_overlay_mirror_driver_read(context, read64(record + 80),
                                             bitWidth, value, unknown);
}

talos_rt_status talos_rt_design_state_location(talos_rt_context *context,
                                               talos_rt_design_cursor_v1 cursor,
                                               uint64_t *stateOffset,
                                               uint64_t *width,
                                               bool *fourState) {
  if (!context || !stateOffset || !width || !fourState || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  const uint8_t *record;
  uint32_t kind;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      (kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       kind != TALOS_RT_DESIGN_RECORD_NET))
    return TALOS_RT_INVALID_HANDLE;
  if ((read32(record + 4) & TALOS_RT_DESIGN_CAP_READ) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  uint64_t offset = read64(record + 80);
  uint64_t bits = read64(record + 56);
  if (bits == 0 || offset > context->execution->state_bit_count ||
      bits > context->execution->state_bit_count - offset)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *typeRecord = database->data + read64(record + 48);
  *stateOffset = offset;
  *width = bits;
  *fourState =
      ((read32(typeRecord + 4) >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_read_state_word(talos_rt_context *context,
                                         uint64_t stateOffset, uint64_t width,
                                         bool fourState, uint64_t *value,
                                         uint64_t *unknown) {
  if (!context || !value || width == 0 || width > 64 || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  if (stateOffset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - stateOffset)
    return TALOS_RT_INVALID_HANDLE;
  ContextTransaction transaction(context);
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  const uint8_t *valuePlane = nullptr;
  const uint8_t *unknownPlane = nullptr;
  selectCanonicalReadPlanesUnlocked(context, stateOffset, width, valuePlane,
                                    unknownPlane);
  *value = valuePlane
               ? loadPackedBytes(valuePlane, stateOffset, width)
               : loadPackedState(context->stateValue, stateOffset, width);
  if (unknown)
    *unknown =
        fourState
            ? (unknownPlane
                   ? loadPackedBytes(unknownPlane, stateOffset, width)
                   : loadPackedState(context->stateUnknown, stateOffset, width))
            : 0;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_design_write(
    talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    const uint64_t *value, const uint64_t *unknown, uint64_t bitWidth) {
  return talos_rt_write_design_value(context, cursor, value, unknown, bitWidth,
                                     DesignWritePropagation::Notify);
}

talos_rt_status talos_rt_write_design_value(
    talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    const uint64_t *value, const uint64_t *unknown, uint64_t bitWidth,
    DesignWritePropagation propagation) {
  // A bulk VPI put may suppress fanout while still updating authoritative
  // state and its native mirrors (lrm-2023.txt:73865–73871).
  return accessState(context, cursor, const_cast<uint64_t *>(value),
                     const_cast<uint64_t *>(unknown), bitWidth, /*write=*/true,
                     propagation);
}

talos_rt_status talos_rt_write_design_string(talos_rt_context *context,
                                             talos_rt_design_cursor_v1 cursor,
                                             uint64_t bitOffset,
                                             talos_rt_string_v1 value) {
  constexpr uint64_t width = sizeof(value) * 8;
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  const Database *database = cachedDatabase(context);
  const uint8_t *record = nullptr;
  uint32_t kind = 0;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      kind != TALOS_RT_DESIGN_RECORD_STORAGE ||
      (read32(record + 4) & TALOS_RT_DESIGN_CAP_WRITE) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  uint64_t rootWidth = read64(record + 56);
  if (bitOffset > rootWidth || width > rootWidth - bitOffset)
    return TALOS_RT_INVALID_HANDLE;

  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    uint64_t stateOffset = read64(record + 80) + bitOffset;
    uint64_t handle =
        talos_rt_canonical_state_handle_unlocked(context, stateOffset, width);
    if (handle == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    refreshCleanRootsFromGeneratedPlanesUnlocked(context, stateOffset, width);
    talos_rt_aot_external_write_handle_unlocked(context, handle, stateOffset,
                                                width, false);
    if (context->schedulerStatus != TALOS_RT_OK)
      return context->schedulerStatus;
    uint64_t stateBits = context->execution->state_bit_count;
    uint8_t *plane =
        context->nativeStateValue && context->nativeStateBitCount >= stateBits
            ? context->nativeStateValue
            : reinterpret_cast<uint8_t *>(context->stateValue.data());
    // HDL assignments through a string ref already store a managed word
    // and publish a transition only when the string contents change.
    talos_rt_status status = talos_rt_v1_argument_ref_store(
        context, plane, nullptr, stateBits, nullptr, handle, /*managed=*/0,
        width, sizeof(value), /*four_state=*/0, TALOS_RT_ARGUMENT_VALUE_STRING,
        &value, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    auto *feature = context->exactEvents.get();
    if (feature && !feature->snapshots.empty()) {
      auto flush = feature->snapshotFlush;
      status = flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
      if (status != TALOS_RT_OK)
        context->schedulerStatus = status;
    }
    return context->schedulerStatus;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

// The operation has replaced or removed this range's procedural force.
// Detach its old RHS writer so a subsequent RHS change cannot restore it.
static talos_rt_status finishDesignOverride(talos_rt_context *context,
                                            uint32_t kind, uint64_t offset,
                                            uint64_t width) {
  TALOS_RT_TRY {
    std::vector<uint64_t> retiredOwners;
    {
      ContextMutexLock lock(context);
      if (!context->dynamicForceOwners.empty()) {
        retiredOwners.reserve(
            std::min<uint64_t>(width, context->dynamicForceOwners.size()));
        if (kind == TALOS_RT_DESIGN_RECORD_NET) {
          for (uint64_t bit = offset; bit != offset + width; ++bit) {
            const uint64_t canonical =
                talos_rt_canonical_net_bit_unlocked(context, bit);
            talos_rt_release_override_range_unlocked(
                context, canonical, 1, /*assign=*/false, retiredOwners);
          }
        } else {
          talos_rt_release_override_range_unlocked(
              context, offset, width, /*assign=*/false, retiredOwners);
        }
      }
      if (context->schedulerStatus != TALOS_RT_OK)
        return context->schedulerStatus;
      auto *feature = context->exactEvents.get();
      if (feature && !feature->snapshots.empty()) {
        auto flush = feature->snapshotFlush;
        auto status = flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
        if (status != TALOS_RT_OK) {
          context->schedulerStatus = status;
          return status;
        }
      }
    }
    return talos_rt_retire_override_owners(context, std::move(retiredOwners));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

static talos_rt_status
forceDesignState(talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
                 uint64_t bitOffset, uint64_t bitWidth, const uint64_t *value,
                 const uint64_t *unknown, bool requireWholeObject) {
  if (!context || !context->execution || !value || !bitWidth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  const Database *database = cachedDatabase(context);
  const uint8_t *record;
  uint32_t kind;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      (kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       kind != TALOS_RT_DESIGN_RECORD_NET) ||
      (read32(record + 4) & TALOS_RT_DESIGN_CAP_WRITE) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  const uint64_t rootWidth = read64(record + 56);
  if (requireWholeObject && bitWidth != rootWidth)
    return TALOS_RT_PERMISSION_DENIED;
  const uint64_t rootOffset = read64(record + 80);
  if (bitOffset > rootWidth || bitWidth > rootWidth - bitOffset ||
      rootOffset > context->execution->state_bit_count ||
      rootWidth > context->execution->state_bit_count - rootOffset)
    return TALOS_RT_INVALID_HANDLE;

  const uint64_t stateOffset = rootOffset + bitOffset;
  TALOS_RT_TRY {
    talos_rt_status status;
    if (kind == TALOS_RT_DESIGN_RECORD_NET) {
      status = talos_rt_force_design_nets(
          context, stateOffset, bitWidth,
          reinterpret_cast<const uint8_t *>(value),
          reinterpret_cast<const uint8_t *>(unknown));
    } else {
      const uint8_t *typeRecord = database->data + read64(record + 48);
      bool fourState =
          ((read32(typeRecord + 4) >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
      status = accessStateRange(context, kind, stateOffset, bitWidth, fourState,
                                const_cast<uint64_t *>(value),
                                const_cast<uint64_t *>(unknown),
                                /*write=*/true, /*overrideForce=*/true);
    }
    if (status != TALOS_RT_OK)
      return status;
    return finishDesignOverride(context, kind, stateOffset, bitWidth);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status talos_rt_v1_design_force(
    talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    const uint64_t *value, const uint64_t *unknown, uint64_t bitWidth) {
  return forceDesignState(context, cursor, 0, bitWidth, value, unknown,
                          /*requireWholeObject=*/true);
}

talos_rt_status talos_rt_force_design_slice(talos_rt_context *context,
                                            talos_rt_design_cursor_v1 cursor,
                                            uint64_t bitOffset,
                                            uint64_t bitWidth,
                                            const uint64_t *value,
                                            const uint64_t *unknown) {
  return forceDesignState(context, cursor, bitOffset, bitWidth, value, unknown,
                          /*requireWholeObject=*/false);
}

static talos_rt_status
releaseDesignState(talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
                   uint64_t bitOffset, std::optional<uint64_t> selectionWidth) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  const Database *database = cachedDatabase(context);
  const uint8_t *record;
  uint32_t kind;
  if (!database || !getRecord(*database, cursor.offset, record, kind) ||
      (kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       kind != TALOS_RT_DESIGN_RECORD_NET) ||
      (read32(record + 4) & TALOS_RT_DESIGN_CAP_WRITE) == 0)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t stateOffset = read64(record + 80);
  const uint64_t rootWidth = read64(record + 56);
  const uint64_t bitWidth = selectionWidth.value_or(rootWidth);
  if (!bitWidth || bitOffset > rootWidth || bitWidth > rootWidth - bitOffset ||
      stateOffset > context->execution->state_bit_count ||
      rootWidth > context->execution->state_bit_count - stateOffset)
    return TALOS_RT_INVALID_HANDLE;
  stateOffset += bitOffset;
  if (kind == TALOS_RT_DESIGN_RECORD_NET) {
    talos_rt_status status =
        talos_rt_release_design_nets(context, stateOffset, bitWidth);
    if (status != TALOS_RT_OK)
      return status;
    return finishDesignOverride(context, kind, stateOffset, bitWidth);
  }
  if (bitWidth > UINT64_MAX - 7)
    return TALOS_RT_OUT_OF_RESOURCES;
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (byteCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  std::vector<uint8_t> oldValue, oldUnknown, newValue, newUnknown;
  TALOS_RT_TRY {
    oldValue.assign(static_cast<size_t>(byteCount), 0);
    oldUnknown.assign(static_cast<size_t>(byteCount), 0);
    newValue.assign(static_cast<size_t>(byteCount), 0);
    newUnknown.assign(static_cast<size_t>(byteCount), 0);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  uint64_t signalBase = UINT64_MAX;
  bool stateChanged = false;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    signalBase = talos_rt_canonical_state_handle_unlocked(context, stateOffset,
                                                          bitWidth);
    if (signalBase == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    for (uint64_t bit = 0; bit != bitWidth; ++bit) {
      uint64_t absolute = stateOffset + bit;
      uint64_t limb = absolute / 64;
      uint64_t mask = uint64_t{1} << (absolute % 64);
      if (limb < context->forceMask.size())
        context->clearForceBits(limb, mask);
      bool assigned = limb < context->assignMask.size() &&
                      (context->assignMask[limb] & mask) != 0;
      bool retained = limb < context->continuousMask.size() &&
                      (context->continuousMask[limb] & mask) != 0;
      bool oldValueBit = (context->stateValue[limb] & mask) != 0;
      bool oldUnknownBit = (context->stateUnknown[limb] & mask) != 0;
      bool newValueBit = oldValueBit;
      bool newUnknownBit = oldUnknownBit;
      if (assigned || retained) {
        newValueBit = assigned ? (context->assignValue[limb] & mask) != 0
                               : (context->continuousValue[limb] & mask) != 0;
        newUnknownBit = assigned
                            ? (context->assignUnknown[limb] & mask) != 0
                            : (context->continuousUnknown[limb] & mask) != 0;
        context->stateValue[limb] = newValueBit
                                        ? context->stateValue[limb] | mask
                                        : context->stateValue[limb] & ~mask;
        context->stateUnknown[limb] = newUnknownBit
                                          ? context->stateUnknown[limb] | mask
                                          : context->stateUnknown[limb] & ~mask;
        uint32_t edges = transitionEdges(oldValueBit, oldUnknownBit,
                                         newValueBit, newUnknownBit);
        stateChanged |= edges != 0;
      }
      setPackedByte(oldValue.data(), bit, oldValueBit);
      setPackedByte(oldUnknown.data(), bit, oldUnknownBit);
      setPackedByte(newValue.data(), bit, newValueBit);
      setPackedByte(newUnknown.data(), bit, newUnknownBit);
    }
    if (stateChanged)
      talos_rt_aot_external_write_unlocked(context);
    // Generic native fragments may resume direct addressing as soon as the
    // release guard is refreshed. Materialize the released continuous/assign
    // value in their bound planes before that boundary or any observer runs.
    talos_rt_sync_native_state_range_unlocked(context, stateOffset, bitWidth);
    talos_rt_aot_release_range_unlocked(context, stateOffset, bitWidth);
  }
  // A procedural variable retains the forced value. Continuously driven
  // storage and nets immediately reveal their retained driver state.
  if (stateChanged)
    publishOverrideTransition(context, signalBase, bitWidth, oldValue.data(),
                              oldUnknown.data(), newValue.data(),
                              newUnknown.data());
  return finishDesignOverride(context, kind, stateOffset, bitWidth);
}

extern "C" talos_rt_status
talos_rt_v1_design_release(talos_rt_context *context,
                           talos_rt_design_cursor_v1 cursor) {
  return releaseDesignState(context, cursor, 0, std::nullopt);
}

talos_rt_status talos_rt_release_design_slice(talos_rt_context *context,
                                              talos_rt_design_cursor_v1 cursor,
                                              uint64_t bitOffset,
                                              uint64_t bitWidth) {
  return releaseDesignState(context, cursor, bitOffset, bitWidth);
}
