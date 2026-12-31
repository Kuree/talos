//===- DesignBytecodeIntrinsics.cpp - Runtime service dispatch ----------===//

#define TALOS_RT_BYTECODE_DISPATCHER 1
#include "DesignBytecodeEvents.h"
#include "DesignBytecodeExecution.h"
#include "DesignBytecodeNets.h"
#include "OwnerRevocation.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"
#include "SlotConvergence.h"
#include "VPIValueChange.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/StrengthResolution.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <vector>

decltype(&talos_rt_v1_dpi_open_array_aggregate_pack)
    designBytecodeDpiOpenAggregatePack = nullptr;
decltype(&talos_rt_v1_dpi_open_array_aggregate_unpack)
    designBytecodeDpiOpenAggregateUnpack = nullptr;
decltype(&talos_rt_v1_dpi_aggregate_pack) designBytecodeDpiAggregatePack =
    nullptr;
decltype(&talos_rt_v1_dpi_aggregate_unpack) designBytecodeDpiAggregateUnpack =
    nullptr;
decltype(&talos_rt_v1_dpi_open_array_aggregate_roots_push)
    designBytecodeDpiOpenAggregateRootsPush = nullptr;
decltype(&talos_rt_v1_dpi_aggregate_roots_pop)
    designBytecodeDpiAggregateRootsPop = nullptr;
decltype(&talos_rt_v1_dpi_open_array_prepare_recursive)
    designBytecodeDpiOpenPrepareRecursive = nullptr;
decltype(&talos_rt_v1_dpi_open_array_finish_recursive)
    designBytecodeDpiOpenFinishRecursive = nullptr;

namespace talos::designbytecode {

struct ByteSpan {
  const uint8_t *data = nullptr;
  uint64_t size = 0;
};

std::optional<ByteSpan> readByteSpan(const Image &image, const Frame &frame,
                                     uint32_t reg) {
  if (!validRegister(frame.function, reg))
    return std::nullopt;
  Layout layout = layoutAt(image, frame.function, reg);
  if (layout.kind != TALOS_RT_DBREG_BYTES || layout.size != 16)
    return std::nullopt;
  uint64_t offset = read64(frame.data + layout.offset);
  uint64_t size = read64(frame.data + layout.offset + 8);
  if (offset > image.constantSize || size > image.constantSize - offset)
    return std::nullopt;
  return ByteSpan{image.data + image.constants + offset, size};
}

bool writeScalar(const Image &image, Frame &frame, uint32_t reg,
                 uint64_t value) {
  if (!validRegister(frame.function, reg))
    return false;
  Layout layout = layoutAt(image, frame.function, reg);
  if ((layout.kind != TALOS_RT_DBREG_BITS &&
       layout.kind != TALOS_RT_DBREG_LOGIC) ||
      layout.width > 64)
    return false;
  value &= finalMask(layout.width);
  std::memcpy(frame.data + layout.offset, &value,
              static_cast<size_t>(std::min<uint64_t>(layout.size, 8)));
  if (layout.kind == TALOS_RT_DBREG_LOGIC)
    std::memset(frame.data + layout.offset + 8, 0, 8);
  return true;
}

uint64_t extractScalarBits(const LimbVector &plane, uint64_t first,
                           uint64_t width) {
  size_t word = static_cast<size_t>(first / 64);
  unsigned shift = static_cast<unsigned>(first % 64);
  uint64_t result = plane[word] >> shift;
  if (shift != 0 && word + 1 < plane.size())
    result |= plane[word + 1] << (64 - shift);
  return result & finalMask(width);
}

bool packBytes(const Image &image, Frame &frame, uint32_t reg,
               const uint8_t *data, uint64_t size, bool highAlignment) {
  if (!validRegister(frame.function, reg))
    return false;
  Layout layout = layoutAt(image, frame.function, reg);
  if (layout.kind != TALOS_RT_DBREG_BITS && layout.kind != TALOS_RT_DBREG_LOGIC)
    return false;
  uint64_t capacity = (uint64_t{layout.width} + 7) / 8;
  uint64_t count = std::min(size, capacity);
  Logic result{layout.width, layout.kind == TALOS_RT_DBREG_LOGIC,
               LimbVector(limbCount(layout.width)),
               LimbVector(limbCount(layout.width))};
  for (uint64_t index = 0; index != count; ++index) {
    uint64_t byte = highAlignment ? capacity - 1 - index : count - 1 - index;
    for (unsigned bitIndex = 0; bitIndex != 8; ++bitIndex) {
      uint64_t destination = byte * 8 + bitIndex;
      if (destination < layout.width)
        setBit(result.value, destination,
               (data[index] & (uint8_t{1} << bitIndex)) != 0);
    }
  }
  writeLogic(frame.data, layout, result);
  return true;
}

/// The bytes of a value in its register: a shortreal holds four, and everything
/// else whole 64-bit limbs per plane.
static uint64_t managedScratchPlaneSize(const Layout &layout) {
  return layout.kind == TALOS_RT_DBREG_REAL32
             ? sizeof(float)
             : ((uint64_t{layout.width} + 63) / 64) * 8;
}

/// The word that storage holds for the event in a register. A register names an
/// event by a descriptor; a variable, member or element holds its stable id.
static bool readEventWord(const uint8_t *frame, const Layout &layout,
                          uint64_t &word) {
  uint32_t kind = 0;
  std::memcpy(&kind, frame + layout.offset, sizeof(kind));
  return layout.kind == TALOS_RT_DBREG_HANDLE &&
         (layout.flags & TALOS_RT_DBREG_EVENT) && layout.width == 256 &&
         layout.size == 32 &&
         (kind & ~kAutomaticHandleKind) == TALOS_RT_DESCRIPTOR_EVENT &&
         encodeCanonicalHandle(frame + layout.offset, word);
}

/// The state planes a reference path, a queued NBA or a driver transaction
/// captures. The path designates the variable itself for as long as it lives,
/// also while its task waits (IEEE 1800-2023 13.5.2), and the update commits
/// in a later region or time slot (4.5, 10.4.2). Bound generated planes keep
/// one address for the whole run and hold the current value of every clean
/// root. The runtime's own copy can be a separate buffer, for example while a
/// VPI observer is registered, and rejoining the generated planes frees it
/// (CanonicalPlane::bind). A capture made in between must not keep that
/// address.
static std::pair<uint8_t *, uint8_t *>
referenceStatePlanes(talos_rt_context *context, uint64_t stateBitCount) {
  uint8_t *value =
      context->stateValue.empty()
          ? nullptr
          : reinterpret_cast<uint8_t *>(context->stateValue.data());
  uint8_t *unknown =
      context->stateUnknown.empty()
          ? nullptr
          : reinterpret_cast<uint8_t *>(context->stateUnknown.data());
  if (value && context->nativeStateValue &&
      context->nativeStateBitCount >= stateBitCount &&
      (context->nativeStateUnknown || context->twoState())) {
    value = context->nativeStateValue;
    if (context->nativeStateUnknown)
      unknown = context->nativeStateUnknown;
  }
  return {value, unknown};
}

/// A driver handle register's fields: the descriptor kind, the object base
/// (a stable handle), and the selected bit range.
struct DriverHandle {
  uint32_t kind = 0;
  uint64_t objectBase = 0;
  int64_t start = kInvalidHandleStart;
  int64_t end = 0;
};

static DriverHandle readDriverHandle(const uint8_t *address) {
  DriverHandle handle;
  std::memcpy(&handle.kind, address, 4);
  std::memcpy(&handle.objectBase, address + 8, 8);
  std::memcpy(&handle.start, address + 16, 8);
  std::memcpy(&handle.end, address + 24, 8);
  return handle;
}

/// The part of a driver that a drive of `width` bits through `handle`
/// selects: the stable handle of its first bit, and the first and last value
/// bits it takes. `suppressed` marks a selection outside the driver.
struct DriverSelection {
  uint64_t stable = UINT64_MAX;
  int64_t first = 0;
  int64_t last = 0;
  bool suppressed = false;
};

static std::optional<DriverSelection> selectDriver(const DriverHandle &handle,
                                                   uint64_t width) {
  uint32_t staticID = 0;
  int64_t begin = 0;
  if (handle.kind != TALOS_RT_DESCRIPTOR_DRIVER ||
      !decodeStaticHandle(handle.objectBase, staticID, begin) ||
      begin > handle.end)
    return std::nullopt;
  if (handle.start == kInvalidHandleStart)
    return DriverSelection{UINT64_MAX, 0, 0, true};
  int64_t first = handle.start < begin ? begin - handle.start : 0;
  int64_t last = static_cast<int64_t>(width);
  if (handle.start > handle.end || handle.end - handle.start < last)
    last = handle.end - handle.start;
  if (first >= last)
    return DriverSelection{UINT64_MAX, first, last, true};
  uint64_t stable = encodeStaticHandle(staticID, handle.start + first);
  if (stable == UINT64_MAX)
    return std::nullopt;
  return DriverSelection{stable, first, last, false};
}

/// The selected bits of `source`, packed into value and unknown bytes.
struct PackedPlanes {
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
};

static PackedPlanes packSelection(const Logic &source,
                                  const DriverSelection &selection) {
  uint64_t width = static_cast<uint64_t>(selection.last - selection.first);
  uint64_t bytes = (width + 7) / 8;
  PackedPlanes planes{std::vector<uint8_t>(static_cast<size_t>(bytes), 0),
                      std::vector<uint8_t>(static_cast<size_t>(bytes), 0)};
  for (uint64_t bitIndex = 0; bitIndex != width; ++bitIndex) {
    uint64_t sourceBit = static_cast<uint64_t>(selection.first) + bitIndex;
    uint8_t mask = static_cast<uint8_t>(1u << (bitIndex % 8));
    if (bit(source.value, sourceBit))
      planes.value[bitIndex / 8] |= mask;
    if (source.fourState && bit(source.unknown, sourceBit))
      planes.unknown[bitIndex / 8] |= mask;
  }
  return planes;
}

/// Schedule `value` on the driver `handle` addresses after the rise, fall or
/// turn-off delay of its transition (IEEE 1800-2023 28.16). The scheduler
/// treats a pending transaction of the same site as 10.3.3 does.
static talos_rt_status
scheduleInertialDrive(talos_rt_context *context, const Logic &value,
                      const uint8_t *handle,
                      const std::array<uint64_t, 3> &delays, uint64_t codeUnit,
                      uint32_t component, uint32_t flags) {
  auto [valuePlane, unknownPlane] =
      referenceStatePlanes(context, context->execution->state_bit_count);
  std::optional<DriverSelection> selection =
      selectDriver(readDriverHandle(handle), value.width);
  if (!selection)
    return TALOS_RT_INVALID_HANDLE;
  if (selection->suppressed)
    return talos_rt_v1_scheduler_inertial_driver(
        context, valuePlane, unknownPlane, context->execution->state_bit_count,
        UINT64_MAX, value.width, codeUnit, component, flags, delays[0],
        delays[1], delays[2], nullptr, nullptr);
  PackedPlanes planes = packSelection(value, *selection);
  return talos_rt_v1_scheduler_inertial_driver(
      context, valuePlane, unknownPlane, context->execution->state_bit_count,
      selection->stable,
      static_cast<uint64_t>(selection->last - selection->first), codeUnit,
      component, flags, delays[0], delays[1], delays[2], planes.value.data(),
      planes.unknown.data());
}

/// Schedule the two polarity banks of a conditional primitive's output as one
/// strength pair, with the delay of the logical `transition` (IEEE 1800-2023
/// 28.6, 28.16).
static talos_rt_status
scheduleInertialStrengthPair(talos_rt_context *context, const Logic &low,
                             const uint8_t *lowHandle, const Logic &high,
                             const uint8_t *highHandle, const Logic &transition,
                             const std::array<uint64_t, 3> &delays,
                             uint64_t codeUnit, uint32_t component) {
  auto [valuePlane, unknownPlane] =
      referenceStatePlanes(context, context->execution->state_bit_count);
  std::optional<DriverSelection> lowSelection =
      selectDriver(readDriverHandle(lowHandle), low.width);
  std::optional<DriverSelection> highSelection =
      selectDriver(readDriverHandle(highHandle), low.width);
  if (!lowSelection || !highSelection)
    return TALOS_RT_INVALID_HANDLE;
  if (lowSelection->first != highSelection->first ||
      lowSelection->last != highSelection->last ||
      lowSelection->suppressed != highSelection->suppressed)
    return TALOS_RT_INVALID_HANDLE;
  if (lowSelection->suppressed)
    return talos_rt_v1_scheduler_inertial_driver_strength_pair(
        context, valuePlane, unknownPlane, context->execution->state_bit_count,
        UINT64_MAX, UINT64_MAX, low.width, codeUnit, component, delays[0],
        delays[1], delays[2], nullptr, nullptr, nullptr, nullptr, nullptr,
        nullptr);
  PackedPlanes lowPlanes = packSelection(low, *lowSelection);
  PackedPlanes highPlanes = packSelection(high, *lowSelection);
  PackedPlanes transitionPlanes = packSelection(transition, *lowSelection);
  return talos_rt_v1_scheduler_inertial_driver_strength_pair(
      context, valuePlane, unknownPlane, context->execution->state_bit_count,
      lowSelection->stable, highSelection->stable,
      static_cast<uint64_t>(lowSelection->last - lowSelection->first), codeUnit,
      component, delays[0], delays[1], delays[2], lowPlanes.value.data(),
      lowPlanes.unknown.data(), highPlanes.value.data(),
      highPlanes.unknown.data(), transitionPlanes.value.data(),
      transitionPlanes.unknown.data());
}

/// The logical value of a conditional primitive's output from its polarity
/// banks. Each bank releases at high impedance, including a known bit
/// whose declared strength is highz. L and H take the delay to X
/// (IEEE 1800-2023 28.6, 28.16).
static Logic strengthPairTransition(const Logic &low, const Logic &high) {
  Logic transition = allX(low.width);
  for (uint64_t index = 0; index != low.width; ++index) {
    auto symbol = runtime::strengthPairValue(
        {bit(low.value, index), bit(low.unknown, index)},
        {bit(high.value, index), bit(high.unknown, index)});
    setBit(transition.value, index, symbol.value);
    setBit(transition.unknown, index, symbol.unknown);
  }
  return transition;
}

talos_rt_status driveVPIGateSite(talos_rt_context *context, const Logic &value,
                                 const uint8_t *handleBytes, uint16_t flags,
                                 uint64_t siteIndex, bool &scheduled) {
  scheduled = false;
  VPIGateDelayState &gates = *context->vpiGateDelays;
  DriverHandle handle = readDriverHandle(handleBytes);
  uint32_t staticID = 0;
  int64_t begin = 0;
  if (!context->execution || siteIndex >= context->vpiGateSiteCount ||
      handle.kind != TALOS_RT_DESCRIPTOR_DRIVER ||
      !decodeStaticHandle(handle.objectBase, staticID, begin) || begin < 0)
    return TALOS_RT_INVALID_HANDLE;
  const uint64_t *site =
      context->vpiGateSites + siteIndex * TALOS_RT_VPI_GATE_SITE_WORDS;
  uint64_t codeUnit = site[2];
  auto component = static_cast<uint32_t>(site[3]);
  std::array<uint64_t, 3> delays{};
  bool idle = true;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    // The handle addresses part of the site's driver: a select narrows the
    // object's first bit, `begin`, within its static root.
    const NativeStaticState *root = findNativeStaticState(context, staticID);
    if (!root)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t driverBit = root->bitOffset + static_cast<uint64_t>(begin);
    if (driverBit < site[0] || driverBit - site[0] >= site[1])
      return TALOS_RT_INVALID_HANDLE;
    if (auto found = gates.delays.find(codeUnit); found != gates.delays.end())
      delays = found->second;
    idle = delays == std::array<uint64_t, 3>{} &&
           !context->inertialDriverPending.count(
               InertialDriverSite{codeUnit, component});
  }
  VPIGateDelayState::LowBank &stash = gates.lowBank;
  if (flags & TALOS_RT_DB_STORE_STATE_VPI_GATE_HIGH_BANK) {
    // The low bank of this output was offered first: both banks take one
    // path, since nothing between the two drives changes the gate's delays
    // or its pending transition.
    if (!stash.pending)
      return idle ? TALOS_RT_OK : TALOS_RT_INVALID_LIFECYCLE;
    stash.pending = false;
    if (stash.codeUnit != codeUnit || stash.component != component)
      return TALOS_RT_INVALID_LIFECYCLE;
    Logic low{static_cast<uint32_t>(stash.width), stash.fourState,
              LimbVector(stash.value.size()), LimbVector(stash.unknown.size())};
    std::copy(stash.value.begin(), stash.value.end(), low.value.begin());
    std::copy(stash.unknown.begin(), stash.unknown.end(), low.unknown.begin());
    scheduled = true;
    ++gates.siteStores;
    return scheduleInertialStrengthPair(
        context, low, stash.handle.data(), value, handleBytes,
        strengthPairTransition(low, value), delays, codeUnit, component);
  }
  if (idle)
    return TALOS_RT_OK;
  if (stash.pending)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Writable VPI keeps the driver's own slot (MarkContributionMirrors).
  // The inertial comparison reads it from the issuing state planes.
  scheduled = true;
  ++gates.siteStores;
  if (flags & TALOS_RT_DB_STORE_STATE_VPI_GATE_LOW_BANK) {
    stash.pending = true;
    stash.codeUnit = codeUnit;
    stash.component = component;
    std::memcpy(stash.handle.data(), handleBytes, stash.handle.size());
    stash.width = value.width;
    stash.fourState = value.fourState;
    stash.value.assign(value.value.begin(), value.value.end());
    stash.unknown.assign(value.unknown.begin(), value.unknown.end());
    return TALOS_RT_OK;
  }
  return scheduleInertialDrive(context, value, handleBytes, delays, codeUnit,
                               static_cast<uint32_t>(component), 0);
}

// IEEE 1800-2023 9.6.2, 9.7: whether a disable the running design task made
// ended that task, a fork child of the disabled task or block; it terminates
// as a kill in its body does.
static bool disableKilledCurrent(talos_rt_context *context) {
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  uint64_t current = context->activeLogicalProcessToken;
  return current != 0 && context->killedDesignTasks.count(current) != 0;
}

static talos_rt_status scheduleContinuousUpdate(const Image &image,
                                                Frame &frame,
                                                talos_rt_context *context,
                                                const IntrinsicSite &site) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  auto input = [&](uint32_t i) {
    return operandAt(image, site.firstOperand + i).second;
  };
  auto scalar = [&](uint32_t i) { return readScalar(image, frame, input(i)); };
  auto codeUnit = scalar(0), component = scalar(1), delay = scalar(2);
  if (!codeUnit || !component || *component > UINT32_MAX || !delay)
    return TALOS_RT_INVALID_BYTECODE;
  // Validation separates target triples from the comparison-only tail.
  talos_rt_continuous_leaf_v1 single;
  std::vector<talos_rt_continuous_leaf_v1> multiple;
  bool one = site.inputCount == 6;
  if (!one)
    multiple.reserve((site.inputCount - 3) / 3);
  for (uint32_t i = 3; i < site.inputCount;) {
    Layout value = layoutAt(image, frame.function, input(i++));
    uint64_t stable = UINT64_MAX;
    uint32_t flags;
    if (value.kind == TALOS_RT_DBREG_HANDLE) {
      auto handle = readDriverHandle(frame.data + value.offset);
      value = layoutAt(image, frame.function, input(i++));
      auto encoded = scalar(i++);
      if (!encoded || *encoded > UINT32_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      flags = static_cast<uint32_t>(*encoded);
      uint32_t id;
      int64_t begin;
      bool driver = flags & TALOS_RT_CONTINUOUS_DRIVER;
      if (handle.kind != (driver ? TALOS_RT_DESCRIPTOR_DRIVER
                                 : TALOS_RT_DESCRIPTOR_STORAGE) ||
          !decodeStaticHandle(handle.objectBase, id, begin) ||
          handle.start < begin || handle.start > handle.end ||
          handle.end - handle.start < static_cast<int64_t>(value.width))
        return TALOS_RT_INVALID_HANDLE;
      stable = encodeStaticHandle(id, handle.start);
      if (stable == UINT64_MAX)
        return TALOS_RT_INVALID_HANDLE;
    } else {
      flags = value.kind == TALOS_RT_DBREG_REAL32
                  ? TALOS_RT_INERTIAL_DRIVER_REAL32
              : value.kind == TALOS_RT_DBREG_REAL64
                  ? TALOS_RT_INERTIAL_DRIVER_REAL64
                  : 0;
    }
    const uint8_t *data = frame.data + value.offset;
    const uint8_t *unknown =
        value.kind == TALOS_RT_DBREG_LOGIC
            ? data + limbCount(value.width) * sizeof(uint64_t)
            : nullptr;
    auto &leaf = one ? single : multiple.emplace_back();
    leaf = {stable, value.width, flags, data, unknown};
  }
  auto [value, unknown] =
      referenceStatePlanes(context, context->execution->state_bit_count);
  return talos_rt_v1_scheduler_continuous_update(
      context, value, unknown, context->execution->state_bit_count, *codeUnit,
      *component, functionHomeRegion(frame.function), *delay,
      one ? &single : multiple.data(), one ? 1 : multiple.size());
}

// Out-of-line real-aggregate NBA enqueue so the hot integer NBA/STATIC_NBA
// switch arm retains minimal stack frame and register pressure.
[[gnu::noinline]] static talos_rt_status
invokeRealAggregateNBA(const Image &image, Frame &frame,
                       talos_rt_context *context, const IntrinsicSite &site,
                       uint32_t siteIndex) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  auto inputRegister = [&](uint32_t index) {
    return operandAt(image, site.firstOperand + index).second;
  };
  auto scalar = [&](uint32_t index) -> std::optional<uint64_t> {
    uint32_t reg = inputRegister(index);
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind == TALOS_RT_DBREG_BITS && layout.size >= 8) {
      uint64_t v = 0;
      std::memcpy(&v, frame.data + layout.offset, 8);
      return v;
    }
    return readScalar(image, frame, reg);
  };
  Layout destination = layoutAt(image, frame.function, inputRegister(1));
  uint32_t kind = 0;
  int64_t begin = 0, start = kInvalidHandleStart, end = 0;
  const uint8_t *address = frame.data + destination.offset;
  std::memcpy(&kind, address, 4);
  std::memcpy(&start, address + 16, 8);
  std::memcpy(&end, address + 24, 8);
  bool automatic = (kind & kAutomaticHandleKind) != 0;
  uint32_t descriptorKind = kind & ~kAutomaticHandleKind;
  uint64_t objectBase = 0;
  uint32_t objectID = 0;
  std::memcpy(&objectBase, address + 8, 8);
  bool boundedStatic =
      !automatic && decodeStaticHandle(objectBase, objectID, begin);
  if (automatic) {
    if (!decodeAutomaticHandle(objectBase, objectID, begin))
      return TALOS_RT_INVALID_HANDLE;
  } else if (!boundedStatic) {
    begin = static_cast<int64_t>(objectBase);
  }
  bool driver = descriptorKind == TALOS_RT_DESCRIPTOR_DRIVER;
  if ((descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE && !driver) ||
      begin > end)
    return TALOS_RT_INVALID_HANDLE;
  if (start == kInvalidHandleStart)
    return TALOS_RT_OK;
  Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
  auto encodedDelay = scalar(2);
  auto encodedClocking = scalar(3);
  if (!encodedDelay || !encodedClocking)
    return TALOS_RT_INVALID_BYTECODE;
  uint64_t delay = *encodedDelay;
  uint64_t clockingOutput = *encodedClocking;

  auto internSpans = [&](const talos_rt_real_span_v1 *&ptr, uint32_t &count,
                         uint64_t totalWidth) -> talos_rt_status {
    auto &cached = context->bytecodeRealSpans[{&image, siteIndex}];
    if (cached.empty()) {
      std::vector<talos_rt_real_span_v1> decoded;
      decoded.reserve((site.inputCount - 4) / 3);
      for (uint32_t i = 4; i < site.inputCount; i += 3) {
        auto off = scalar(i);
        auto stride = scalar(i + 1);
        auto meta = scalar(i + 2);
        if (!off || !stride || !meta)
          return TALOS_RT_INVALID_BYTECODE;
        decoded.push_back({*off, *stride, static_cast<uint32_t>(*meta >> 32),
                           static_cast<uint16_t>(*meta & 0xffffu),
                           static_cast<uint16_t>((*meta >> 16) & 0xffffu)});
      }
      if (!validateRealSpans(decoded.data(),
                             static_cast<uint32_t>(decoded.size()), totalWidth))
        return TALOS_RT_INVALID_BYTECODE;
      cached = std::move(decoded);
    }
    ptr = cached.data();
    count = static_cast<uint32_t>(cached.size());
    return TALOS_RT_OK;
  };

  // Fast path for 2-state packed real aggregates targeting a bounded static or
  // automatic variable: read raw bytes directly from the bytecode frame and
  // avoid constructing a temporary Logic buffer.
  if (valueLayout.kind == TALOS_RT_DBREG_BITS && (automatic || boundedStatic) &&
      !driver) {
    int64_t first = start < begin ? begin - start : 0;
    int64_t last = static_cast<int64_t>(valueLayout.width);
    if (start > end || end - start < last)
      last = end - start;
    if (first >= last)
      return TALOS_RT_OK;
    uint64_t selectedWidth = static_cast<uint64_t>(last - first);
    if (first == 0 && selectedWidth == valueLayout.width &&
        (selectedWidth & 7) == 0 && valueLayout.size >= selectedWidth / 8) {
      const uint8_t *raw = frame.data + valueLayout.offset;
      bool needsRealSpans = false;
      for (uint32_t i = 4; i < site.inputCount; i += 3) {
        auto off = scalar(i);
        auto meta = scalar(i + 2);
        if (!off || !meta)
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t repeat = static_cast<uint32_t>(*meta >> 32);
        uint16_t width = static_cast<uint16_t>(*meta & 0xffffu);
        uint16_t flags = static_cast<uint16_t>((*meta >> 16) & 0xffffu);
        if (flags != 0 || repeat != 1 || (width != 32 && width != 64) ||
            *off > selectedWidth || width > selectedWidth - *off) {
          needsRealSpans = true;
          break;
        }
        uint64_t leafBits = 0;
        if ((*off & 7) == 0) {
          if (width == 64) {
            std::memcpy(&leafBits, raw + *off / 8, 8);
          } else {
            uint32_t v = 0;
            std::memcpy(&v, raw + *off / 8, 4);
            leafBits = v;
          }
        } else {
          leafBits = loadPackedBytes(raw, *off, width);
        }
        if (realBitsSpecial(leafBits, width)) {
          needsRealSpans = true;
          break;
        }
      }
      uint64_t stable = automatic ? encodeAutomaticHandle(objectID, start)
                                  : encodeStaticHandle(objectID, start);
      if (stable == UINT64_MAX)
        return TALOS_RT_INVALID_HANDLE;
      ScheduledNBA update;
      update.planeBitCount = automatic ? static_cast<uint64_t>(end)
                                       : context->execution->state_bit_count;
      update.bitOffset = stable;
      update.bitWidth = selectedWidth;
      update.clockingOutput = clockingOutput;
      if (boundedStatic && selectedWidth <= 64) {
        update.inlinePacked = true;
        std::memcpy(&update.inlineValue, raw, selectedWidth / 8);
      } else {
        update.value.assign(raw, raw + selectedWidth / 8);
      }
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (needsRealSpans) {
        if (talos_rt_status st =
                internSpans(update.realSpans, update.realSpanCount,
                            selectedWidth);
            st != TALOS_RT_OK)
          return st;
      }
      if (context->nextSchedulerSequence == 0)
        return TALOS_RT_OUT_OF_RESOURCES;
      update.execRegion = talos_rt_commit_region(
          context->activeHomeRegion == UINT32_MAX
              ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
              : context->activeHomeRegion);
      if (update.execRegion == UINT32_MAX)
        return TALOS_RT_INVALID_LIFECYCLE;
      const bool watched = boundedStatic && context->observedWriters &&
                           context->observedWriters->rootUsers.count(objectID);
      UpdateOrder order;
      if (talos_rt_status status =
              UpdateOrder::ask(context, update.execRegion, delay,
                               watched ? UpdateOrder::Target::Watched
                                       : UpdateOrder::Target::Variable,
                               order);
          status != TALOS_RT_OK)
        return status;
      if (automatic) {
        auto found = context->nativeAutomaticStates.find(objectID);
        if (found == context->nativeAutomaticStates.end())
          return TALOS_RT_INVALID_HANDLE;
        if (found->second.referenceCount == UINT64_MAX)
          return TALOS_RT_OUT_OF_RESOURCES;
        update.retainedAutomaticID = objectID;
      } else if (update.inlinePacked && !context->nativeSchedulePlan &&
                 clockingOutput == UINT64_MAX && !context->saif &&
                 !context->powerNBAs && !context->wakeupCheck &&
                 !context->vpiState && start >= 0 &&
                 !staticSignalObjectWatched(context, objectID)) {
        if (const NativeStaticState *state =
                findNativeStaticState(context, objectID);
            state && static_cast<uint64_t>(start) <= state->bitWidth &&
            selectedWidth <= state->bitWidth - static_cast<uint64_t>(start) &&
            state->bitOffset <= update.planeBitCount &&
            state->bitWidth <= update.planeBitCount - state->bitOffset)
          update.packedPlaneBit =
              state->bitOffset + static_cast<uint64_t>(start);
      }
      update.sequence = order.next(context);
      update.dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
      if (context->saif)
        talos_rt_saif_event_issued_unlocked(context, update);
      if (!delay && watched)
        context->postponedSlotHooks |= kVPIWriterSlotHook;
      context->enqueueNBA(std::move(update));
      if (automatic)
        ++context->nativeAutomaticStates.find(objectID)->second.referenceCount;
      return TALOS_RT_OK;
    }
  }

  Logic value = readLogic(frame.data, valueLayout);
  bool needsRealSpans = false;
  for (uint32_t i = 4; i < site.inputCount; i += 3) {
    auto off = scalar(i);
    auto meta = scalar(i + 2);
    if (!off || !meta)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t repeat = static_cast<uint32_t>(*meta >> 32);
    uint16_t width = static_cast<uint16_t>(*meta & 0xffffu);
    uint16_t flags = static_cast<uint16_t>((*meta >> 16) & 0xffffu);
    if (flags != 0 || repeat != 1 || (width != 32 && width != 64) ||
        *off > value.width || width > value.width - *off ||
        realBitsSpecial(extractScalarBits(value.value, *off, width), width)) {
      needsRealSpans = true;
      break;
    }
  }
  if (automatic || boundedStatic) {
    if (driver && (automatic || !boundedStatic))
      return TALOS_RT_INVALID_HANDLE;
    int64_t first = start < begin ? begin - start : 0;
    int64_t last = static_cast<int64_t>(value.width);
    if (start > end || end - start < last)
      last = end - start;
    if (first >= last)
      return TALOS_RT_OK;
    int64_t selectedStart = start + first;
    uint64_t stable = automatic ? encodeAutomaticHandle(objectID, selectedStart)
                                : encodeStaticHandle(objectID, selectedStart);
    if (stable == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t selectedWidth = static_cast<uint64_t>(last - first);
    ScheduledNBA update;
    update.planeBitCount = automatic ? static_cast<uint64_t>(end)
                                     : context->execution->state_bit_count;
    update.bitOffset = stable;
    update.bitWidth = selectedWidth;
    update.clockingOutput = clockingOutput;
    update.driver = driver;
    if (boundedStatic && !driver && selectedWidth <= 64) {
      update.inlinePacked = true;
      update.inlineValue = extractScalarBits(value.value, first, selectedWidth);
      if (value.fourState)
        update.inlineUnknown =
            extractScalarBits(value.unknown, first, selectedWidth);
    } else {
      uint64_t bytes = (update.bitWidth + 7) / 8;
      update.value.assign(static_cast<size_t>(bytes), 0);
      if (value.fourState)
        update.unknown.assign(static_cast<size_t>(bytes), 0);
      for (uint64_t offset = 0; offset < update.bitWidth; offset += 64) {
        uint64_t count = std::min<uint64_t>(64, update.bitWidth - offset);
        uint64_t source = static_cast<uint64_t>(first) + offset;
        storePackedBytes(update.value.data(), offset, count,
                         extractScalarBits(value.value, source, count));
        if (value.fourState)
          storePackedBytes(update.unknown.data(), offset, count,
                           extractScalarBits(value.unknown, source, count));
      }
    }
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (needsRealSpans && first == 0 && selectedWidth == value.width) {
      if (talos_rt_status st = internSpans(
              update.realSpans, update.realSpanCount, value.width);
          st != TALOS_RT_OK)
        return st;
    }
    if (context->nextSchedulerSequence == 0)
      return TALOS_RT_OUT_OF_RESOURCES;
    update.execRegion = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
    if (update.execRegion == UINT32_MAX)
      return TALOS_RT_INVALID_LIFECYCLE;
    const bool watched = boundedStatic && context->observedWriters &&
                         context->observedWriters->rootUsers.count(objectID);
    UpdateOrder order;
    if (talos_rt_status status =
            UpdateOrder::ask(context, update.execRegion, delay,
                             watched ? UpdateOrder::Target::Watched
                                     : UpdateOrder::Target::Variable,
                             order);
        status != TALOS_RT_OK)
      return status;
    if (automatic) {
      auto found = context->nativeAutomaticStates.find(objectID);
      if (found == context->nativeAutomaticStates.end())
        return TALOS_RT_INVALID_HANDLE;
      if (found->second.referenceCount == UINT64_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      update.retainedAutomaticID = objectID;
    }
    update.sequence = order.next(context);
    update.dueTime = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
    if (context->saif)
      talos_rt_saif_event_issued_unlocked(context, update);
    if (!delay && watched)
      context->postponedSlotHooks |= kVPIWriterSlotHook;
    context->enqueueNBA(std::move(update));
    if (automatic)
      ++context->nativeAutomaticStates.find(objectID)->second.referenceCount;
    return TALOS_RT_OK;
  }
  if (clockingOutput != UINT64_MAX)
    return TALOS_RT_INVALID_HANDLE;
  ScheduledDesignNBA update;
  update.handleKind = kind;
  update.begin = begin;
  update.start = start;
  update.end = end;
  update.bitWidth = value.width;
  update.value = std::move(value.value).takeVector();
  update.unknown = std::move(value.unknown).takeVector();
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (needsRealSpans) {
      if (talos_rt_status st = internSpans(
              update.realSpans, update.realSpanCount, value.width);
          st != TALOS_RT_OK)
        return st;
    }
    if (context->nextSchedulerSequence == 0)
      return TALOS_RT_OUT_OF_RESOURCES;
    update.execRegion = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
    if (update.execRegion == UINT32_MAX)
      return TALOS_RT_INVALID_LIFECYCLE;
    UpdateOrder order;
    if (talos_rt_status status =
            UpdateOrder::ask(context, update.execRegion, delay,
                             UpdateOrder::Target::Other, order);
        status != TALOS_RT_OK)
      return status;
    update.sequence = order.next(context);
    update.dueTime = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
    if (context->saif) {
      update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
      update.saifInputTime = context->schedulerTime;
    }
    context->scheduledDesignNBAs.push_back(std::move(update));
  }
  return TALOS_RT_OK;
}

// Out-of-line real and real-aggregate managed object store / NBA helper so
// integer object stores and NBAs keep minimal stack and register pressure.
[[gnu::noinline]] static talos_rt_status invokeManagedRealStoreOrNBA(
    const Image &image, Frame &frame, talos_rt_context *context,
    const IntrinsicSite &site, uint32_t siteIndex, bool blocking,
    bool realAggregate) {
  auto inputRegister = [&](uint32_t index) {
    return operandAt(image, site.firstOperand + index).second;
  };
  auto scalar = [&](uint32_t index) {
    return readScalar(image, frame, inputRegister(index));
  };
  auto readManaged = [&](uint32_t reg) {
    Layout layout = layoutAt(image, frame.function, reg);
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + layout.offset, sizeof(word));
    return talos_rt_object_from_managed_word(word);
  };
  auto readManagedRef = [&](uint32_t reg, talos_rt_object_v1 *&object,
                            uint64_t &offset) {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_MANAGED_REF || layout.size < 16)
      return false;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + layout.offset, sizeof(word));
    std::memcpy(&offset, frame.data + layout.offset + 8, sizeof(offset));
    object = talos_rt_object_from_managed_word(word);
    return word == talos_rt_managed_word_from_object(object);
  };
  talos_rt_object_v1 *object = nullptr;
  uint64_t offset = 0;
  auto planeSize = scalar(2);
  Layout destination = layoutAt(image, frame.function, inputRegister(0));
  bool path = destination.kind == TALOS_RT_DBREG_MANAGED;
  if (path) {
    object = readManaged(inputRegister(0));
  } else if (!readManagedRef(inputRegister(0), object, offset)) {
    return TALOS_RT_INVALID_BYTECODE;
  }
  if (!planeSize || *planeSize == 0)
    return TALOS_RT_INVALID_BYTECODE;
  if (path)
    offset = UINT64_MAX;
  uint64_t delay = 0;
  if (!blocking && (realAggregate || site.inputCount == 4)) {
    auto encodedDelay = scalar(3);
    if (!encodedDelay)
      return TALOS_RT_INVALID_BYTECODE;
    delay = *encodedDelay;
  }
  Layout input = layoutAt(image, frame.function, inputRegister(1));
  const void *value = frame.data + input.offset;
  const void *unknown = nullptr;
  uint64_t scratchPlaneSize = managedScratchPlaneSize(input);
  bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
  if (*planeSize > scratchPlaneSize ||
      input.size != scratchPlaneSize * (fourState ? 2 : 1))
    return TALOS_RT_INVALID_BYTECODE;
  if (fourState)
    unknown = frame.data + input.offset + scratchPlaneSize;
  auto writeRealField = [&](const talos_rt_real_span_v1 *spans,
                            uint32_t count) {
    if (blocking)
      return talos_rt_v1_object_write_real(object, offset, value, unknown,
                                           *planeSize, spans, count);
    return talos_rt_v1_scheduler_managed_real_nba(
        context, object, offset, value, unknown, *planeSize, delay, spans,
        count);
  };
  if (realAggregate) {
    if (*planeSize > UINT64_MAX / 8)
      return TALOS_RT_INVALID_BYTECODE;
    const talos_rt_real_span_v1 *spanPtr = nullptr;
    uint32_t spanCount = 0;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto &cached = context->bytecodeRealSpans[{&image, siteIndex}];
      if (cached.empty()) {
        std::vector<talos_rt_real_span_v1> decoded;
        uint32_t first = blocking ? 3 : 4;
        decoded.reserve((site.inputCount - first) / 3);
        for (uint32_t i = first; i < site.inputCount; i += 3) {
          auto off = scalar(i);
          auto stride = scalar(i + 1);
          auto meta = scalar(i + 2);
          if (!off || !stride || !meta)
            return TALOS_RT_INVALID_BYTECODE;
          decoded.push_back({*off, *stride, static_cast<uint32_t>(*meta >> 32),
                             static_cast<uint16_t>(*meta & 0xffffu),
                             static_cast<uint16_t>((*meta >> 16) & 0xffffu)});
        }
        if (!validateRealSpans(decoded.data(),
                               static_cast<uint32_t>(decoded.size()),
                               *planeSize * 8))
          return TALOS_RT_INVALID_BYTECODE;
        cached = std::move(decoded);
      }
      spanPtr = cached.data();
      spanCount = static_cast<uint32_t>(cached.size());
    }
    return writeRealField(spanPtr, spanCount);
  }
  static constexpr talos_rt_real_span_v1 kReal32Span = {0, 0, 1, 32, 0};
  static constexpr talos_rt_real_span_v1 kReal64Span = {0, 0, 1, 64, 0};
  const talos_rt_real_span_v1 *span =
      input.kind == TALOS_RT_DBREG_REAL32 ? &kReal32Span : &kReal64Span;
  return writeRealField(span, 1);
}

talos_rt_status invokeIntrinsic(const Image &image, Frame &frame,
                                talos_rt_context *context, uint32_t siteIndex) {
  // The only caller is an INTRINSIC instruction of a function whose code was
  // validated before it ran (validateFunctionCode checks validIntrinsic for
  // every site: lazily per function for a context's image, whole for
  // standalone images), so the site is not re-validated per call (two-tier B5).
  IntrinsicSite site = siteAt(image, siteIndex);
  IntrinsicSignature signature = intrinsicAt(image, site.intrinsic);
  auto inputRegister = [&](uint32_t index) {
    return operandAt(image, site.firstOperand + index).second;
  };
  auto outputRegister = [&](uint32_t index) {
    return operandAt(image, site.firstOperand + site.inputCount + index).first;
  };
  auto scalar = [&](uint32_t index) {
    return readScalar(image, frame, inputRegister(index));
  };
  auto bytes = [&](uint32_t index) {
    return readByteSpan(image, frame, inputRegister(index));
  };
  auto sentinel = [&](uint32_t index, uint64_t value) {
    return writeScalar(image, frame, outputRegister(index), value)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_BYTECODE;
  };
  // The planes a queued update or driver transaction keeps until it commits.
  auto queuedValuePlane = [&] {
    return referenceStatePlanes(context, context->execution->state_bit_count)
        .first;
  };
  auto queuedUnknownPlane = [&] {
    return referenceStatePlanes(context, context->execution->state_bit_count)
        .second;
  };
  auto realInput = [&](uint32_t index) -> std::optional<double> {
    uint32_t reg = inputRegister(index);
    if (!validRegister(frame.function, reg))
      return std::nullopt;
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_REAL64 || layout.size != sizeof(double))
      return std::nullopt;
    double value = 0.0;
    std::memcpy(&value, frame.data + layout.offset, sizeof(value));
    return value;
  };
  auto writeReal = [&](uint32_t index, double value) {
    uint32_t reg = outputRegister(index);
    if (!validRegister(frame.function, reg))
      return TALOS_RT_INVALID_BYTECODE;
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_REAL64 || layout.size != sizeof(value))
      return TALOS_RT_INVALID_BYTECODE;
    std::memcpy(frame.data + layout.offset, &value, sizeof(value));
    return TALOS_RT_OK;
  };
  auto writeStatus = [&](uint32_t index, talos_rt_status value) {
    Layout output = layoutAt(image, frame.function, outputRegister(index));
    if (output.kind != TALOS_RT_DBREG_STATUS || output.size != 8)
      return false;
    uint64_t encoded = static_cast<uint32_t>(value);
    std::memcpy(frame.data + output.offset, &encoded, sizeof(encoded));
    return true;
  };
  auto finishVPI = [&](uint32_t statusIndex, talos_rt_status value) {
    return writeStatus(statusIndex, value) ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_BYTECODE;
  };
  auto cursorInput = [&](uint32_t index, talos_rt_design_cursor_v1 &cursor) {
    auto encoded = scalar(index);
    if (!encoded)
      return false;
    cursor.offset = *encoded;
    return true;
  };
  auto readManaged = [&](uint32_t reg) -> talos_rt_object_v1 * {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_MANAGED || layout.size != 8)
      return nullptr;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + layout.offset, sizeof(word));
    return talos_rt_object_from_managed_word(word);
  };
  auto writeManaged = [&](uint32_t reg, talos_rt_object_v1 *object) {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_MANAGED || layout.size != 8)
      return false;
    talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(object);
    std::memcpy(frame.data + layout.offset, &word, sizeof(word));
    return true;
  };
  auto readString = [&](uint32_t reg, talos_rt_string_v1 &string) -> bool {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_STRING || layout.size != 8)
      return false;
    std::memcpy(&string, frame.data + layout.offset, sizeof(string));
    return talos_rt_validate_string(context, string) == TALOS_RT_OK;
  };
  auto writeString = [&](uint32_t reg, talos_rt_string_v1 string) {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_STRING || layout.size != 8)
      return false;
    std::memcpy(frame.data + layout.offset, &string, sizeof(string));
    return true;
  };
  auto readManagedRef = [&](uint32_t reg, talos_rt_object_v1 *&object,
                            uint64_t &offset) {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_MANAGED_REF || layout.size != 16)
      return false;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + layout.offset, sizeof(word));
    object = talos_rt_object_from_managed_word(word);
    std::memcpy(&offset, frame.data + layout.offset + 8, sizeof(offset));
    return true;
  };
  auto readArgumentRef = [&](uint32_t reg, talos_rt_object_v1 *&owner,
                             uint64_t &payload, uint32_t &managed) {
    Layout layout = layoutAt(image, frame.function, reg);
    if (layout.kind != TALOS_RT_DBREG_ARGUMENT_REF || layout.size != 24)
      return false;
    talos_rt_managed_word_v1 ownerWord = 0;
    std::memcpy(&ownerWord, frame.data + layout.offset, sizeof(ownerWord));
    owner = talos_rt_object_from_managed_word(ownerWord);
    std::memcpy(&payload, frame.data + layout.offset + 8, sizeof(payload));
    uint64_t tag = 0;
    std::memcpy(&tag, frame.data + layout.offset + 16, sizeof(tag));
    if (tag > 2)
      return false;
    managed = static_cast<uint32_t>(tag);
    return true;
  };
  auto functionalValue = [&](uint32_t reg, uint64_t id,
                             talos_rt_functional_value_v1 &result,
                             uint64_t referenceWidth = 0) {
    if (!validRegister(frame.function, reg))
      return false;
    Layout layout = layoutAt(image, frame.function, reg);
    result = {};
    result.id = id;
    result.bit_width = layout.kind == TALOS_RT_DBREG_REAL64 ? 64 : layout.width;
    result.value_size = layout.kind == TALOS_RT_DBREG_REAL64
                            ? sizeof(double)
                            : (uint64_t{layout.width} + 7) / 8;
    if (layout.kind == TALOS_RT_DBREG_MANAGED && layout.size == 8) {
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, frame.data + layout.offset, sizeof(word));
      result.owner = talos_rt_object_from_managed_word(word);
      if (talos_rt_managed_word_from_object(result.owner) != word)
        return false;
      result.kind =
          layout.flags & TALOS_RT_DBREG_MAILBOX
              ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
          : layout.flags & TALOS_RT_DBREG_SEMAPHORE
              ? TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE
          : layout.flags & TALOS_RT_DBREG_CLASS_HANDLE
              ? TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE
          : result.owner && talos_rt_managed_object_kind(result.owner) ==
                                TALOS_RT_MANAGED_REFERENCE_PATH
              ? TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE
              : TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER;
      result.bit_width = 0;
      result.value_size = 0;
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_HANDLE &&
        (layout.flags & TALOS_RT_DBREG_EVENT)) {
      if (layout.width != 256 || layout.size != 32 ||
          read32(frame.data + layout.offset) != TALOS_RT_DESCRIPTOR_EVENT ||
          !encodeCanonicalHandle(frame.data + layout.offset, result.payload))
        return false;
      result.kind = TALOS_RT_FUNCTIONAL_VALUE_EVENT;
      result.bit_width = 0;
      result.value_size = 0;
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_BITS) {
      if (layout.flags & TALOS_RT_DBREG_VIRTUAL_INTERFACE) {
        auto word = readScalar(image, frame, reg);
        if (layout.width != 64 || layout.size != 8 || !word)
          return false;
        result.kind = TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE;
        result.payload = *word;
        result.bit_width = 0;
        result.value_size = 0;
        return true;
      }
      if (layout.flags & TALOS_RT_DBREG_PROCESS) {
        auto word = readScalar(image, frame, reg);
        if (layout.width != 64 || layout.size != 8 || !word)
          return false;
        result.kind = TALOS_RT_FUNCTIONAL_VALUE_PROCESS;
        result.payload = *word;
        result.bit_width = 0;
        result.value_size = 0;
        return true;
      }
      if (layout.flags & TALOS_RT_DBREG_COVERGROUP) {
        auto word = readScalar(image, frame, reg);
        if (layout.width != 64 || layout.size != 8 || !word)
          return false;
        result.kind = TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP;
        result.payload = *word;
        result.bit_width = 0;
        result.value_size = 0;
        return true;
      }
      if (layout.flags & TALOS_RT_DBREG_CHANDLE) {
        auto word = readScalar(image, frame, reg);
        if (!word)
          return false;
        result.kind = TALOS_RT_FUNCTIONAL_VALUE_CHANDLE;
        result.bit_width = 0;
        result.value_size = 0;
        result.payload = *word;
        return true;
      }
      result.kind = TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL;
      result.value = frame.data + layout.offset;
      return layout.width != 0;
    }
    if (layout.kind == TALOS_RT_DBREG_LOGIC) {
      result.kind = TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE;
      result.value = frame.data + layout.offset;
      result.unknown = frame.data + layout.offset + layout.size / 2;
      return layout.width != 0 && layout.size % 2 == 0;
    }
    if ((layout.kind == TALOS_RT_DBREG_REAL32 &&
         layout.size == sizeof(float)) ||
        (layout.kind == TALOS_RT_DBREG_REAL64 &&
         layout.size == sizeof(double))) {
      result.kind = layout.kind == TALOS_RT_DBREG_REAL32
                        ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
                        : TALOS_RT_FUNCTIONAL_VALUE_REAL;
      result.value = frame.data + layout.offset;
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_ARGUMENT_REF && layout.size == 24) {
      result.kind = TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF;
      result.bit_width = referenceWidth;
      result.value_size = (referenceWidth + 7) / 8;
      return readArgumentRef(reg, result.owner, result.payload,
                             result.argument_ref_kind) &&
             referenceWidth != 0;
    }
    if (layout.kind == TALOS_RT_DBREG_STRING && layout.size == 8) {
      talos_rt_string_v1 string = 0;
      if (!readString(reg, string))
        return false;
      result.kind = TALOS_RT_FUNCTIONAL_VALUE_STRING;
      result.bit_width = 0;
      result.value_size = 0;
      result.payload = string;
      return true;
    }
    return false;
  };
  std::vector<uint8_t> assocValueScratch;
  std::vector<uint8_t> assocUnknownScratch;
  auto readAssocKey = [&](talos_rt_object_v1 *array, uint32_t reg,
                          talos_rt_assoc_key_v1 &key) {
    Layout layout = layoutAt(image, frame.function, reg);
    key = {};
    if (talos_rt_v1_assoc_key_info(array, &key.kind, &key.width) != TALOS_RT_OK)
      return false;
    if (key.kind == TALOS_RT_ASSOC_KEY_ELEMENT) {
      // An element key travels as its container-element planes. Copy them so
      // that traversal never writes through an input register.
      uint64_t keySize = key.width / 8;
      const uint8_t *value = frame.data + layout.offset;
      uint64_t planeSize = layout.size;
      TALOS_RT_TRY {
        assocUnknownScratch.clear();
        if (layout.kind == TALOS_RT_DBREG_HANDLE) {
          // An event element stores the event's start.
          if (layout.flags != TALOS_RT_DBREG_EVENT || layout.size != 32 ||
              keySize != sizeof(int64_t))
            return false;
          assocValueScratch.assign(value + 16, value + 24);
        } else if (layout.kind == TALOS_RT_DBREG_MANAGED ||
                   layout.kind == TALOS_RT_DBREG_BITS ||
                   layout.kind == TALOS_RT_DBREG_LOGIC) {
          if (layout.kind == TALOS_RT_DBREG_LOGIC)
            planeSize /= 2;
          if (keySize == 0 || planeSize < keySize)
            return false;
          assocValueScratch.assign(value, value + keySize);
          if (layout.kind == TALOS_RT_DBREG_LOGIC)
            assocUnknownScratch.assign(value + planeSize,
                                       value + planeSize + keySize);
        } else {
          return false;
        }
      }
      TALOS_RT_CATCH(const std::bad_alloc &) { return false; }
      key.value_data = assocValueScratch.data();
      if (!assocUnknownScratch.empty())
        key.unknown_data = assocUnknownScratch.data();
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_STRING) {
      if (key.kind != TALOS_RT_ASSOC_KEY_STRING || layout.size != 8)
        return false;
      std::memcpy(&key.string, frame.data + layout.offset, sizeof(key.string));
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_MANAGED) {
      if ((key.kind != TALOS_RT_ASSOC_KEY_CLASS &&
           key.kind != TALOS_RT_ASSOC_KEY_WILDCARD) ||
          layout.size != 8)
        return false;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, frame.data + layout.offset, sizeof(word));
      key.object = talos_rt_object_from_managed_word(word);
      return true;
    }
    if (key.kind == TALOS_RT_ASSOC_KEY_PROCESS) {
      if (layout.kind != TALOS_RT_DBREG_BITS || layout.size != 8 ||
          layout.width != 64)
        return false;
      std::memcpy(&key.value, frame.data + layout.offset, sizeof(key.value));
      return true;
    }
    if ((layout.kind != TALOS_RT_DBREG_BITS &&
         layout.kind != TALOS_RT_DBREG_LOGIC) ||
        key.kind == TALOS_RT_ASSOC_KEY_STRING ||
        key.kind == TALOS_RT_ASSOC_KEY_CLASS || layout.width != key.width ||
        layout.width == 0)
      return false;
    uint64_t planeSize =
        layout.kind == TALOS_RT_DBREG_LOGIC ? layout.size / 2 : layout.size;
    if (planeSize == 0)
      return false;
    if (key.width <= 64) {
      std::memcpy(&key.value, frame.data + layout.offset,
                  static_cast<size_t>(planeSize));
      if (layout.kind == TALOS_RT_DBREG_LOGIC)
        std::memcpy(&key.unknown, frame.data + layout.offset + planeSize,
                    static_cast<size_t>(planeSize));
    } else {
      TALOS_RT_TRY {
        assocValueScratch.assign(frame.data + layout.offset,
                                 frame.data + layout.offset + planeSize);
        assocUnknownScratch.clear();
        if (layout.kind == TALOS_RT_DBREG_LOGIC)
          assocUnknownScratch.assign(frame.data + layout.offset + planeSize,
                                     frame.data + layout.offset +
                                         2 * planeSize);
      }
      TALOS_RT_CATCH(const std::bad_alloc &) { return false; }
      key.value_data = assocValueScratch.data();
      if (!assocUnknownScratch.empty())
        key.unknown_data = assocUnknownScratch.data();
    }
    return true;
  };
  auto writeAssocKey = [&](uint32_t reg, const talos_rt_assoc_key_v1 &key) {
    Layout layout = layoutAt(image, frame.function, reg);
    std::memset(frame.data + layout.offset, 0, layout.size);
    if (key.kind == TALOS_RT_ASSOC_KEY_ELEMENT) {
      size_t keySize = static_cast<size_t>(key.width / 8);
      uint8_t *value = frame.data + layout.offset;
      if (!key.value_data)
        return false;
      if (layout.kind == TALOS_RT_DBREG_HANDLE) {
        if (layout.flags != TALOS_RT_DBREG_EVENT || layout.size != 32 ||
            keySize != sizeof(int64_t))
          return false;
        int64_t start = kInvalidHandleStart;
        std::memcpy(&start, key.value_data, sizeof(start));
        uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
        int64_t begin = start == kInvalidHandleStart ? 0 : start;
        int64_t end = start == kInvalidHandleStart
                          ? 0
                          : (start == INT64_MAX ? start : start + 1);
        std::memcpy(value, &kind, sizeof(kind));
        std::memcpy(value + 8, &begin, sizeof(begin));
        std::memcpy(value + 16, &start, sizeof(start));
        std::memcpy(value + 24, &end, sizeof(end));
        return true;
      }
      if (layout.kind != TALOS_RT_DBREG_MANAGED &&
          layout.kind != TALOS_RT_DBREG_BITS &&
          layout.kind != TALOS_RT_DBREG_LOGIC)
        return false;
      uint64_t planeSize =
          layout.kind == TALOS_RT_DBREG_LOGIC ? layout.size / 2 : layout.size;
      if (keySize == 0 || planeSize < keySize)
        return false;
      std::memcpy(value, key.value_data, keySize);
      if (layout.kind == TALOS_RT_DBREG_LOGIC && key.unknown_data)
        std::memcpy(value + planeSize, key.unknown_data, keySize);
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_STRING) {
      if (key.kind != TALOS_RT_ASSOC_KEY_STRING || layout.size != 8)
        return false;
      std::memcpy(frame.data + layout.offset, &key.string, sizeof(key.string));
      return true;
    }
    if (layout.kind == TALOS_RT_DBREG_MANAGED) {
      if ((key.kind != TALOS_RT_ASSOC_KEY_CLASS &&
           key.kind != TALOS_RT_ASSOC_KEY_WILDCARD) ||
          layout.size != 8)
        return false;
      talos_rt_managed_word_v1 word =
          talos_rt_managed_word_from_object(key.object);
      std::memcpy(frame.data + layout.offset, &word, sizeof(word));
      return true;
    }
    if (key.kind == TALOS_RT_ASSOC_KEY_PROCESS) {
      if (layout.kind != TALOS_RT_DBREG_BITS || layout.size != 8 ||
          layout.width != 64)
        return false;
      std::memcpy(frame.data + layout.offset, &key.value, sizeof(key.value));
      return true;
    }
    if ((layout.kind != TALOS_RT_DBREG_BITS &&
         layout.kind != TALOS_RT_DBREG_LOGIC) ||
        key.kind == TALOS_RT_ASSOC_KEY_STRING ||
        key.kind == TALOS_RT_ASSOC_KEY_CLASS || layout.width != key.width)
      return false;
    uint64_t planeSize =
        layout.kind == TALOS_RT_DBREG_LOGIC ? layout.size / 2 : layout.size;
    if (planeSize == 0 || (key.width > 64 && !key.value_data))
      return false;
    if (key.width <= 64) {
      std::memcpy(frame.data + layout.offset, &key.value,
                  static_cast<size_t>(planeSize));
      if (layout.kind == TALOS_RT_DBREG_LOGIC)
        std::memcpy(frame.data + layout.offset + planeSize, &key.unknown,
                    static_cast<size_t>(planeSize));
    } else {
      std::memcpy(frame.data + layout.offset, key.value_data,
                  static_cast<size_t>(planeSize));
      if (layout.kind == TALOS_RT_DBREG_LOGIC && key.unknown_data)
        std::memcpy(frame.data + layout.offset + planeSize, key.unknown_data,
                    static_cast<size_t>(planeSize));
    }
    return true;
  };
  switch (signature.id) {
  case TALOS_RT_INTRINSIC_V1_CONTAINER_SIZE:
    return sentinel(0,
                    talos_rt_v1_container_size(readManaged(inputRegister(0))));
  case TALOS_RT_INTRINSIC_V1_CONTAINER_EQUAL: {
    auto caseEquality = scalar(2);
    return caseEquality
               ? sentinel(0, talos_rt_v1_container_equal(
                                 readManaged(inputRegister(0)),
                                 readManaged(inputRegister(1)), *caseEquality))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_CREATE_LIKE: {
    auto size = scalar(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!size)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_status status = talos_rt_v1_container_create_like(
        lane, readManaged(inputRegister(0)), readManaged(inputRegister(1)),
        *size, &result);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_READ: {
    auto index = scalar(1);
    if (!index)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    std::memset(frame.data + output.offset, 0, output.size);
    if (output.kind == TALOS_RT_DBREG_HANDLE) {
      uint64_t event = UINT64_MAX;
      talos_rt_status status = talos_rt_v1_container_read_checked(
          readManaged(inputRegister(0)), static_cast<int64_t>(*index), &event,
          sizeof(event), nullptr, 0);
      if (status != TALOS_RT_OK)
        return status;
      uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
      int64_t start = static_cast<int64_t>(event);
      int64_t begin = start == kInvalidHandleStart ? 0 : start;
      int64_t end = start == kInvalidHandleStart
                        ? 0
                        : (start == INT64_MAX ? start : start + 1);
      std::memcpy(frame.data + output.offset, &kind, sizeof(kind));
      std::memcpy(frame.data + output.offset + 8, &begin, sizeof(begin));
      std::memcpy(frame.data + output.offset + 16, &start, sizeof(start));
      std::memcpy(frame.data + output.offset + 24, &end, sizeof(end));
      return TALOS_RT_OK;
    }
    uint64_t storagePlaneSize =
        output.kind == TALOS_RT_DBREG_LOGIC ? output.size / 2 : output.size;
    if (output.kind == TALOS_RT_DBREG_LOGIC)
      std::memset(frame.data + output.offset + storagePlaneSize, 0xff,
                  storagePlaneSize);
    void *unknown = output.kind == TALOS_RT_DBREG_LOGIC
                        ? frame.data + output.offset + storagePlaneSize
                        : nullptr;
    talos_rt_status status = talos_rt_v1_container_read_checked(
        readManaged(inputRegister(0)), static_cast<int64_t>(*index),
        frame.data + output.offset, storagePlaneSize, unknown,
        unknown ? storagePlaneSize : 0);
    // A null container writes nothing and reads as x (IEEE 1800-2023 7.4.5,
    // Table 7-1); an element fills only its own bytes. Either way the bits
    // above the width stay clear, as in every logic register, so a compare
    // sees the element alone.
    if (unknown) {
      auto *bytes = static_cast<uint8_t *>(unknown);
      uint64_t full = output.width / 8;
      if (full < storagePlaneSize) {
        if (output.width % 8)
          bytes[full++] &= static_cast<uint8_t>((1u << (output.width % 8)) - 1);
        std::memset(bytes + full, 0, storagePlaneSize - full);
      }
    }
    return status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_WRITE: {
    talos_rt_object_v1 *container = readManaged(inputRegister(0));
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    bool assoc = (signature.flags & 2u) != 0;
    int64_t index = 0;
    talos_rt_assoc_key_v1 key{};
    if (assoc) {
      if (!readAssocKey(container, inputRegister(1), key))
        return TALOS_RT_INVALID_BYTECODE;
    } else {
      auto rawIndex = scalar(1);
      if (!rawIndex)
        return TALOS_RT_INVALID_BYTECODE;
      index = static_cast<int64_t>(*rawIndex);
    }
    uint32_t flags = TALOS_RT_CONTAINER_WRITE_CHECKED;
    if (signature.flags & 1u)
      flags |= TALOS_RT_CONTAINER_WRITE_OWNED;
    if (site.inputCount == 4) {
      auto renewed = scalar(3);
      if (!renewed)
        return TALOS_RT_INVALID_BYTECODE;
      flags |= TALOS_RT_CONTAINER_WRITE_PART;
      if (*renewed)
        flags |= TALOS_RT_CONTAINER_WRITE_RENEWED;
    }
    Layout input = layoutAt(image, frame.function, inputRegister(2));
    if (input.kind == TALOS_RT_DBREG_HANDLE) {
      int64_t event = kInvalidHandleStart;
      std::memcpy(&event, frame.data + input.offset + 16, sizeof(event));
      return talos_rt_v1_container_write_element(
          lane, container, index, assoc ? &key : nullptr, &event, nullptr,
          sizeof(event), flags);
    }
    uint64_t planeSize =
        input.kind == TALOS_RT_DBREG_LOGIC ? input.size / 2 : input.size;
    const void *unknown = input.kind == TALOS_RT_DBREG_LOGIC
                              ? frame.data + input.offset + planeSize
                              : nullptr;
    return talos_rt_v1_container_write_element(
        lane, container, index, assoc ? &key : nullptr,
        frame.data + input.offset, unknown, planeSize, flags);
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_CREATE: {
    bool hasPattern = site.inputCount == 11;
    if (!hasPattern && site.inputCount != 10)
      return TALOS_RT_INVALID_BYTECODE;
    std::array<std::optional<uint64_t>, 9> inputs;
    for (uint32_t index = 0; index != 7; ++index)
      inputs[index] = scalar(index);
    inputs[7] = scalar(hasPattern ? 9 : 8);
    inputs[8] = scalar(hasPattern ? 10 : 9);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    std::optional<ByteSpan> trace =
        readByteSpan(image, frame, inputRegister(7));
    if (!trace || trace->size % sizeof(talos_rt_element_trace_slot_v1) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_element_trace_slot_v1> traceSlots(
        trace->size / sizeof(talos_rt_element_trace_slot_v1));
    if (!traceSlots.empty())
      std::memcpy(traceSlots.data(), trace->data, trace->size);
    std::optional<ByteSpan> pattern;
    if (hasPattern) {
      pattern = readByteSpan(image, frame, inputRegister(8));
      if (!pattern || pattern->size % sizeof(uint64_t) != 0)
        return TALOS_RT_INVALID_BYTECODE;
    }
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_status status =
        hasPattern
            ? talos_rt_v1_container_create_typed_pattern(
                  lane, static_cast<uint32_t>(*inputs[0]), *inputs[1],
                  static_cast<uint32_t>(*inputs[2]),
                  static_cast<uint32_t>(*inputs[3]), *inputs[4], *inputs[5],
                  *inputs[6], traceSlots.data(), traceSlots.size(),
                  pattern->size == 0 ? nullptr : pattern->data, pattern->size,
                  *inputs[7], *inputs[8], &result)
            : talos_rt_v1_container_create_typed(
                  lane, static_cast<uint32_t>(*inputs[0]), *inputs[1],
                  static_cast<uint32_t>(*inputs[2]),
                  static_cast<uint32_t>(*inputs[3]), *inputs[4], *inputs[5],
                  *inputs[6], traceSlots.data(), traceSlots.size(), *inputs[7],
                  *inputs[8], &result);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_CLONE: {
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_object_v1 *source = readManaged(inputRegister(0));
    talos_rt_status status = TALOS_RT_OK;
    if (site.inputCount == 1)
      status = talos_rt_v1_container_clone(lane, source, &result);
    else
      status = talos_rt_v1_container_clone_changed(
          lane, source, readManaged(inputRegister(1)), &result);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_IMPORT_FIXED: {
    std::array<std::optional<uint64_t>, 5> inputs;
    for (uint32_t index = 2; index != 7; ++index)
      inputs[index - 2] = scalar(index);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
    uint64_t framePlaneSize = fourState ? input.size / 2 : input.size;
    if (*inputs[0] > framePlaneSize || *inputs[2] != fourState)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    const void *unknown =
        fourState ? frame.data + input.offset + framePlaneSize : nullptr;
    return talos_rt_v1_container_import_fixed(
        lane, readManaged(inputRegister(0)), frame.data + input.offset, unknown,
        *inputs[0], *inputs[1], fourState, *inputs[3], *inputs[4]);
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_EXPORT_FIXED: {
    std::array<std::optional<uint64_t>, 5> inputs;
    for (uint32_t index = 1; index != 6; ++index)
      inputs[index - 1] = scalar(index);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    bool fourState = output.kind == TALOS_RT_DBREG_LOGIC;
    uint64_t framePlaneSize = fourState ? output.size / 2 : output.size;
    if (*inputs[0] > framePlaneSize || *inputs[2] != fourState)
      return TALOS_RT_INVALID_BYTECODE;
    std::memset(frame.data + output.offset, 0, output.size);
    void *unknown =
        fourState ? frame.data + output.offset + framePlaneSize : nullptr;
    return talos_rt_v1_container_export_fixed(
        readManaged(inputRegister(0)), frame.data + output.offset, unknown,
        *inputs[0], *inputs[1], fourState, *inputs[3], *inputs[4]);
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_SWAP: {
    auto left = scalar(1);
    auto right = scalar(2);
    return left && right
               ? talos_rt_v1_container_swap(readManaged(inputRegister(0)),
                                            static_cast<int64_t>(*left),
                                            static_cast<int64_t>(*right))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_DELETE:
    return talos_rt_v1_container_delete(readManaged(inputRegister(0)));
  case TALOS_RT_INTRINSIC_V1_QUEUE_DELETE: {
    auto index = scalar(1);
    return index ? talos_rt_v1_queue_delete_index(readManaged(inputRegister(0)),
                                                  static_cast<int64_t>(*index))
                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_QUEUE_INSERT: {
    auto index = scalar(1);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!index)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    Layout input = layoutAt(image, frame.function, inputRegister(2));
    if (input.kind == TALOS_RT_DBREG_HANDLE) {
      int64_t event = kInvalidHandleStart;
      std::memcpy(&event, frame.data + input.offset + 16, sizeof(event));
      return talos_rt_v1_queue_insert(lane, readManaged(inputRegister(0)),
                                      static_cast<int64_t>(*index), &event,
                                      nullptr);
    }
    uint64_t planeSize =
        input.kind == TALOS_RT_DBREG_LOGIC ? input.size / 2 : input.size;
    const void *unknown = input.kind == TALOS_RT_DBREG_LOGIC
                              ? frame.data + input.offset + planeSize
                              : nullptr;
    return talos_rt_v1_queue_insert(lane, readManaged(inputRegister(0)),
                                    static_cast<int64_t>(*index),
                                    frame.data + input.offset, unknown);
  }
  case TALOS_RT_INTRINSIC_V1_MAILBOX_CREATE: {
    std::array<std::optional<uint64_t>, 7> inputs;
    for (uint32_t index = 0; index != 6; ++index)
      inputs[index] = scalar(index);
    inputs[6] = scalar(7);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    std::optional<ByteSpan> trace =
        readByteSpan(image, frame, inputRegister(6));
    if (!trace || trace->size % sizeof(talos_rt_element_trace_slot_v1) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_element_trace_slot_v1> traceSlots(
        trace->size / sizeof(talos_rt_element_trace_slot_v1));
    if (!traceSlots.empty())
      std::memcpy(traceSlots.data(), trace->data, trace->size);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_status status = talos_rt_v1_mailbox_create_typed(
        lane, *inputs[0], static_cast<uint32_t>(*inputs[1]),
        static_cast<uint32_t>(*inputs[2]), *inputs[3], *inputs[4], *inputs[5],
        traceSlots.data(), traceSlots.size(), static_cast<int64_t>(*inputs[6]),
        &result);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_MAILBOX_NUM: {
    uint32_t count = 0;
    talos_rt_status status =
        talos_rt_v1_mailbox_num(readManaged(inputRegister(0)), &count);
    return status == TALOS_RT_OK ? sentinel(0, count) : status;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_FRAME_BIND: {
    auto id = scalar(0);
    Layout reference = layoutAt(image, frame.function, inputRegister(1));
    const uint8_t *address = frame.data + reference.offset;
    uint64_t stable = 0;
    if (!id ||
        read32(address) !=
            (kAutomaticHandleKind | TALOS_RT_DESCRIPTOR_STORAGE) ||
        !encodeCanonicalHandle(address, stable))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_vpi_frame_bind(context, *id, stable);
  }
  case TALOS_RT_INTRINSIC_V1_BOX_BIND_TYPE: {
    auto id = scalar(1);
    return id ? talos_rt_v1_box_bind_type(context,
                                          readManaged(inputRegister(0)), *id)
              : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_BOX_IS_TYPE: {
    auto typeID = scalar(1);
    return typeID ? sentinel(0, talos_rt_v1_box_is_type(
                                    readManaged(inputRegister(0)), *typeID))
                  : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_MAILBOX_TRY_PUT: {
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    uint32_t success = 0;
    talos_rt_status status;
    if (input.kind == TALOS_RT_DBREG_HANDLE) {
      int64_t event = kInvalidHandleStart;
      std::memcpy(&event, frame.data + input.offset + 16, sizeof(event));
      status = talos_rt_v1_mailbox_try_put_checked(
          lane, readManaged(inputRegister(0)), &event, sizeof(event), nullptr,
          0, &success);
    } else {
      uint64_t planeSize =
          input.kind == TALOS_RT_DBREG_LOGIC ? input.size / 2 : input.size;
      const void *unknown = input.kind == TALOS_RT_DBREG_LOGIC
                                ? frame.data + input.offset + planeSize
                                : nullptr;
      status = talos_rt_v1_mailbox_try_put_checked(
          lane, readManaged(inputRegister(0)), frame.data + input.offset,
          planeSize, unknown, unknown ? planeSize : 0, &success);
    }
    return status == TALOS_RT_OK ? sentinel(0, success) : status;
  }
  case TALOS_RT_INTRINSIC_V1_MAILBOX_TRY_PEEK:
  case TALOS_RT_INTRINSIC_V1_MAILBOX_TRY_GET: {
    Layout output = layoutAt(image, frame.function, outputRegister(1));
    std::memset(frame.data + output.offset, 0, output.size);
    uint32_t present = 0;
    bool remove = signature.id == TALOS_RT_INTRINSIC_V1_MAILBOX_TRY_GET;
    talos_rt_status status;
    if (output.kind == TALOS_RT_DBREG_HANDLE) {
      uint64_t event = UINT64_MAX;
      status = remove ? talos_rt_v1_mailbox_try_get_checked(
                            readManaged(inputRegister(0)), &event,
                            sizeof(event), nullptr, 0, &present)
                      : talos_rt_v1_mailbox_try_peek_checked(
                            readManaged(inputRegister(0)), &event,
                            sizeof(event), nullptr, 0, &present);
      if (status == TALOS_RT_OK) {
        uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
        int64_t start = static_cast<int64_t>(event);
        int64_t begin = start == kInvalidHandleStart ? 0 : start;
        int64_t end = start == kInvalidHandleStart
                          ? 0
                          : (start == INT64_MAX ? start : start + 1);
        std::memcpy(frame.data + output.offset, &kind, sizeof(kind));
        std::memcpy(frame.data + output.offset + 8, &begin, sizeof(begin));
        std::memcpy(frame.data + output.offset + 16, &start, sizeof(start));
        std::memcpy(frame.data + output.offset + 24, &end, sizeof(end));
      }
    } else {
      uint64_t planeSize =
          output.kind == TALOS_RT_DBREG_LOGIC ? output.size / 2 : output.size;
      void *unknown = output.kind == TALOS_RT_DBREG_LOGIC
                          ? frame.data + output.offset + planeSize
                          : nullptr;
      status =
          remove
              ? talos_rt_v1_mailbox_try_get_checked(
                    readManaged(inputRegister(0)), frame.data + output.offset,
                    planeSize, unknown, unknown ? planeSize : 0, &present)
              : talos_rt_v1_mailbox_try_peek_checked(
                    readManaged(inputRegister(0)), frame.data + output.offset,
                    planeSize, unknown, unknown ? planeSize : 0, &present);
    }
    return status == TALOS_RT_OK ? sentinel(0, present) : status;
  }
  case TALOS_RT_INTRINSIC_V1_SEMAPHORE_CREATE: {
    std::optional<uint64_t> keys = scalar(0);
    if (!keys)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_status status = talos_rt_v1_semaphore_create(
        lane, static_cast<int32_t>(*keys), &result);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_SEMAPHORE_PUT: {
    std::optional<uint64_t> keys = scalar(1);
    return keys ? talos_rt_v1_semaphore_put(readManaged(inputRegister(0)),
                                            static_cast<int32_t>(*keys))
                : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_SEMAPHORE_TRY_GET: {
    std::optional<uint64_t> keys = scalar(1);
    if (!keys)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t success = 0;
    talos_rt_status status = talos_rt_v1_semaphore_try_get(
        readManaged(inputRegister(0)), static_cast<int32_t>(*keys), &success);
    return status == TALOS_RT_OK ? sentinel(0, success) : status;
  }
  case TALOS_RT_INTRINSIC_V1_EVENT_CREATE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    uint64_t stableID = UINT64_MAX;
    talos_rt_status status =
        talos_rt_v1_scheduler_event_create(context, &stableID);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
    int64_t start = static_cast<int64_t>(stableID);
    int64_t end = start == INT64_MAX ? start : start + 1;
    std::memset(frame.data + output.offset, 0, output.size);
    std::memcpy(frame.data + output.offset, &kind, sizeof(kind));
    std::memcpy(frame.data + output.offset + 8, &start, sizeof(start));
    std::memcpy(frame.data + output.offset + 16, &start, sizeof(start));
    std::memcpy(frame.data + output.offset + 24, &end, sizeof(end));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_AGGREGATE_CREATE_EVENTS: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    auto table = bytes(1);
    if (!context || !table || table->size % sizeof(uint64_t) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint64_t> offsets(table->size / sizeof(uint64_t));
    if (!offsets.empty())
      std::memcpy(offsets.data(), table->data, table->size);
    // Events live in the value plane, ahead of a four-state unknown plane.
    uint64_t planeSize =
        output.kind == TALOS_RT_DBREG_LOGIC ? output.size / 2 : output.size;
    for (uint64_t offset : offsets)
      if (offset > planeSize * 8 || planeSize * 8 - offset < 64)
        return TALOS_RT_INVALID_BYTECODE;
    std::memmove(frame.data + output.offset, frame.data + input.offset,
                 output.size);
    return talos_rt_v1_scheduler_events_create_at(
        context, frame.data + output.offset, offsets.data(), offsets.size());
  }
  case TALOS_RT_INTRINSIC_V1_AGGREGATE_CREATE_STRINGS: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    auto table = bytes(1);
    if (!context || !table || table->size == 0 ||
        table->size % sizeof(uint64_t) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint64_t> words(table->size / sizeof(uint64_t));
    std::memcpy(words.data(), table->data, table->size);
    // Strings live in the value plane, ahead of a four-state unknown plane.
    uint64_t planeSize =
        output.kind == TALOS_RT_DBREG_LOGIC ? output.size / 2 : output.size;
    std::memmove(frame.data + output.offset, frame.data + input.offset,
                 output.size);
    talos_rt_status status = talos_rt_v1_strings_create_at(
        talos_rt_v1_gc_current_lane(context), frame.data + output.offset,
        planeSize, words.data(), words.size());
    return status == TALOS_RT_INVALID_ARGUMENT ? TALOS_RT_INVALID_BYTECODE
                                               : status;
  }
  case TALOS_RT_INTRINSIC_V1_ARRAY_UNIQUE_KEY: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    auto plan = bytes(1);
    if (!plan)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    const uint8_t *value = frame.data + input.offset;
    bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
    uint64_t planeSize = fourState ? input.size / 2 : input.size;
    const uint8_t *unknown = fourState ? value + planeSize : nullptr;
    talos_rt_string_v1 key = 0;
    uint32_t matchable = 0;
    talos_rt_status status = talos_rt_v1_array_unique_key(
        lane, value, unknown, planeSize,
        reinterpret_cast<const uint8_t *>(plan->data), plan->size, &key,
        &matchable);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), key))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, matchable);
  }
  case TALOS_RT_INTRINSIC_V1_CONTAINER_EPOCH:
    return writeScalar(
               image, frame, outputRegister(0),
               talos_rt_v1_container_epoch(readManaged(inputRegister(0))))
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_BYTECODE;
  case TALOS_RT_INTRINSIC_V1_CONTAINER_NOTIFY_OWNER: {
    auto previousEpoch = scalar(2);
    if (!previousEpoch)
      return TALOS_RT_INVALID_BYTECODE;
    Layout refLayout = layoutAt(image, frame.function, inputRegister(0));
    talos_rt_object_v1 *owner = nullptr;
    uint64_t payload = UINT64_MAX;
    uint32_t managed = 0;
    if (refLayout.kind == TALOS_RT_DBREG_HANDLE) {
      uint32_t kind = 0;
      std::memcpy(&kind, frame.data + refLayout.offset, sizeof(kind));
      if ((kind & kLocalHandleKind) != 0)
        return TALOS_RT_OK;
      if (!encodeCanonicalHandle(frame.data + refLayout.offset, payload))
        return TALOS_RT_INVALID_HANDLE;
    } else if (refLayout.kind == TALOS_RT_DBREG_MANAGED_REF) {
      if (!readManagedRef(inputRegister(0), owner, payload))
        return TALOS_RT_INVALID_BYTECODE;
      managed = 1;
    } else if (refLayout.kind == TALOS_RT_DBREG_ARGUMENT_REF) {
      if (!readArgumentRef(inputRegister(0), owner, payload, managed))
        return TALOS_RT_INVALID_BYTECODE;
    } else {
      return TALOS_RT_INVALID_BYTECODE;
    }
    return talos_rt_v1_container_notify_owner(
        context, readManaged(inputRegister(1)), *previousEpoch, owner, payload,
        managed);
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_CREATE: {
    // The pattern plans of the elements and of an element key can follow.
    bool patterns = site.inputCount == 11 || site.inputCount == 19;
    uint32_t inputCount = site.inputCount - (patterns ? 2 : 0);
    bool elementKey = inputCount == 17;
    if (!elementKey && inputCount != 9)
      return TALOS_RT_INVALID_BYTECODE;
    std::array<std::optional<uint64_t>, 14> inputs;
    for (uint32_t index = 0; index != 6; ++index)
      inputs[index] = scalar(index);
    inputs[6] = scalar(7);
    inputs[7] = scalar(8);
    for (uint32_t index = 0; elementKey && index != 6; ++index)
      inputs[8 + index] = scalar(9 + index);
    if (std::any_of(inputs.begin(), inputs.begin() + (elementKey ? 14 : 8),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    auto readTrace = [&](uint32_t operand,
                         std::vector<talos_rt_element_trace_slot_v1> &slots) {
      std::optional<ByteSpan> trace =
          readByteSpan(image, frame, inputRegister(operand));
      if (!trace || trace->size % sizeof(talos_rt_element_trace_slot_v1) != 0)
        return false;
      slots.resize(trace->size / sizeof(talos_rt_element_trace_slot_v1));
      if (!slots.empty())
        std::memcpy(slots.data(), trace->data, trace->size);
      return true;
    };
    std::vector<talos_rt_element_trace_slot_v1> slots;
    if (!readTrace(6, slots))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *result = nullptr;
    talos_rt_status status;
    if (elementKey) {
      std::vector<talos_rt_element_trace_slot_v1> keySlots;
      std::optional<ByteSpan> plan =
          readByteSpan(image, frame, inputRegister(16));
      if (*inputs[6] != TALOS_RT_ASSOC_KEY_ELEMENT ||
          !readTrace(15, keySlots) || !plan)
        return TALOS_RT_INVALID_BYTECODE;
      status = talos_rt_v1_assoc_create_element_keyed(
          lane, *inputs[0], static_cast<uint32_t>(*inputs[1]),
          static_cast<uint32_t>(*inputs[2]), *inputs[3], *inputs[4], *inputs[5],
          slots.data(), slots.size(), *inputs[8],
          static_cast<uint32_t>(*inputs[9]), static_cast<uint32_t>(*inputs[10]),
          *inputs[11], *inputs[12], *inputs[13], keySlots.data(),
          keySlots.size(), reinterpret_cast<const uint8_t *>(plan->data),
          plan->size, &result);
    } else {
      status = talos_rt_v1_assoc_create_typed(
          lane, *inputs[0], static_cast<uint32_t>(*inputs[1]),
          static_cast<uint32_t>(*inputs[2]), *inputs[3], *inputs[4], *inputs[5],
          slots.data(), slots.size(), static_cast<uint32_t>(*inputs[6]),
          *inputs[7], &result);
    }
    for (uint32_t index = 0; patterns && status == TALOS_RT_OK && index != 2;
         ++index) {
      std::optional<ByteSpan> pattern =
          readByteSpan(image, frame, inputRegister(inputCount + index));
      if (!pattern || (pattern->size != 0 && index == 1 && !elementKey))
        return TALOS_RT_INVALID_BYTECODE;
      if (pattern->size != 0)
        status = talos_rt_v1_element_type_attach_pattern(
            lane, *inputs[index == 0 ? 0 : 8],
            reinterpret_cast<const uint8_t *>(pattern->data), pattern->size);
    }
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_READ: {
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    talos_rt_assoc_key_v1 key{};
    if (!readAssocKey(array, inputRegister(1), key))
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    std::memset(frame.data + output.offset, 0, output.size);
    auto read = [&](void *value, uint64_t size, void *unknown) {
      uint64_t unknownSize = unknown ? size : 0;
      if (site.outputCount == 1 && signature.flags == 1) {
        uint32_t present;
        return talos_rt_v1_assoc_read_quiet(array, &key, value, size, unknown,
                                            unknownSize, &present);
      }
      // Older images interned the location alone. Its constant offset
      // identifies the site when no source number precedes the string.
      uint32_t number = signature.flags;
      const char *location = "<unknown>:0:0";
      if (signature.flags >= 2) {
        auto *record = image.data + image.constants + (signature.flags - 2);
        if (!record[0]) {
          number = read32(record + 1);
          record += 5;
        }
        location = reinterpret_cast<const char *>(record);
      }
      if (site.outputCount == 2) {
        uint32_t present = 0;
        talos_rt_status status =
            signature.flags == 0
                ? talos_rt_v1_assoc_read_quiet(array, &key, value, size,
                                               unknown, unknownSize, &present)
                : talos_rt_v1_assoc_try_read(
                      array, &key, value, size, unknown, unknownSize, &present,
                      signature.flags == 1 ? nullptr : location, number);
        return status == TALOS_RT_OK ? sentinel(1, present) : status;
      }
      return talos_rt_v1_assoc_read_at(array, &key, value, size, unknown,
                                       unknownSize, location, number);
    };
    if (output.kind == TALOS_RT_DBREG_HANDLE) {
      uint64_t event = UINT64_MAX;
      talos_rt_status status = read(&event, sizeof(event), nullptr);
      if (status != TALOS_RT_OK)
        return status;
      uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
      int64_t start = static_cast<int64_t>(event);
      int64_t begin = start == kInvalidHandleStart ? 0 : start;
      int64_t end = start == kInvalidHandleStart
                        ? 0
                        : (start == INT64_MAX ? start : start + 1);
      std::memcpy(frame.data + output.offset, &kind, sizeof(kind));
      std::memcpy(frame.data + output.offset + 8, &begin, sizeof(begin));
      std::memcpy(frame.data + output.offset + 16, &start, sizeof(start));
      std::memcpy(frame.data + output.offset + 24, &end, sizeof(end));
      return TALOS_RT_OK;
    }
    uint64_t planeSize =
        output.kind == TALOS_RT_DBREG_LOGIC ? output.size / 2 : output.size;
    void *unknown = output.kind == TALOS_RT_DBREG_LOGIC
                        ? frame.data + output.offset + planeSize
                        : nullptr;
    return read(frame.data + output.offset, planeSize, unknown);
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_EXISTS: {
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    talos_rt_assoc_key_v1 key{};
    if (!readAssocKey(array, inputRegister(1), key))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t exists = 0;
    talos_rt_status status = talos_rt_v1_assoc_exists(array, &key, &exists);
    return status == TALOS_RT_OK ? sentinel(0, exists) : status;
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_HAS_DEFAULT:
    return sentinel(
        0, talos_rt_v1_assoc_has_default(readManaged(inputRegister(0))));
  case TALOS_RT_INTRINSIC_V1_ASSOC_DELETE: {
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    talos_rt_assoc_key_v1 key{};
    return readAssocKey(array, inputRegister(1), key)
               ? talos_rt_v1_assoc_delete(array, &key)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_DEFAULT: {
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (input.kind == TALOS_RT_DBREG_HANDLE) {
      int64_t event = kInvalidHandleStart;
      std::memcpy(&event, frame.data + input.offset + 16, sizeof(event));
      return talos_rt_v1_assoc_set_default_checked(lane, array, &event,
                                                   sizeof(event), nullptr, 0);
    }
    uint64_t planeSize =
        input.kind == TALOS_RT_DBREG_LOGIC ? input.size / 2 : input.size;
    const void *unknown = input.kind == TALOS_RT_DBREG_LOGIC
                              ? frame.data + input.offset + planeSize
                              : nullptr;
    return talos_rt_v1_assoc_set_default_checked(
        lane, array, frame.data + input.offset, planeSize, unknown,
        unknown ? planeSize : 0);
  }
  case TALOS_RT_INTRINSIC_V1_ASSOC_TRAVERSE: {
    auto direction = scalar(2);
    auto endpoint = scalar(3);
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    talos_rt_assoc_key_v1 key{};
    if (!direction || !endpoint || (*endpoint != 0 && *endpoint != 1) ||
        (static_cast<int64_t>(*direction) != -1 &&
         static_cast<int64_t>(*direction) != 1) ||
        !readAssocKey(array, inputRegister(1), key))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    uint32_t succeeded = 0;
    talos_rt_status status;
    if (*endpoint)
      status = static_cast<int64_t>(*direction) > 0
                   ? talos_rt_v1_assoc_first(lane, array, &key, &succeeded)
                   : talos_rt_v1_assoc_last(lane, array, &key, &succeeded);
    else
      status = static_cast<int64_t>(*direction) > 0
                   ? talos_rt_v1_assoc_next(lane, array, &key, &succeeded)
                   : talos_rt_v1_assoc_prev(lane, array, &key, &succeeded);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeAssocKey(outputRegister(0), key))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, succeeded);
  }
  case TALOS_RT_INTRINSIC_V1_REFERENCE_PATH_ASSOC: {
    talos_rt_object_v1 *array = readManaged(inputRegister(0));
    talos_rt_assoc_key_v1 key{};
    talos_rt_object_v1 *watchOwner = nullptr;
    uint64_t ownerPayload = 0;
    uint32_t ownerManaged = 0;
    if (!readAssocKey(array, inputRegister(1), key) ||
        !readArgumentRef(inputRegister(2), watchOwner, ownerPayload,
                         ownerManaged))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *path = nullptr;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    talos_rt_status status = talos_rt_v1_reference_path_assoc_create(
        lane, array, &key, watchOwner, ownerPayload, ownerManaged, stateValue,
        stateUnknown, image.stateBitCount, &path);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), path)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_BOUNDED: {
    auto bound = scalar(0);
    uint64_t result = 0;
    if (!bound)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_random_bounded(context, *bound, &result);
    return status == TALOS_RT_OK ? sentinel(0, result) : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_DISTRIBUTION: {
    auto distribution = scalar(0), seed = scalar(1), first = scalar(2),
         second = scalar(3);
    if (!distribution || !seed || !first || !second ||
        *distribution > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = 0;
    int32_t nextSeed = 0;
    talos_rt_status status = talos_rt_v1_random_distribution(
        context, static_cast<talos_rt_distribution>(*distribution),
        static_cast<int32_t>(*seed), static_cast<int32_t>(*first),
        static_cast<int32_t>(*second), &result, &nextSeed);
    if (status != TALOS_RT_OK ||
        !writeScalar(image, frame, outputRegister(0),
                     static_cast<uint32_t>(result)) ||
        !writeScalar(image, frame, outputRegister(1),
                     static_cast<uint32_t>(nextSeed)))
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_BYTECODE : status;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_CYCLE_NEXT: {
    auto key = scalar(0), position = scalar(1), width = scalar(2);
    if (!key || !position || !width || *width > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t nextPosition = 0;
    uint64_t value = 0;
    talos_rt_status status = talos_rt_v1_random_cycle_next(
        *key, *position, static_cast<uint32_t>(*width), &nextPosition, &value);
    if (status != TALOS_RT_OK ||
        !writeScalar(image, frame, outputRegister(0), nextPosition) ||
        !writeScalar(image, frame, outputRegister(1), value))
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_BYTECODE : status;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_NEXT: {
    uint64_t result = 0;
    talos_rt_status status = talos_rt_v1_random_next(context, &result);
    return status == TALOS_RT_OK ? sentinel(0, result) : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_LEGACY: {
    int32_t result = 0;
    talos_rt_status status = talos_rt_v1_random_legacy(context, &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SEED: {
    auto seed = scalar(0);
    return seed ? talos_rt_v1_random_seed(context, *seed)
                : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_RESERVE_SOURCE: {
    auto source = scalar(0);
    return source ? talos_rt_v1_random_reserve_source(context, *source)
                  : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOURCE_ENTER: {
    auto source = scalar(0);
    if (!source)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t activation = 0;
    auto status =
        talos_rt_v1_random_source_enter(context, *source, &activation);
    return status == TALOS_RT_OK ? sentinel(0, activation) : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOURCE_LEAVE: {
    auto activation = scalar(0);
    return activation ? talos_rt_v1_random_source_leave(context, *activation)
                      : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_INITIALIZATION_ENTER: {
    auto scope = scalar(0);
    if (!scope)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t activation = 0;
    auto status =
        talos_rt_v1_random_initialization_enter(context, *scope, &activation);
    return status == TALOS_RT_OK ? sentinel(0, activation) : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_INITIALIZATION_LEAVE: {
    auto activation = scalar(0);
    return activation
               ? talos_rt_v1_random_initialization_leave(context, *activation)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_GET_STATE: {
    talos_rt_random_state_v1 state{};
    talos_rt_status status = talos_rt_v1_random_get_state(context, &state);
    if (status != TALOS_RT_OK)
      return status;
    status = sentinel(0, state.state);
    return status == TALOS_RT_OK ? sentinel(1, state.increment) : status;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SET_STATE: {
    auto state = scalar(0);
    auto increment = scalar(1);
    if (!state || !increment)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_random_state_v1 snapshot{*state, *increment};
    return talos_rt_v1_random_set_state(context, &snapshot);
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE: {
    std::optional<ByteSpan> program = bytes(0);
    auto start = scalar(1), mutableMask = scalar(2), constraintMask = scalar(3),
         maxAttempts = scalar(4);
    if (!program || !start || !mutableMask || !constraintMask || !maxAttempts)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint64_t> captures;
    captures.reserve(site.inputCount - 5);
    for (uint32_t index = 5; index != site.inputCount; ++index) {
      auto capture = scalar(index);
      if (!capture)
        return TALOS_RT_INVALID_BYTECODE;
      captures.push_back(*capture);
    }
    uint64_t assignment = 0;
    uint32_t success = 0;
    talos_rt_status status = talos_rt_v1_random_solve_modes(
        context, program->data, program->size, *start, *mutableMask,
        *constraintMask, *maxAttempts, captures.data(), captures.size(),
        &assignment, &success);
    if (status != TALOS_RT_OK ||
        !writeScalar(image, frame, outputRegister(0), assignment) ||
        !writeScalar(image, frame, outputRegister(1), success))
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_BYTECODE : status;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_STATE: {
    std::optional<ByteSpan> program = bytes(0);
    auto start = scalar(1), mutableMask = scalar(2), constraintMask = scalar(3),
         maxAttempts = scalar(4), rngState = scalar(5),
         rngIncrement = scalar(6);
    if (!program || !start || !mutableMask || !constraintMask || !maxAttempts ||
        !rngState || !rngIncrement)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint64_t> captures;
    captures.reserve(site.inputCount - 7);
    for (uint32_t index = 7; index != site.inputCount; ++index) {
      auto capture = scalar(index);
      if (!capture)
        return TALOS_RT_INVALID_BYTECODE;
      captures.push_back(*capture);
    }
    uint64_t assignment = 0;
    uint64_t nextRngState = 0;
    uint32_t success = 0;
    talos_rt_status status = talos_rt_v1_random_solve_modes_state(
        context, program->data, program->size, *start, *mutableMask,
        *constraintMask, *maxAttempts, *rngState, *rngIncrement,
        captures.data(), captures.size(), &assignment, &success, &nextRngState);
    if (status != TALOS_RT_OK ||
        !writeScalar(image, frame, outputRegister(0), assignment) ||
        !writeScalar(image, frame, outputRegister(1), success) ||
        !writeScalar(image, frame, outputRegister(2), nextRngState))
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_BYTECODE : status;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_WIDE_STATE:
  case TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_SEQUENCE_STATE:
  case TALOS_RT_INTRINSIC_V1_RANDOM_FUNCTION_STAGE: {
    bool stage = signature.id == TALOS_RT_INTRINSIC_V1_RANDOM_FUNCTION_STAGE;
    bool sequence =
        signature.id == TALOS_RT_INTRINSIC_V1_RANDOM_SOLVE_SEQUENCE_STATE;
    std::optional<ByteSpan> program = bytes(0);
    auto constraintMask = scalar(3), maxAttempts = scalar(4),
         rngState = scalar(5), rngIncrement = scalar(6);
    if (!program || !constraintMask || !maxAttempts || !rngState ||
        !rngIncrement)
      return TALOS_RT_INVALID_BYTECODE;
    Layout startLayout = layoutAt(image, frame.function, inputRegister(1));
    Layout mutableLayout = layoutAt(image, frame.function, inputRegister(2));
    Layout assignmentLayout =
        layoutAt(image, frame.function, outputRegister(0));
    if (startLayout.kind != TALOS_RT_DBREG_BITS ||
        mutableLayout.kind != TALOS_RT_DBREG_BITS ||
        mutableLayout.width != startLayout.width ||
        assignmentLayout.kind != TALOS_RT_DBREG_BITS ||
        assignmentLayout.width != startLayout.width)
      return TALOS_RT_INVALID_BYTECODE;
    Layout remainingLayout{};
    if (stage) {
      remainingLayout = layoutAt(image, frame.function, outputRegister(3));
      if (remainingLayout.kind != TALOS_RT_DBREG_BITS ||
          remainingLayout.width != startLayout.width)
        return TALOS_RT_INVALID_BYTECODE;
    }
    Logic start = readLogic(frame.data, startLayout);
    Logic mutableMask = readLogic(frame.data, mutableLayout);
    std::vector<uint64_t> captures;
    std::vector<uint32_t> captureWidths;
    TALOS_RT_TRY {
      for (uint32_t index = 7; index != site.inputCount; ++index) {
        Layout layout = layoutAt(image, frame.function, inputRegister(index));
        if (sequence && layout.kind == TALOS_RT_DBREG_MANAGED &&
            layout.flags == 0) {
          captures.push_back(talos_rt_managed_word_from_object(
              readManaged(inputRegister(index))));
          captureWidths.push_back(64);
          continue;
        }
        if (layout.kind != TALOS_RT_DBREG_BITS)
          return TALOS_RT_INVALID_BYTECODE;
        captureWidths.push_back(layout.width);
        Logic capture = readLogic(frame.data, layout);
        captures.insert(captures.end(), capture.value.begin(),
                        capture.value.end());
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    Logic assignment{start.width, false, LimbVector(limbCount(start.width)),
                     LimbVector(limbCount(start.width))};
    Logic remaining;
    if (stage)
      remaining = Logic{start.width, false, LimbVector(limbCount(start.width)),
                        LimbVector(limbCount(start.width))};
    uint64_t nextRngState = 0;
    uint32_t success = 0, complete = 0;
    talos_rt_status status;
    if (stage)
      status = talos_rt_v1_random_function_stage(
          context, program->data, program->size, start.value.data(),
          mutableMask.value.data(), start.value.size(), *constraintMask,
          *maxAttempts, *rngState, *rngIncrement, captures.data(),
          captures.size(), captureWidths.data(), captureWidths.size(),
          assignment.value.data(), &success, &nextRngState,
          remaining.value.data(), &complete);
    else
      status = talos_rt_v1_random_solve_wide_modes_state(
          context, program->data, program->size, start.value.data(),
          mutableMask.value.data(), start.value.size(), *constraintMask,
          *maxAttempts, *rngState, *rngIncrement, captures.data(),
          captures.size(), captureWidths.data(), captureWidths.size(),
          assignment.value.data(), &success, &nextRngState);
    if (status != TALOS_RT_OK)
      return status;
    writeLogic(frame.data, assignmentLayout, assignment);
    if (!writeScalar(image, frame, outputRegister(1), success) ||
        !writeScalar(image, frame, outputRegister(2), nextRngState))
      return TALOS_RT_INVALID_BYTECODE;
    if (stage) {
      writeLogic(frame.data, remainingLayout, remaining);
      if (!writeScalar(image, frame, outputRegister(4), complete))
        return TALOS_RT_INVALID_BYTECODE;
    }
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_CYCLE_SAMPLE: {
    auto program = bytes(0);
    auto constraintMask = scalar(3), rngState = scalar(4),
         rngIncrement = scalar(5), key = scalar(6), position = scalar(7),
         offset = scalar(9), width = scalar(10);
    // The cycle's domain identity is a managed string register.
    talos_rt_string_v1 domain = 0;
    if (!program || !constraintMask || !rngState || !rngIncrement || !key ||
        !position || !readString(inputRegister(8), domain) || !offset ||
        !width || *offset > UINT32_MAX || *width > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    Layout startLayout = layoutAt(image, frame.function, inputRegister(1));
    Layout mutableLayout = layoutAt(image, frame.function, inputRegister(2));
    Layout assignmentLayout =
        layoutAt(image, frame.function, outputRegister(0));
    Logic start = readLogic(frame.data, startLayout);
    Logic mutableMask = readLogic(frame.data, mutableLayout);
    std::vector<uint64_t> captures;
    std::vector<uint32_t> captureWidths;
    TALOS_RT_TRY {
      for (uint32_t index = 11; index != site.inputCount; ++index) {
        Layout layout = layoutAt(image, frame.function, inputRegister(index));
        captureWidths.push_back(layout.width);
        Logic capture = readLogic(frame.data, layout);
        captures.insert(captures.end(), capture.value.begin(),
                        capture.value.end());
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    Logic assignment{start.width, false, LimbVector(limbCount(start.width)),
                     LimbVector(limbCount(start.width))};
    uint64_t nextState = 0, nextKey = 0, nextPosition = 0;
    talos_rt_string_v1 nextDomain = 0;
    uint32_t success = 0;
    talos_rt_status status = talos_rt_v1_random_cycle_sample(
        context, program->data, program->size, start.value.data(),
        mutableMask.value.data(), start.value.size(), *constraintMask,
        *rngState, *rngIncrement, *key, *position, domain, *offset, *width,
        captures.data(), captures.size(), captureWidths.data(),
        captureWidths.size(), assignment.value.data(), &success, &nextState,
        &nextKey, &nextPosition, &nextDomain);
    if (status != TALOS_RT_OK)
      return status;
    writeLogic(frame.data, assignmentLayout, assignment);
    if (!writeScalar(image, frame, outputRegister(1), success) ||
        !writeScalar(image, frame, outputRegister(2), nextState) ||
        !writeScalar(image, frame, outputRegister(3), nextKey) ||
        !writeScalar(image, frame, outputRegister(4), nextPosition) ||
        !writeString(outputRegister(5), nextDomain))
      return TALOS_RT_INVALID_BYTECODE;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_REAL_TO_RANK: {
    Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
    Layout rankLayout = layoutAt(image, frame.function, outputRegister(0));
    bool shortReal = valueLayout.kind == TALOS_RT_DBREG_REAL32;
    uint32_t width =
        shortReal ? TALOS_RT_REAL32_RANK_BITS : TALOS_RT_REAL64_RANK_BITS;
    if ((!shortReal && valueLayout.kind != TALOS_RT_DBREG_REAL64) ||
        valueLayout.size != (shortReal ? sizeof(float) : sizeof(double)) ||
        rankLayout.kind != TALOS_RT_DBREG_BITS || rankLayout.width != width)
      return TALOS_RT_INVALID_BYTECODE;
    TALOS_RT_TRY {
      Logic rank{width, false, LimbVector(limbCount(width)),
                 LimbVector(limbCount(width))};
      talos_rt_status status;
      if (shortReal) {
        float value;
        std::memcpy(&value, frame.data + valueLayout.offset, sizeof(value));
        status = talos_rt_v1_random_real32_to_rank(value, rank.value.data(),
                                                   rank.value.size());
      } else {
        double value;
        std::memcpy(&value, frame.data + valueLayout.offset, sizeof(value));
        status = talos_rt_v1_random_real64_to_rank(value, rank.value.data(),
                                                   rank.value.size());
      }
      if (status != TALOS_RT_OK && status != TALOS_RT_INVALID_ARGUMENT)
        return status;
      writeLogic(frame.data, rankLayout, rank);
      if (!writeScalar(image, frame, outputRegister(1), status == TALOS_RT_OK))
        return TALOS_RT_INVALID_BYTECODE;
      return TALOS_RT_OK;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
  }
  case TALOS_RT_INTRINSIC_V1_RANDOM_REAL_FROM_RANK: {
    Layout rankLayout = layoutAt(image, frame.function, inputRegister(0));
    Layout valueLayout = layoutAt(image, frame.function, outputRegister(0));
    bool shortReal = valueLayout.kind == TALOS_RT_DBREG_REAL32;
    uint32_t width =
        shortReal ? TALOS_RT_REAL32_RANK_BITS : TALOS_RT_REAL64_RANK_BITS;
    if ((!shortReal && valueLayout.kind != TALOS_RT_DBREG_REAL64) ||
        valueLayout.size != (shortReal ? sizeof(float) : sizeof(double)) ||
        rankLayout.kind != TALOS_RT_DBREG_BITS || rankLayout.width != width)
      return TALOS_RT_INVALID_BYTECODE;
    TALOS_RT_TRY {
      Logic rank = readLogic(frame.data, rankLayout);
      talos_rt_status status;
      if (shortReal) {
        float value;
        status = talos_rt_v1_random_real32_from_rank(rank.value.data(),
                                                     rank.value.size(), &value);
        if (status == TALOS_RT_OK)
          std::memcpy(frame.data + valueLayout.offset, &value, sizeof(value));
      } else {
        double value;
        status = talos_rt_v1_random_real64_from_rank(rank.value.data(),
                                                     rank.value.size(), &value);
        if (status == TALOS_RT_OK)
          std::memcpy(frame.data + valueLayout.offset, &value, sizeof(value));
      }
      return status;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_POINT_HIT: {
    auto point = scalar(0);
    auto enabled = scalar(1);
    return point && enabled
               ? talos_rt_v1_coverage_point_hit(context, *point, *enabled != 0)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_PREPARE: {
    auto type = scalar(0), count = scalar(1);
    if (!type || !count || *count > UINT32_MAX ||
        site.inputCount != 2 + 2 * *count)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_functional_value_v1> expressions;
    TALOS_RT_TRY {
      expressions.resize(static_cast<size_t>(*count));
      for (uint32_t index = 0; index != *count; ++index) {
        auto id = scalar(2 + index);
        if (!id || !functionalValue(
                       inputRegister(2 + static_cast<uint32_t>(*count) + index),
                       *id, expressions[index]))
          return TALOS_RT_INVALID_BYTECODE;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    uint64_t token = 0;
    talos_rt_status status = talos_rt_v1_covergroup_prepare(
        context, *type, expressions.data(), expressions.size(), &token);
    return status == TALOS_RT_OK ? sentinel(0, token) : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_CANDIDATES: {
    auto token = scalar(0), selector = scalar(1), maximum = scalar(3);
    if (!token || !selector || !maximum || *maximum > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_covergroup_candidates(context, *token, *selector,
                                             readManaged(inputRegister(2)),
                                             static_cast<uint32_t>(*maximum));
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_BIND_WITH: {
    auto token = scalar(0), selector = scalar(1);
    if (!token || !selector)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_covergroup_bind_with(context, *token, *selector,
                                            readManaged(inputRegister(2)));
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_RELEASE_PREPARATION: {
    auto token = scalar(0);
    return token ? talos_rt_v1_covergroup_release_preparation(context, *token)
                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_CREATE: {
    auto type = scalar(0), formalCount = scalar(1), expressionCount = scalar(2);
    if (!type || !formalCount || !expressionCount ||
        *formalCount > UINT32_MAX || *expressionCount > UINT32_MAX ||
        site.inputCount != 3 + 3 * *formalCount + 2 * *expressionCount)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_functional_value_v1> formals, expressions;
    TALOS_RT_TRY {
      formals.resize(static_cast<size_t>(*formalCount));
      expressions.resize(static_cast<size_t>(*expressionCount));
      uint32_t idBase = 3;
      uint32_t widthBase =
          idBase + static_cast<uint32_t>(*formalCount + *expressionCount);
      uint32_t valueBase = widthBase + static_cast<uint32_t>(*formalCount);
      for (uint32_t index = 0; index != *formalCount; ++index) {
        auto id = scalar(idBase + index);
        auto referenceWidth = scalar(widthBase + index);
        if (!id || !referenceWidth ||
            !functionalValue(inputRegister(valueBase + index), *id,
                             formals[index], *referenceWidth))
          return TALOS_RT_INVALID_BYTECODE;
      }
      for (uint32_t index = 0; index != *expressionCount; ++index) {
        auto id = scalar(idBase + static_cast<uint32_t>(*formalCount) + index);
        if (!id ||
            !functionalValue(inputRegister(valueBase +
                                           static_cast<uint32_t>(*formalCount) +
                                           index),
                             *id, expressions[index]))
          return TALOS_RT_INVALID_BYTECODE;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    talos_rt_covergroup_v1 handle = 0;
    talos_rt_status status = talos_rt_v1_covergroup_create(
        context, *type, formals.data(), formals.size(), expressions.data(),
        expressions.size(), &handle);
    return status == TALOS_RT_OK ? sentinel(0, handle) : status;
  }
  case TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_REGISTER:
  case TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_MASK:
  case TALOS_RT_INTRINSIC_V1_EVENT_SNAPSHOT_FLUSH:
    if (!invokeEventSnapshotIntrinsic)
      return TALOS_RT_INVALID_BYTECODE;
    return invokeEventSnapshotIntrinsic(image, frame, context, site,
                                        signature.id);
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_CLOCK_EVENT_REGISTER:
    return decodeExactEventRegistration<false>(image, frame, context, site);
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_BLOCK_EVENT_REGISTER: {
    if (site.inputCount < 5 || site.outputCount != 0)
      return TALOS_RT_INVALID_BYTECODE;
    auto handle = scalar(0), observerCodeUnit = scalar(2),
         captureCountValue = scalar(3), eventCountValue = scalar(4);
    if (!handle || !observerCodeUnit || !captureCountValue ||
        !eventCountValue || *handle == 0 || *observerCodeUnit == 0 ||
        *captureCountValue > UINT32_MAX || *eventCountValue == 0 ||
        *eventCountValue > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t captureCount = static_cast<uint32_t>(*captureCountValue);
    uint32_t eventCount = static_cast<uint32_t>(*eventCountValue);
    uint64_t expectedInputs =
        uint64_t{5} + uint64_t{eventCount} * 2 + captureCount;
    if (expectedInputs != site.inputCount)
      return TALOS_RT_INVALID_BYTECODE;

    talos_rt_object_v1 *receiver = nullptr;
    Layout receiverLayout = layoutAt(image, frame.function, inputRegister(1));
    if (receiverLayout.kind == TALOS_RT_DBREG_MANAGED) {
      if (receiverLayout.size != 8)
        return TALOS_RT_INVALID_BYTECODE;
      receiver = readManaged(inputRegister(1));
    } else {
      auto nullReceiver = scalar(1);
      if (!nullReceiver || *nullReceiver != 0)
        return TALOS_RT_INVALID_BYTECODE;
    }

    const talos_rt_observer_descriptor_v1 *samplerDescriptor =
        talos::process::findObserverDescriptor(context->execution,
                                               *observerCodeUnit);
    if (!samplerDescriptor ||
        samplerDescriptor->capture_count != captureCount ||
        samplerDescriptor->result_width != 1 || samplerDescriptor->flags != 0)
      return TALOS_RT_INVALID_BYTECODE;

    std::vector<uint64_t> targetIDs;
    std::vector<uint32_t> eventKinds;
    std::vector<talos_rt_computed_capture_v1> captures;
    TALOS_RT_TRY {
      targetIDs.resize(eventCount);
      eventKinds.resize(eventCount);
      captures.resize(captureCount);
      uint32_t cursor = 5;
      for (uint64_t &targetID : targetIDs) {
        auto value = scalar(cursor++);
        if (!value || *value == 0)
          return TALOS_RT_INVALID_BYTECODE;
        targetID = *value;
      }
      for (uint32_t &eventKind : eventKinds) {
        auto value = scalar(cursor++);
        if (!value || *value > TALOS_RT_COVERGROUP_BLOCK_EVENT_END)
          return TALOS_RT_INVALID_BYTECODE;
        eventKind = static_cast<uint32_t>(*value);
      }
      for (uint32_t index = 0; index != captureCount; ++index)
        if (!readObserverCapture(image, frame, inputRegister(cursor++),
                                 samplerDescriptor->capture_abi[index],
                                 captures[index]))
          return TALOS_RT_INVALID_BYTECODE;
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    return talos_rt_v1_covergroup_block_event_register(
        context, *handle, receiver, *observerCodeUnit, captures.data(),
        captureCount, targetIDs.data(), eventKinds.data(), eventCount);
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_BLOCK_EVENT_FIRE: {
    if (site.inputCount != 3 || site.outputCount != 0)
      return TALOS_RT_INVALID_BYTECODE;
    auto targetID = scalar(0), eventKind = scalar(1);
    if (!targetID || *targetID == 0 || !eventKind ||
        *eventKind > TALOS_RT_COVERGROUP_BLOCK_EVENT_END)
      return TALOS_RT_INVALID_BYTECODE;

    talos_rt_object_v1 *receiver = nullptr;
    Layout receiverLayout = layoutAt(image, frame.function, inputRegister(2));
    if (receiverLayout.kind == TALOS_RT_DBREG_MANAGED) {
      if (receiverLayout.size != 8)
        return TALOS_RT_INVALID_BYTECODE;
      receiver = readManaged(inputRegister(2));
    } else {
      auto nullReceiver = scalar(2);
      if (!nullReceiver || *nullReceiver != 0)
        return TALOS_RT_INVALID_BYTECODE;
    }
    return talos_rt_v1_covergroup_block_event_fire(
        context, *targetID, static_cast<uint32_t>(*eventKind), receiver);
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_ENABLED: {
    auto handle = scalar(0);
    auto item = scalar(1);
    auto enabled = scalar(2);
    return handle && item && enabled && *enabled <= 1
               ? talos_rt_v1_covergroup_set_enabled(
                     context, *handle, *item, static_cast<uint32_t>(*enabled))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_NAME: {
    auto handle = scalar(0);
    talos_rt_string_v1 name = 0;
    return handle && readString(inputRegister(1), name)
               ? talos_rt_v1_covergroup_set_name(context, *handle, name)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_INTEGER_OPTION: {
    auto handle = scalar(0), item = scalar(1), option = scalar(2),
         value = scalar(3);
    return site.inputCount == 4 && site.outputCount == 0 && handle && item &&
                   option && value &&
                   ((*option >= TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
                     *option <= TALOS_RT_COVERGROUP_OPTION_AT_LEAST &&
                     *option != TALOS_RT_COVERGROUP_OPTION_COMMENT) ||
                    *option ==
                        TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING)
               ? talos_rt_v1_covergroup_set_integer_option(
                     context, *handle, *item, static_cast<uint32_t>(*option),
                     static_cast<int64_t>(*value))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_GET_INTEGER_OPTION: {
    auto handle = scalar(0), item = scalar(1), option = scalar(2);
    if (site.inputCount != 3 || site.outputCount != 1 || !handle || !item ||
        !option ||
        !((*option >= TALOS_RT_COVERGROUP_OPTION_WEIGHT &&
           *option <= TALOS_RT_COVERGROUP_OPTION_AT_LEAST &&
           *option != TALOS_RT_COVERGROUP_OPTION_COMMENT) ||
          *option == TALOS_RT_COVERGROUP_OPTION_CROSS_NUM_PRINT_MISSING ||
          (*option >= TALOS_RT_COVERGROUP_OPTION_AUTO_BIN_MAX &&
           *option <= TALOS_RT_COVERGROUP_OPTION_CROSS_RETAIN_AUTO_BINS)))
      return TALOS_RT_INVALID_BYTECODE;
    int64_t value = 0;
    talos_rt_status status = talos_rt_v1_covergroup_get_integer_option(
        context, *handle, *item, static_cast<uint32_t>(*option), &value);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint64_t>(value))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_GET_STRING_OPTION: {
    auto handle = scalar(0), item = scalar(1), option = scalar(2);
    if (site.inputCount != 3 || site.outputCount != 1 || !handle || !item ||
        !option ||
        (*option != TALOS_RT_COVERGROUP_OPTION_COMMENT &&
         (*option != TALOS_RT_COVERGROUP_OPTION_NAME || *item)))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_covergroup_get_string_option(
        lane, *handle, *item, static_cast<uint32_t>(*option), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_STRING_OPTION: {
    auto handle = scalar(0), item = scalar(1), option = scalar(2);
    talos_rt_string_v1 value = 0;
    return site.inputCount == 4 && site.outputCount == 0 && handle && item &&
                   option && *option == TALOS_RT_COVERGROUP_OPTION_COMMENT &&
                   readString(inputRegister(3), value)
               ? talos_rt_v1_covergroup_set_string_option(
                     context, *handle, *item, static_cast<uint32_t>(*option),
                     value)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_TYPE_INTEGER_OPTION: {
    auto type = scalar(0), item = scalar(1), option = scalar(2),
         value = scalar(3);
    return site.inputCount == 4 && site.outputCount == 0 && type && item &&
                   option && value &&
                   (*option == TALOS_RT_COVERGROUP_OPTION_WEIGHT ||
                    *option == TALOS_RT_COVERGROUP_OPTION_GOAL ||
                    *option == TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES ||
                    *option == TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST)
               ? talos_rt_v1_covergroup_set_type_integer_option(
                     context, *type, *item, static_cast<uint32_t>(*option),
                     static_cast<int64_t>(*value))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SET_TYPE_STRING_OPTION: {
    auto type = scalar(0), item = scalar(1), option = scalar(2);
    talos_rt_string_v1 value = 0;
    return site.inputCount == 4 && site.outputCount == 0 && type && item &&
                   option && *option == TALOS_RT_COVERGROUP_OPTION_COMMENT &&
                   readString(inputRegister(3), value)
               ? talos_rt_v1_covergroup_set_type_string_option(
                     context, *type, *item, static_cast<uint32_t>(*option),
                     value)
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SAMPLE_ENABLED: {
    auto handle = scalar(0);
    uint32_t enabled = 0;
    if (!handle)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_covergroup_sample_enabled(context, *handle, &enabled);
    return status == TALOS_RT_OK ? sentinel(0, enabled) : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_FORMAL_READ: {
    auto handle = scalar(0), formal = scalar(1);
    if (!handle || !formal || site.inputCount != 2 || site.outputCount != 1)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    bool container = output.kind == TALOS_RT_DBREG_MANAGED &&
                     output.width == 64 && output.size == 8;
    bool event = output.kind == TALOS_RT_DBREG_HANDLE &&
                 (output.flags & TALOS_RT_DBREG_EVENT) && output.width == 256 &&
                 output.size == 32;
    if (event) {
      uint64_t word = UINT64_MAX;
      talos_rt_status status = talos_rt_v1_covergroup_formal_read(
          context, *handle, *formal, TALOS_RT_FUNCTIONAL_VALUE_EVENT, 64, 8,
          nullptr, nullptr, 0, &word, nullptr);
      if (status != TALOS_RT_OK)
        return status;
      return decodeCanonicalEventHandle(word, frame.data + output.offset)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
    bool reference = output.kind == TALOS_RT_DBREG_ARGUMENT_REF;
    if (reference && (output.width != 192 || output.size != 24))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t kind = container && (output.flags & TALOS_RT_DBREG_MAILBOX)
                        ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
                    : output.flags & TALOS_RT_DBREG_SEMAPHORE
                        ? TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE
                    : output.flags & TALOS_RT_DBREG_VIRTUAL_INTERFACE
                        ? TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE
                    : output.flags & TALOS_RT_DBREG_PROCESS
                        ? TALOS_RT_FUNCTIONAL_VALUE_PROCESS
                    : output.flags & TALOS_RT_DBREG_COVERGROUP
                        ? TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP
                    : output.flags & TALOS_RT_DBREG_CHANDLE
                        ? TALOS_RT_FUNCTIONAL_VALUE_CHANDLE
                    : container && (output.flags & TALOS_RT_DBREG_CLASS_HANDLE)
                        ? TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE
                    : container ? TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER
                    : reference ? TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF
                    : output.kind == TALOS_RT_DBREG_REAL64
                        ? TALOS_RT_FUNCTIONAL_VALUE_REAL
                    : output.kind == TALOS_RT_DBREG_REAL32
                        ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
                    : output.kind == TALOS_RT_DBREG_STRING
                        ? TALOS_RT_FUNCTIONAL_VALUE_STRING
                    : output.kind == TALOS_RT_DBREG_LOGIC
                        ? TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                        : TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL;
    if (output.kind != TALOS_RT_DBREG_BITS &&
        output.kind != TALOS_RT_DBREG_LOGIC &&
        output.kind != TALOS_RT_DBREG_REAL64 &&
        output.kind != TALOS_RT_DBREG_REAL32 &&
        output.kind != TALOS_RT_DBREG_STRING && !reference && !container)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t size = output.kind == TALOS_RT_DBREG_REAL64
                        ? sizeof(double)
                        : (uint64_t{output.width} + 7) / 8;
    void *value = frame.data + output.offset;
    void *unknown = output.kind == TALOS_RT_DBREG_LOGIC
                        ? frame.data + output.offset + output.size / 2
                        : nullptr;
    std::memset(value, 0,
                static_cast<size_t>(output.kind == TALOS_RT_DBREG_LOGIC
                                        ? output.size / 2
                                        : output.size));
    if (unknown)
      std::memset(unknown, 0, static_cast<size_t>(output.size / 2));
    return talos_rt_v1_covergroup_formal_read(
        context, *handle, *formal, kind,
        output.kind == TALOS_RT_DBREG_REAL64 ? 64 : output.width, size, nullptr,
        nullptr, 0, value, unknown);
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_SAMPLE: {
    auto handle = scalar(0), count = scalar(1);
    if (!handle || !count || *count > UINT32_MAX ||
        site.inputCount != 2 + 2 * *count)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_functional_value_v1> expressions;
    TALOS_RT_TRY {
      expressions.resize(static_cast<size_t>(*count));
      for (uint32_t index = 0; index != *count; ++index) {
        auto id = scalar(2 + index);
        if (!id || !functionalValue(
                       inputRegister(2 + static_cast<uint32_t>(*count) + index),
                       *id, expressions[index]))
          return TALOS_RT_INVALID_BYTECODE;
      }
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    TALOS_RT_CATCH(const std::length_error &) {
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    return talos_rt_v1_covergroup_sample(context, *handle, expressions.data(),
                                         expressions.size());
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_INSTANCE_QUERY: {
    auto handle = scalar(0), item = scalar(1);
    if (!handle || !item || site.inputCount != 2)
      return TALOS_RT_INVALID_BYTECODE;
    double percentage = 0.0;
    int32_t covered = 0;
    int32_t total = 0;
    talos_rt_status status = talos_rt_v1_covergroup_instance_query(
        context, *handle, *item, &percentage, &covered, &total);
    if (status != TALOS_RT_OK)
      return status;
    status = writeReal(0, percentage);
    if (status != TALOS_RT_OK)
      return status;
    status = sentinel(1, static_cast<uint32_t>(covered));
    return status == TALOS_RT_OK ? sentinel(2, static_cast<uint32_t>(total))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_TYPE_QUERY: {
    auto type = scalar(0), item = scalar(1);
    if (!type || !item || site.inputCount != 2)
      return TALOS_RT_INVALID_BYTECODE;
    double percentage = 0.0;
    int32_t covered = 0;
    int32_t total = 0;
    talos_rt_status status = talos_rt_v1_covergroup_type_query(
        context, *type, *item, &percentage, &covered, &total);
    if (status != TALOS_RT_OK)
      return status;
    status = writeReal(0, percentage);
    if (status != TALOS_RT_OK)
      return status;
    status = sentinel(1, static_cast<uint32_t>(covered));
    return status == TALOS_RT_OK ? sentinel(2, static_cast<uint32_t>(total))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_CONTROL_DEFINITION: {
    auto control = scalar(0);
    auto coverageType = scalar(1);
    auto scopeDefinition = scalar(2);
    talos_rt_string_v1 definition = 0;
    if (!control || !coverageType || !scopeDefinition ||
        !readString(inputRegister(3), definition))
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status = talos_rt_v1_coverage_control_definition(
        context, static_cast<int32_t>(*control),
        static_cast<int32_t>(*coverageType),
        static_cast<int32_t>(*scopeDefinition), definition, &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_CONTROL_INSTANCE: {
    auto control = scalar(0);
    auto coverageType = scalar(1);
    auto scopeDefinition = scalar(2);
    auto coverageScope = scalar(3);
    if (!control || !coverageType || !scopeDefinition || !coverageScope)
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status = talos_rt_v1_coverage_control_instance(
        context, static_cast<int32_t>(*control),
        static_cast<int32_t>(*coverageType),
        static_cast<int32_t>(*scopeDefinition), *coverageScope, &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_QUERY_DEFINITION: {
    auto coverageType = scalar(0);
    auto scopeDefinition = scalar(1);
    talos_rt_string_v1 definition = 0;
    auto maximum = scalar(3);
    if (!coverageType || !scopeDefinition ||
        !readString(inputRegister(2), definition) || !maximum || *maximum > 1)
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status = talos_rt_v1_coverage_query_definition(
        context, static_cast<int32_t>(*coverageType),
        static_cast<int32_t>(*scopeDefinition), definition,
        static_cast<uint32_t>(*maximum), &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_QUERY_INSTANCE: {
    auto coverageType = scalar(0);
    auto scopeDefinition = scalar(1);
    auto coverageScope = scalar(2);
    auto maximum = scalar(3);
    if (!coverageType || !scopeDefinition || !coverageScope || !maximum ||
        *maximum > 1)
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status = talos_rt_v1_coverage_query_instance(
        context, static_cast<int32_t>(*coverageType),
        static_cast<int32_t>(*scopeDefinition), *coverageScope,
        static_cast<uint32_t>(*maximum), &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_COVERAGE_DATABASE_SAVE:
  case TALOS_RT_INTRINSIC_V1_COVERAGE_DATABASE_MERGE: {
    auto coverageType = scalar(0);
    talos_rt_string_v1 name = 0;
    if (!coverageType || !readString(inputRegister(1), name))
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status =
        signature.id == TALOS_RT_INTRINSIC_V1_COVERAGE_DATABASE_SAVE
            ? talos_rt_v1_coverage_database_save(
                  context, static_cast<int32_t>(*coverageType), name, &result)
            : talos_rt_v1_coverage_database_merge(
                  context, static_cast<int32_t>(*coverageType), name, &result);
    return status == TALOS_RT_OK ? sentinel(0, static_cast<uint32_t>(result))
                                 : status;
  }
  case TALOS_RT_INTRINSIC_V1_FUNCTIONAL_COVERAGE_GET: {
    double percentage = 0.0;
    talos_rt_status status =
        talos_rt_v1_functional_coverage_get(context, &percentage);
    return status == TALOS_RT_OK ? writeReal(0, percentage) : status;
  }
  case TALOS_RT_INTRINSIC_V1_FUNCTIONAL_COVERAGE_SET_DB_NAME:
  case TALOS_RT_INTRINSIC_V1_FUNCTIONAL_COVERAGE_LOAD_DB: {
    talos_rt_string_v1 name = 0;
    if (!readString(inputRegister(0), name))
      return TALOS_RT_INVALID_BYTECODE;
    return signature.id == TALOS_RT_INTRINSIC_V1_FUNCTIONAL_COVERAGE_SET_DB_NAME
               ? talos_rt_v1_functional_coverage_set_db_name(context, name)
               : talos_rt_v1_functional_coverage_load_db(context, name);
  }
  case TALOS_RT_INTRINSIC_V1_STRING_LITERAL: {
    auto literal = bytes(0);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!literal || !lane)
      return literal ? TALOS_RT_INVALID_LIFECYCLE : TALOS_RT_INVALID_BYTECODE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_string_create(
        lane, reinterpret_cast<const char *>(literal->data), literal->size,
        &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_SCAN_SOURCE:
  case TALOS_RT_INTRINSIC_V1_STRING_FROM_PACKED: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status;
    if (input.kind == TALOS_RT_DBREG_MANAGED) {
      status = talos_rt_v1_string_scan_source_container(
          lane, readManaged(inputRegister(0)), &result);
    } else {
      uint64_t planeSize = ((uint64_t{input.width} + 63) / 64) * 8;
      const void *unknown = input.kind == TALOS_RT_DBREG_LOGIC
                                ? frame.data + input.offset + planeSize
                                : nullptr;
      auto makeString = signature.id == TALOS_RT_INTRINSIC_V1_STRING_SCAN_SOURCE
                            ? talos_rt_v1_string_scan_source_packed
                            : talos_rt_v1_string_from_packed;
      status = makeString(lane, frame.data + input.offset, unknown, input.width,
                          &result);
    }
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_TO_PACKED: {
    talos_rt_string_v1 input = 0;
    if (!readString(inputRegister(0), input))
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    uint64_t planeSize = ((uint64_t{output.width} + 63) / 64) * 8;
    void *unknown = output.kind == TALOS_RT_DBREG_LOGIC
                        ? frame.data + output.offset + planeSize
                        : nullptr;
    talos_rt_status status = talos_rt_v1_string_to_packed(
        input, frame.data + output.offset, unknown, output.width);
    if (status != TALOS_RT_OK || signature.flags == 0)
      return status;
    return sentinel(1, talos_rt_v1_string_length(input) == output.width / 8);
  }
  case TALOS_RT_INTRINSIC_V1_STRING_CONCAT: {
    std::vector<talos_rt_string_span_v1> spans(site.inputCount);
    for (uint32_t index = 0; index != site.inputCount; ++index)
      if (!readString(inputRegister(index), spans[index].string))
        return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_string_concat_many(
        lane, spans.data(), spans.size(), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_REPEAT: {
    talos_rt_string_v1 input = 0;
    auto count = scalar(1);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), input) || !count)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status =
        talos_rt_v1_string_repeat(lane, input, *count, &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_LENGTH: {
    talos_rt_string_v1 input = 0;
    return readString(inputRegister(0), input)
               ? sentinel(0, talos_rt_v1_string_length(input))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_GETC: {
    talos_rt_string_v1 input = 0;
    auto index = scalar(1);
    return readString(inputRegister(0), input) && index
               ? sentinel(0, talos_rt_v1_string_getc(
                                 input, static_cast<int64_t>(*index)))
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_PUTC: {
    talos_rt_string_v1 input = 0;
    auto index = scalar(1);
    auto character = scalar(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), input) || !index || !character)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status =
        talos_rt_v1_string_putc(lane, input, static_cast<int64_t>(*index),
                                static_cast<uint32_t>(*character), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_SUBSTR: {
    talos_rt_string_v1 input = 0;
    auto left = scalar(1);
    auto right = scalar(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), input) || !left || !right)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status =
        talos_rt_v1_string_substr(lane, input, static_cast<int64_t>(*left),
                                  static_cast<int64_t>(*right), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_COMPARE: {
    talos_rt_string_v1 left = 0;
    talos_rt_string_v1 right = 0;
    auto insensitive = scalar(2);
    if (!readString(inputRegister(0), left) ||
        !readString(inputRegister(1), right) || !insensitive ||
        *insensitive > 1)
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = *insensitive
                         ? talos_rt_v1_string_compare_insensitive(left, right)
                         : talos_rt_v1_string_compare(left, right);
    return sentinel(0, static_cast<uint32_t>(result));
  }
  case TALOS_RT_INTRINSIC_V1_STRING_CASE_CONVERT: {
    talos_rt_string_v1 input = 0;
    auto upper = scalar(1);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), input) || !upper || *upper > 1)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_string_case_convert(
        lane, input, static_cast<uint32_t>(*upper), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_SCAN_FIELD: {
    talos_rt_string_v1 input = 0;
    auto cursor = scalar(1), specifier = scalar(3), width = scalar(4);
    auto prefix = bytes(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), input) || !cursor || !specifier ||
        !width || !prefix || *cursor > UINT32_MAX || *specifier > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 field = 0;
    uint32_t nextCursor = 0;
    uint32_t ok = 0;
    talos_rt_status status = talos_rt_v1_string_scan_field(
        lane, input, static_cast<uint32_t>(*cursor),
        reinterpret_cast<const char *>(prefix->data), prefix->size,
        static_cast<uint32_t>(*specifier), *width, &field, &nextCursor, &ok);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), field))
      return TALOS_RT_INVALID_BYTECODE;
    status = sentinel(1, nextCursor);
    return status == TALOS_RT_OK ? sentinel(2, ok) : status;
  }
  case TALOS_RT_INTRINSIC_V1_FILE_SCAN_FIELD: {
    auto descriptor = scalar(0), enabled = scalar(1), specifier = scalar(3),
         width = scalar(4);
    auto prefix = bytes(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!descriptor || !enabled || !specifier || !width || !prefix ||
        *descriptor > UINT32_MAX || *enabled > 1 || *specifier > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 field = 0;
    uint32_t ok = 0;
    uint32_t eof = 0;
    talos_rt_status status = talos_rt_v1_file_scan_field(
        context, lane, static_cast<uint32_t>(*descriptor),
        static_cast<uint32_t>(*enabled),
        reinterpret_cast<const char *>(prefix->data), prefix->size,
        static_cast<uint32_t>(*specifier), *width, &field, &ok, &eof);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), field))
      return TALOS_RT_INVALID_BYTECODE;
    status = sentinel(1, ok);
    return status == TALOS_RT_OK ? sentinel(2, eof) : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_SCAN_RAW: {
    talos_rt_string_v1 input = 0;
    auto cursor = scalar(1), rawSize = scalar(3), bitWidth = scalar(4),
         fourState = scalar(5), maxWidth = scalar(6);
    auto prefix = bytes(2);
    if (!readString(inputRegister(0), input) || !cursor || !rawSize ||
        !bitWidth || !fourState || !maxWidth || !prefix ||
        *cursor > UINT32_MAX || *fourState > 1)
      return TALOS_RT_INVALID_BYTECODE;
    bool assigned = site.outputCount == 3;
    void *value = nullptr;
    void *unknown = nullptr;
    uint64_t planeSize = 0;
    if (assigned) {
      Layout output = layoutAt(image, frame.function, outputRegister(0));
      if (output.kind != TALOS_RT_DBREG_LOGIC || output.width == 0 ||
          output.width != *bitWidth || output.size % 2 != 0)
        return TALOS_RT_INVALID_BYTECODE;
      planeSize = output.size / 2;
      value = frame.data + output.offset;
      unknown = frame.data + output.offset + planeSize;
    } else if (*bitWidth != 0 || *fourState != 0 || *maxWidth != *rawSize) {
      return TALOS_RT_INVALID_BYTECODE;
    }
    uint32_t nextCursor = 0;
    uint32_t ok = 0;
    talos_rt_status status = talos_rt_v1_string_scan_raw(
        input, static_cast<uint32_t>(*cursor),
        reinterpret_cast<const char *>(prefix->data), prefix->size, *rawSize,
        *bitWidth, static_cast<uint32_t>(*fourState), *maxWidth, value,
        planeSize, unknown, planeSize, &nextCursor, &ok);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t cursorOutput = assigned ? 1 : 0;
    status = sentinel(cursorOutput, nextCursor);
    return status == TALOS_RT_OK ? sentinel(cursorOutput + 1, ok) : status;
  }
  case TALOS_RT_INTRINSIC_V1_FILE_SCAN_RAW: {
    auto descriptor = scalar(0), enabled = scalar(1), rawSize = scalar(3),
         bitWidth = scalar(4), fourState = scalar(5), maxWidth = scalar(6);
    auto prefix = bytes(2);
    if (!descriptor || !enabled || !rawSize || !bitWidth || !fourState ||
        !maxWidth || !prefix || *descriptor > UINT32_MAX || *enabled > 1 ||
        *fourState > 1)
      return TALOS_RT_INVALID_BYTECODE;
    bool assigned = site.outputCount == 3;
    void *value = nullptr;
    void *unknown = nullptr;
    uint64_t planeSize = 0;
    if (assigned) {
      Layout output = layoutAt(image, frame.function, outputRegister(0));
      if (output.kind != TALOS_RT_DBREG_LOGIC || output.width == 0 ||
          output.width != *bitWidth || output.size % 2 != 0)
        return TALOS_RT_INVALID_BYTECODE;
      planeSize = output.size / 2;
      value = frame.data + output.offset;
      unknown = frame.data + output.offset + planeSize;
    } else if (*bitWidth != 0 || *fourState != 0 || *maxWidth != *rawSize) {
      return TALOS_RT_INVALID_BYTECODE;
    }
    uint32_t ok = 0;
    uint32_t eof = 0;
    talos_rt_status status = talos_rt_v1_file_scan_raw(
        context, static_cast<uint32_t>(*descriptor),
        static_cast<uint32_t>(*enabled),
        reinterpret_cast<const char *>(prefix->data), prefix->size, *rawSize,
        *bitWidth, static_cast<uint32_t>(*fourState), *maxWidth, value,
        planeSize, unknown, planeSize, &ok, &eof);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t okOutput = assigned ? 1 : 0;
    status = sentinel(okOutput, ok);
    return status == TALOS_RT_OK ? sentinel(okOutput + 1, eof) : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_PARSE_INTEGER: {
    talos_rt_string_v1 input = 0;
    auto radix = scalar(1);
    if (!readString(inputRegister(0), input) || !radix)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t result = 0;
    talos_rt_status status = talos_rt_v1_string_parse_integer(
        input, static_cast<uint32_t>(*radix), &result);
    return status == TALOS_RT_OK ? sentinel(0, result) : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_PARSE_LOGIC: {
    talos_rt_string_v1 input = 0;
    auto radix = scalar(1);
    if (!readString(inputRegister(0), input) || !radix)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (output.kind != TALOS_RT_DBREG_LOGIC || output.width != 64)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t planeSize = ((uint64_t{output.width} + 63) / 64) * 8;
    return talos_rt_v1_string_parse_logic(
        input, static_cast<uint32_t>(*radix),
        reinterpret_cast<uint64_t *>(frame.data + output.offset),
        reinterpret_cast<uint64_t *>(frame.data + output.offset + planeSize));
  }
  case TALOS_RT_INTRINSIC_V1_STRING_PARSE_REAL:
  case TALOS_RT_INTRINSIC_V1_STRING_PARSE_REAL_CONSTANT: {
    talos_rt_string_v1 input = 0;
    if (!readString(inputRegister(0), input))
      return TALOS_RT_INVALID_BYTECODE;
    double result = 0.0;
    talos_rt_status status =
        signature.id == TALOS_RT_INTRINSIC_V1_STRING_PARSE_REAL
            ? talos_rt_v1_string_parse_real(input, &result)
            : talos_rt_v1_string_parse_real_constant(input, &result);
    return status == TALOS_RT_OK ? writeReal(0, result) : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_FORMAT_INTEGER: {
    auto value = scalar(0);
    auto radix = scalar(1);
    auto signedMode = scalar(2);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!value || !radix || !signedMode)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_string_format_integer(
        lane, *value, static_cast<uint32_t>(*radix),
        static_cast<uint32_t>(*signedMode), &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_STRING_FORMAT_REAL: {
    auto value = realInput(0);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!value)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 result = 0;
    talos_rt_status status =
        talos_rt_v1_string_format_real(lane, *value, &result);
    return status == TALOS_RT_OK && !writeString(outputRegister(0), result)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CLASS_ALLOC: {
    auto id = scalar(0);
    const talos_rt_class_descriptor_v1 *descriptor =
        id ? talos_rt_managed_class_lookup(context, *id) : nullptr;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!descriptor || !lane)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_object_v1 *object = nullptr;
    talos_rt_status status =
        talos_rt_v1_object_allocate(lane, descriptor, &object);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), object)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CLASS_COPY: {
    auto id = scalar(1);
    const talos_rt_class_descriptor_v1 *descriptor =
        id ? talos_rt_managed_class_lookup(context, *id) : nullptr;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!descriptor || !lane)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_object_v1 *object = nullptr;
    talos_rt_status status = talos_rt_v1_object_shallow_copy(
        lane, descriptor, readManaged(inputRegister(0)), &object);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), object)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CLASS_IS_INSTANCE: {
    auto id = scalar(1);
    const talos_rt_class_descriptor_v1 *descriptor =
        id ? talos_rt_managed_class_lookup(context, *id) : nullptr;
    if (!descriptor)
      return TALOS_RT_INVALID_DESIGN;
    return sentinel(0, talos_rt_v1_object_is_instance(
                           readManaged(inputRegister(0)), descriptor));
  }
  case TALOS_RT_INTRINSIC_V1_CLASS_ID:
    return sentinel(0, talos_rt_v1_object_id(readManaged(inputRegister(0))));
  case TALOS_RT_INTRINSIC_V1_CLASS_CAST: {
    auto id = scalar(1);
    const talos_rt_class_descriptor_v1 *descriptor =
        id ? talos_rt_managed_class_lookup(context, *id) : nullptr;
    if (!descriptor)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_object_v1 *object = nullptr;
    talos_rt_status status = talos_rt_v1_object_cast(
        readManaged(inputRegister(0)), descriptor, &object);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), object)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CLASS_FIELD_REF: {
    auto offset = scalar(1);
    if (!offset)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    talos_rt_object_v1 *object = readManaged(inputRegister(0));
    talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(object);
    std::memcpy(frame.data + output.offset, &word, sizeof(word));
    std::memcpy(frame.data + output.offset + 8, &*offset, sizeof(*offset));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_REFERENCE_PATH_INDEX: {
    auto index = scalar(1);
    if (!index)
      return TALOS_RT_INVALID_BYTECODE;
    bool watching = site.inputCount == 3;
    if (!watching && site.inputCount != 2)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t ownerPayload = 0;
    uint32_t ownerManaged = 0;
    talos_rt_object_v1 *watchOwner = nullptr;
    if (watching && !readArgumentRef(inputRegister(2), watchOwner, ownerPayload,
                                     ownerManaged))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *path = nullptr;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    talos_rt_status status = talos_rt_v1_reference_path_index_create(
        lane, readManaged(inputRegister(0)), static_cast<int64_t>(*index),
        watchOwner, ownerPayload, ownerManaged, watching ? stateValue : nullptr,
        watching ? stateUnknown : nullptr, watching ? image.stateBitCount : 0,
        &path);
    if (status != TALOS_RT_OK)
      return status;
    return writeManaged(outputRegister(0), path) ? TALOS_RT_OK
                                                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_OPTION_REFERENCE:
  case TALOS_RT_INTRINSIC_V1_COVERGROUP_TYPE_OPTION_REFERENCE: {
    bool typeOption =
        signature.id == TALOS_RT_INTRINSIC_V1_COVERGROUP_TYPE_OPTION_REFERENCE;
    uint32_t first = typeOption ? 1 : 0;
    std::array<std::optional<uint64_t>, 6> inputs;
    for (uint32_t index = 0; index != inputs.size(); ++index)
      inputs[index] = scalar(first + index);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }) ||
        *inputs[2] > UINT32_MAX || *inputs[5] > 1)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_object_v1 *watchOwner = nullptr;
    uint64_t ownerPayload = 0;
    uint32_t ownerManaged = 0;
    if (typeOption && !readArgumentRef(inputRegister(0), watchOwner,
                                       ownerPayload, ownerManaged))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto [stateValue, stateUnknown] =
        typeOption ? referenceStatePlanes(context, image.stateBitCount)
                   : std::pair<uint8_t *, uint8_t *>{};
    talos_rt_object_v1 *path = nullptr;
    talos_rt_status status =
        talos_rt_v1_reference_path_covergroup_option_create(
            lane, typeOption ? 0 : *inputs[0], typeOption ? *inputs[0] : 0,
            *inputs[1], static_cast<uint32_t>(*inputs[2]), *inputs[3],
            static_cast<int64_t>(*inputs[4]), static_cast<uint32_t>(*inputs[5]),
            watchOwner, ownerPayload, ownerManaged, stateValue, stateUnknown,
            typeOption ? image.stateBitCount : 0, &path);
    if (status != TALOS_RT_OK)
      return status;
    return writeManaged(outputRegister(0), path) ? TALOS_RT_OK
                                                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_REFERENCE_PATH_STRING_CHARACTER: {
    auto index = scalar(1);
    talos_rt_object_v1 *watchOwner = nullptr;
    uint64_t ownerPayload = 0;
    uint32_t ownerManaged = 0;
    if (!index || !readArgumentRef(inputRegister(2), watchOwner, ownerPayload,
                                   ownerManaged))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_object_v1 *path = nullptr;
    talos_rt_string_v1 string = 0;
    if (!readString(inputRegister(0), string))
      return TALOS_RT_INVALID_BYTECODE;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    talos_rt_status status = talos_rt_v1_reference_path_string_character_create(
        lane, string, static_cast<int64_t>(*index), watchOwner, ownerPayload,
        ownerManaged, stateValue, stateUnknown, image.stateBitCount, &path);
    if (status != TALOS_RT_OK)
      return status;
    return writeManaged(outputRegister(0), path) ? TALOS_RT_OK
                                                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_REFERENCE_PATH_AGGREGATE_ELEMENT: {
    std::array<std::optional<uint64_t>, 13> inputs;
    inputs[0] = scalar(1);
    for (uint32_t index = 2; index != 14; ++index)
      inputs[index - 1] = scalar(index);
    if (std::any_of(inputs.begin(), inputs.end(),
                    [](const auto &value) { return !value; }))
      return TALOS_RT_INVALID_BYTECODE;
    std::optional<ByteSpan> trace =
        readByteSpan(image, frame, inputRegister(14));
    if (!trace || trace->size % sizeof(talos_rt_element_trace_slot_v1) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_element_trace_slot_v1> traceSlots(
        trace->size / sizeof(talos_rt_element_trace_slot_v1));
    if (!traceSlots.empty())
      std::memcpy(traceSlots.data(), trace->data, trace->size);
    talos_rt_object_v1 *watchOwner = nullptr;
    uint64_t ownerPayload = 0;
    uint32_t ownerManaged = 0;
    if (!readArgumentRef(inputRegister(0), watchOwner, ownerPayload,
                         ownerManaged))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    talos_rt_object_v1 *path = nullptr;
    talos_rt_status status =
        talos_rt_v1_reference_path_aggregate_element_create(
            lane, watchOwner, ownerPayload, ownerManaged, stateValue,
            stateUnknown, image.stateBitCount, static_cast<int64_t>(*inputs[0]),
            static_cast<int64_t>(*inputs[1]), static_cast<int64_t>(*inputs[2]),
            *inputs[3], *inputs[4], *inputs[5],
            static_cast<uint32_t>(*inputs[6]), *inputs[7],
            static_cast<uint32_t>(*inputs[8]),
            static_cast<uint32_t>(*inputs[9]), *inputs[10], *inputs[11],
            *inputs[12], traceSlots.data(), traceSlots.size(), &path);
    if (status != TALOS_RT_OK)
      return status;
    return writeManaged(outputRegister(0), path) ? TALOS_RT_OK
                                                 : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FROM_PATH: {
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (output.kind != TALOS_RT_DBREG_ARGUMENT_REF || output.size != 24)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_object_v1 *path = readManaged(inputRegister(0));
    std::memset(frame.data + output.offset, 0, output.size);
    talos_rt_managed_word_v1 pathWord = talos_rt_managed_word_from_object(path);
    std::memcpy(frame.data + output.offset, &pathWord, sizeof(pathWord));
    uint64_t managed = 2;
    std::memcpy(frame.data + output.offset + 16, &managed, sizeof(managed));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FROM_REF: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    uint64_t stable = UINT64_MAX;
    if (!encodeCanonicalHandle(frame.data + input.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    std::memset(frame.data + output.offset, 0, output.size);
    std::memcpy(frame.data + output.offset + 8, &stable, sizeof(stable));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FROM_MANAGED: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    std::memset(frame.data + output.offset, 0, output.size);
    std::memcpy(frame.data + output.offset, frame.data + input.offset, 16);
    uint64_t managed = 1;
    std::memcpy(frame.data + output.offset + 16, &managed, sizeof(managed));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_LOAD: {
    talos_rt_object_v1 *owner = nullptr;
    uint64_t payload = 0;
    uint32_t managed = 0;
    auto planeSize = scalar(1);
    auto bitWidth = scalar(2);
    auto flags = scalar(3);
    if (!readArgumentRef(inputRegister(0), owner, payload, managed) ||
        !planeSize || !bitWidth || !flags || *planeSize == 0 ||
        *bitWidth == 0 || (*flags & ~uint64_t{7}) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    bool fourState = (*flags & 1) != 0;
    uint32_t valueKind = static_cast<uint32_t>(*flags >> 1);
    bool event = output.kind == TALOS_RT_DBREG_HANDLE &&
                 (output.flags & TALOS_RT_DBREG_EVENT);
    uint64_t canonicalWidth = event ? 64 : output.width;
    uint64_t scratchPlaneSize = output.kind == TALOS_RT_DBREG_REAL32
                                    ? sizeof(float)
                                    : ((canonicalWidth + 63) / 64) * 8;
    if (*bitWidth != canonicalWidth || *planeSize > scratchPlaneSize ||
        (event ? output.width != 256 || output.size != 32
               : output.size != scratchPlaneSize * (fourState ? 2 : 1)) ||
        fourState != (output.kind == TALOS_RT_DBREG_LOGIC) ||
        (valueKind == TALOS_RT_ARGUMENT_VALUE_CLASS) !=
            (output.kind == TALOS_RT_DBREG_MANAGED) ||
        (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) !=
            (output.kind == TALOS_RT_DBREG_STRING) ||
        valueKind > TALOS_RT_ARGUMENT_VALUE_STRING)
      return TALOS_RT_INVALID_BYTECODE;
    // The current value of the variable the reference designates (13.5.2).
    uint8_t dummy = 0;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    if (!stateValue)
      stateValue = &dummy;
    if (!stateUnknown)
      stateUnknown = &dummy;
    uint64_t word = UINT64_MAX;
    talos_rt_status status = talos_rt_v1_argument_ref_load(
        context, stateValue, stateUnknown, image.stateBitCount, owner, payload,
        managed, *bitWidth, *planeSize, fourState, valueKind,
        event ? static_cast<void *>(&word) : frame.data + output.offset,
        fourState ? frame.data + output.offset + scratchPlaneSize : nullptr);
    if (status != TALOS_RT_OK || !event)
      return status;
    return decodeCanonicalEventHandle(word, frame.data + output.offset)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_HANDLE;
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_STORE: {
    talos_rt_object_v1 *owner = nullptr;
    uint64_t payload = 0;
    uint32_t managed = 0;
    auto planeSize = scalar(2);
    auto bitWidth = scalar(3);
    auto flags = scalar(4);
    if (!readArgumentRef(inputRegister(0), owner, payload, managed) ||
        !planeSize || !bitWidth || !flags || *planeSize == 0 ||
        *bitWidth == 0 || (*flags & ~uint64_t{7}) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    bool fourState = (*flags & 1) != 0;
    uint32_t valueKind = static_cast<uint32_t>(*flags >> 1);
    bool event = input.kind == TALOS_RT_DBREG_HANDLE &&
                 (input.flags & TALOS_RT_DBREG_EVENT);
    uint64_t canonicalWidth = event ? 64 : input.width;
    uint64_t scratchPlaneSize = input.kind == TALOS_RT_DBREG_REAL32
                                    ? sizeof(float)
                                    : ((canonicalWidth + 63) / 64) * 8;
    if (*bitWidth != canonicalWidth || *planeSize > scratchPlaneSize ||
        (event ? input.width != 256 || input.size != 32
               : input.size != scratchPlaneSize * (fourState ? 2 : 1)) ||
        fourState != (input.kind == TALOS_RT_DBREG_LOGIC) ||
        (valueKind == TALOS_RT_ARGUMENT_VALUE_CLASS) !=
            (input.kind == TALOS_RT_DBREG_MANAGED) ||
        (valueKind == TALOS_RT_ARGUMENT_VALUE_STRING) !=
            (input.kind == TALOS_RT_DBREG_STRING) ||
        valueKind > TALOS_RT_ARGUMENT_VALUE_STRING)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t word = UINT64_MAX;
    if (event &&
        (read32(frame.data + input.offset) != TALOS_RT_DESCRIPTOR_EVENT ||
         !encodeCanonicalHandle(frame.data + input.offset, word)))
      return TALOS_RT_INVALID_HANDLE;
    // The store changes the variable from its current value, which its
    // transition reports (9.4.2, 13.5.2).
    uint8_t dummy = 0;
    auto [stateValue, stateUnknown] =
        referenceStatePlanes(context, image.stateBitCount);
    if (!stateValue)
      stateValue = &dummy;
    if (!stateUnknown)
      stateUnknown = &dummy;
    if (site.inputCount == 6) {
      Layout mask = layoutAt(image, frame.function, inputRegister(5));
      if (event || valueKind != TALOS_RT_ARGUMENT_VALUE_BITS ||
          mask.kind != input.kind || mask.size != input.size)
        return TALOS_RT_INVALID_BYTECODE;
      return talos_rt_v1_argument_ref_store_masked(
          context, stateValue, stateUnknown, image.stateBitCount, owner,
          payload, managed, *bitWidth, *planeSize, fourState, valueKind,
          frame.data + input.offset,
          fourState ? frame.data + input.offset + scratchPlaneSize : nullptr,
          frame.data + mask.offset);
    }
    return talos_rt_v1_argument_ref_store(
        context, stateValue, stateUnknown, image.stateBitCount, owner, payload,
        managed, *bitWidth, *planeSize, fourState, valueKind,
        event ? static_cast<const void *>(&word) : frame.data + input.offset,
        fourState ? frame.data + input.offset + scratchPlaneSize : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_ROOT_EXTRACT: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    std::optional<uint64_t> bitOffset = scalar(1);
    if (!bitOffset || (*bitOffset & 63) != 0 || *bitOffset > input.width ||
        64 > input.width - *bitOffset)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + input.offset + *bitOffset / 8,
                sizeof(word));
    talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
    return writeManaged(outputRegister(0), object) ? TALOS_RT_OK
                                                   : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_CANDIDATE_ROOT: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    std::optional<uint64_t> bitOffset = scalar(1);
    std::optional<uint64_t> kindMask = scalar(2);
    if (!bitOffset || !kindMask || (*bitOffset & 63) != 0 ||
        *bitOffset > input.width || 64 > input.width - *bitOffset ||
        *kindMask == 0 ||
        (*kindMask & ~uint64_t{TALOS_RT_MANAGED_ROOT_KIND_ALL}) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, frame.data + input.offset + *bitOffset / 8,
                sizeof(word));
    word = talos_rt_v1_gc_candidate_root(context, word,
                                         static_cast<uint32_t>(*kindMask));
    talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
    return writeManaged(outputRegister(0), object) ? TALOS_RT_OK
                                                   : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_OBSERVER_MANAGED_READ: {
    std::optional<uint64_t> token = scalar(0);
    if (!token)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_v1_observer_managed_read(context, *token);
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_WATCH: {
    std::optional<uint64_t> encodedKind = scalar(1);
    if (!encodedKind)
      return TALOS_RT_INVALID_BYTECODE;
    auto kind = static_cast<talos_rt_managed_watch_kind>(*encodedKind);
    talos_rt_object_v1 *object = nullptr;
    uint64_t selector = 0;
    switch (kind) {
    case TALOS_RT_MANAGED_WATCH_FIELD:
      if (!readManagedRef(inputRegister(0), object, selector))
        return TALOS_RT_INVALID_BYTECODE;
      break;
    case TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE: {
      Layout input = layoutAt(image, frame.function, inputRegister(0));
      if (input.kind != TALOS_RT_DBREG_MANAGED || input.size != 8)
        return TALOS_RT_INVALID_BYTECODE;
      object = readManaged(inputRegister(0));
      break;
    }
    case TALOS_RT_MANAGED_WATCH_EVENT: {
      Layout event = layoutAt(image, frame.function, inputRegister(0));
      uint32_t descriptor = 0;
      int64_t start = -1;
      const uint8_t *address = frame.data + event.offset;
      std::memcpy(&descriptor, address, 4);
      std::memcpy(&start, address + 16, 8);
      if (descriptor != TALOS_RT_DESCRIPTOR_EVENT || start < -1)
        return TALOS_RT_INVALID_HANDLE;
      // The canonical null event carries an all-ones start.
      uint64_t token =
          start == -1
              ? 0
              : talos_rt_v1_event_watch(context, static_cast<uint64_t>(start));
      return writeScalar(image, frame, outputRegister(0), token)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_BYTECODE;
    }
    case TALOS_RT_MANAGED_WATCH_ELEMENT: {
      auto key = scalar(2), low = scalar(3), width = scalar(4);
      auto fourState = scalar(5);
      uint64_t signal = UINT64_MAX;
      Layout variable = layoutAt(image, frame.function, inputRegister(0));
      if (site.inputCount != 6 || !key || !low || !width || !fourState ||
          variable.kind != TALOS_RT_DBREG_HANDLE ||
          !encodeCanonicalHandle(frame.data + variable.offset, signal))
        return TALOS_RT_INVALID_BYTECODE;
      return writeScalar(image, frame, outputRegister(0),
                         talos_rt_v1_element_watch(
                             context, signal, static_cast<int64_t>(*key), *low,
                             *width, static_cast<uint32_t>(*fourState)))
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_BYTECODE;
    }
    case TALOS_RT_MANAGED_WATCH_COVERAGE:
      return writeScalar(image, frame, outputRegister(0),
                         talos_rt_v1_coverage_watch(context))
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_BYTECODE;
    case TALOS_RT_MANAGED_WATCH_PROCESS_STATE: {
      std::optional<uint64_t> logicalProcess = scalar(0);
      if (!logicalProcess)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t token = talos_rt_v1_process_watch(context, *logicalProcess);
      return writeScalar(image, frame, outputRegister(0), token)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_BYTECODE;
    }
    default:
      return TALOS_RT_INVALID_BYTECODE;
    }
    uint64_t token = talos_rt_v1_managed_watch(object, kind, selector);
    return writeScalar(image, frame, outputRegister(0), token)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_LOAD: {
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(1);
    if (!readManagedRef(inputRegister(0), object, offset) || !planeSize ||
        *planeSize == 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (output.kind == TALOS_RT_DBREG_MANAGED) {
      if (*planeSize != sizeof(talos_rt_managed_word_v1))
        return TALOS_RT_INVALID_BYTECODE;
      talos_rt_managed_word_v1 value = 0;
      talos_rt_status status =
          talos_rt_v1_object_read(object, offset, &value, sizeof(value));
      if (status != TALOS_RT_OK)
        return status;
      talos_rt_object_v1 *decoded = talos_rt_object_from_managed_word(value);
      return value != talos_rt_managed_word_from_object(decoded) ||
                     !writeManaged(outputRegister(0), decoded)
                 ? TALOS_RT_INVALID_HANDLE
                 : TALOS_RT_OK;
    }
    if (output.kind == TALOS_RT_DBREG_HANDLE) {
      if (*planeSize != sizeof(uint64_t) || output.size < 32)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t stableID = UINT64_MAX;
      talos_rt_status status =
          talos_rt_v1_object_read(object, offset, &stableID, sizeof(stableID));
      if (status != TALOS_RT_OK)
        return status;
      uint32_t kind = TALOS_RT_DESCRIPTOR_EVENT;
      int64_t start = static_cast<int64_t>(stableID);
      int64_t begin = start == kInvalidHandleStart ? 0 : start;
      int64_t end = start == kInvalidHandleStart
                        ? 0
                        : (start == INT64_MAX ? start : start + 1);
      std::memset(frame.data + output.offset, 0, output.size);
      std::memcpy(frame.data + output.offset, &kind, sizeof(kind));
      std::memcpy(frame.data + output.offset + 8, &begin, sizeof(begin));
      std::memcpy(frame.data + output.offset + 16, &start, sizeof(start));
      std::memcpy(frame.data + output.offset + 24, &end, sizeof(end));
      return TALOS_RT_OK;
    }
    uint64_t scratchPlaneSize = managedScratchPlaneSize(output);
    bool fourState = output.kind == TALOS_RT_DBREG_LOGIC;
    if (*planeSize > scratchPlaneSize ||
        output.size != scratchPlaneSize * (fourState ? 2 : 1))
      return TALOS_RT_INVALID_BYTECODE;
    std::memset(frame.data + output.offset, 0,
                static_cast<size_t>(output.size));
    if (fourState)
      return talos_rt_v1_object_read_planes(
          object, offset, frame.data + output.offset,
          frame.data + output.offset + scratchPlaneSize, *planeSize);
    return talos_rt_v1_object_read(object, offset, frame.data + output.offset,
                                   *planeSize);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_OVERRIDE: {
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(2);
    auto flags = scalar(3);
    auto owner = scalar(4);
    if (!readManagedRef(inputRegister(0), object, offset) || !planeSize ||
        !flags || !owner || *planeSize == 0 || (*flags & ~uint64_t{15}) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    bool fourState = (*flags & 8) != 0;
    if (fourState != (input.kind == TALOS_RT_DBREG_LOGIC))
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t scratchPlaneSize = managedScratchPlaneSize(input);
    if (fourState &&
        (*planeSize > scratchPlaneSize || input.size != scratchPlaneSize * 2))
      return TALOS_RT_INVALID_BYTECODE;
    if (!fourState && *planeSize > input.size)
      return TALOS_RT_INVALID_BYTECODE;
    const uint8_t *value = frame.data + input.offset;
    const uint8_t *unknown = fourState ? value + scratchPlaneSize : nullptr;
    return talos_rt_v1_object_override(
        object, offset, *planeSize, fourState ? 1 : 0,
        (*flags & 1) != 0 ? 1 : 0, (*flags & 2) != 0 ? 1 : 0, *owner,
        (*flags & 4) != 0 ? 1 : 0, value, unknown);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_RELEASE_OVERRIDE: {
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(1);
    auto flags = scalar(2);
    if (!readManagedRef(inputRegister(0), object, offset) || !planeSize ||
        !flags || *planeSize == 0 || (*flags & ~uint64_t{9}) != 0)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_object_release_override(object, offset, *planeSize,
                                               (*flags & 8) != 0 ? 1 : 0,
                                               (*flags & 1) != 0 ? 1 : 0);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_REAL_AGGREGATE_NBA:
    return invokeManagedRealStoreOrNBA(image, frame, context, site, siteIndex,
                                       /*blocking=*/false,
                                       /*realAggregate=*/true);
  case TALOS_RT_INTRINSIC_V1_MANAGED_STORE: {
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    if (site.inputCount > 3 || input.kind == TALOS_RT_DBREG_REAL32 ||
        input.kind == TALOS_RT_DBREG_REAL64) [[unlikely]]
      return invokeManagedRealStoreOrNBA(image, frame, context, site, siteIndex,
                                         /*blocking=*/true,
                                         /*realAggregate=*/site.inputCount > 3);
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(2);
    if (!readManagedRef(inputRegister(0), object, offset) || !planeSize ||
        *planeSize == 0)
      return TALOS_RT_INVALID_BYTECODE;
    if (input.kind == TALOS_RT_DBREG_MANAGED) {
      if (*planeSize != sizeof(talos_rt_managed_word_v1))
        return TALOS_RT_INVALID_BYTECODE;
      talos_rt_managed_word_v1 value =
          talos_rt_managed_word_from_object(readManaged(inputRegister(1)));
      return talos_rt_v1_object_write(object, offset, &value, sizeof(value));
    }
    if (input.kind == TALOS_RT_DBREG_HANDLE) {
      if (*planeSize != sizeof(uint64_t) || input.size < 32)
        return TALOS_RT_INVALID_BYTECODE;
      uint32_t kind = 0;
      uint64_t stableID = UINT64_MAX;
      std::memcpy(&kind, frame.data + input.offset, sizeof(kind));
      std::memcpy(&stableID, frame.data + input.offset + 16, sizeof(stableID));
      if (kind != TALOS_RT_DESCRIPTOR_EVENT)
        return TALOS_RT_INVALID_HANDLE;
      return talos_rt_v1_object_write(object, offset, &stableID,
                                      sizeof(stableID));
    }
    uint64_t scratchPlaneSize = managedScratchPlaneSize(input);
    bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
    if (*planeSize > scratchPlaneSize ||
        input.size != scratchPlaneSize * (fourState ? 2 : 1))
      return TALOS_RT_INVALID_BYTECODE;
    if (fourState)
      return talos_rt_v1_object_write_planes(
          object, offset, frame.data + input.offset,
          frame.data + input.offset + scratchPlaneSize, *planeSize);
    return talos_rt_v1_object_write(object, offset, frame.data + input.offset,
                                    *planeSize);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_NBA: {
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    if (input.kind == TALOS_RT_DBREG_REAL32 ||
        input.kind == TALOS_RT_DBREG_REAL64) [[unlikely]]
      return invokeManagedRealStoreOrNBA(image, frame, context, site, siteIndex,
                                         /*blocking=*/false,
                                         /*realAggregate=*/false);
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(2);
    Layout destination = layoutAt(image, frame.function, inputRegister(0));
    bool path = destination.kind == TALOS_RT_DBREG_MANAGED;
    if (path)
      object = readManaged(inputRegister(0));
    else if (!readManagedRef(inputRegister(0), object, offset))
      return TALOS_RT_INVALID_BYTECODE;
    if (!planeSize || *planeSize == 0)
      return TALOS_RT_INVALID_BYTECODE;
    if (path)
      offset = UINT64_MAX;
    uint64_t delay = 0;
    if (site.inputCount == 4) {
      auto encodedDelay = scalar(3);
      if (!encodedDelay)
        return TALOS_RT_INVALID_BYTECODE;
      delay = *encodedDelay;
    }
    const void *value = frame.data + input.offset;
    const void *unknown = nullptr;
    uint64_t eventWord = UINT64_MAX;
    if (input.kind == TALOS_RT_DBREG_MANAGED) {
      if (*planeSize != sizeof(talos_rt_managed_word_v1))
        return TALOS_RT_INVALID_BYTECODE;
    } else if (input.kind == TALOS_RT_DBREG_HANDLE) {
      if (*planeSize != sizeof(eventWord))
        return TALOS_RT_INVALID_BYTECODE;
      if (!readEventWord(frame.data, input, eventWord))
        return TALOS_RT_INVALID_HANDLE;
      value = &eventWord;
    } else {
      uint64_t scratchPlaneSize = managedScratchPlaneSize(input);
      bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
      if (*planeSize > scratchPlaneSize ||
          input.size != scratchPlaneSize * (fourState ? 2 : 1))
        return TALOS_RT_INVALID_BYTECODE;
      if (fourState)
        unknown = frame.data + input.offset + scratchPlaneSize;
    }
    return talos_rt_v1_scheduler_managed_nba(context, object, offset, value,
                                             unknown, *planeSize, delay);
  }
  case TALOS_RT_INTRINSIC_V1_MANAGED_NBA_MASKED: {
    talos_rt_object_v1 *object = nullptr;
    uint64_t offset = 0;
    auto planeSize = scalar(2);
    auto delay = scalar(4);
    // A reference-path destination names its element without a field offset.
    if (layoutAt(image, frame.function, inputRegister(0)).kind ==
        TALOS_RT_DBREG_MANAGED) {
      object = readManaged(inputRegister(0));
      offset = UINT64_MAX;
    } else if (!readManagedRef(inputRegister(0), object, offset)) {
      return TALOS_RT_INVALID_BYTECODE;
    }
    if (!planeSize || *planeSize == 0 || !delay)
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(1));
    Layout mask = layoutAt(image, frame.function, inputRegister(3));
    uint64_t scratchPlaneSize = managedScratchPlaneSize(input);
    bool fourState = input.kind == TALOS_RT_DBREG_LOGIC;
    if (*planeSize > scratchPlaneSize ||
        input.size != scratchPlaneSize * (fourState ? 2 : 1) ||
        mask.width != input.width)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_scheduler_managed_nba_masked(
        context, object, offset, frame.data + input.offset,
        fourState ? frame.data + input.offset + scratchPlaneSize : nullptr,
        frame.data + mask.offset, *planeSize, *delay);
  }
  case TALOS_RT_INTRINSIC_V1_WEAK_CREATE: {
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    std::optional<uint64_t> classID = scalar(1);
    if (!classID)
      return TALOS_RT_INVALID_BYTECODE;
    const talos_rt_class_descriptor_v1 *descriptor =
        talos_rt_managed_class_lookup(context, *classID);
    if (!descriptor)
      return TALOS_RT_INVALID_DESIGN;
    talos_rt_object_v1 *weak = nullptr;
    talos_rt_status status = talos_rt_v1_weak_create(
        lane, descriptor, readManaged(inputRegister(0)), &weak);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), weak)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_WEAK_GET: {
    talos_rt_object_v1 *referent = nullptr;
    talos_rt_status status =
        talos_rt_v1_weak_get(readManaged(inputRegister(0)), &referent);
    return status == TALOS_RT_OK && !writeManaged(outputRegister(0), referent)
               ? TALOS_RT_INVALID_BYTECODE
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_WEAK_CLEAR:
    return talos_rt_v1_weak_clear(readManaged(inputRegister(0)));
  case TALOS_RT_INTRINSIC_V1_GC_SAFEPOINT: {
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    return lane ? talos_rt_v1_gc_safepoint(lane) : TALOS_RT_INVALID_LIFECYCLE;
  }
  case TALOS_RT_INTRINSIC_V1_SPAWN:
  case TALOS_RT_INTRINSIC_V1_SPAWN_INHERIT_HOME: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t function =
        signature.flags & TALOS_RT_INTRINSIC_SPAWN_FUNCTION_MASK;
    Function callee = functionAt(image, function);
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
    ScheduledDesignTask task;
    // IEEE 1800-2023 9.6.1, 9.6.3, 9.7, 35.5.1.5: a process forked in an
    // exported task is a child of the thread the task runs on.
    task.parent =
        (signature.flags & TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS) == 0
            ? talos_rt_dpi_thread_of(context,
                                     context->activeLogicalProcessToken)
            : 0;
    if (task.parent != 0)
      context->logicalProcessParentsWithChildren.insert(task.parent);
    // A detached waiter is no thread of its spawner's program, as in
    // talos_rt_v1_scheduler_add (IEEE 1800-2023 24.3, 24.7).
    task.programOwner =
        (signature.flags & TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS) == 0
            ? context->activeProgramOwner
            : 0;
    // A program procedure spawned outside its program is one of its initial
    // procedures (24.3).
    bool programRoot = false;
    if (!task.programOwner &&
        (signature.flags & TALOS_RT_INTRINSIC_SPAWN_PROGRAM) != 0) {
      auto owner = scalar(callee.argumentCount);
      if (!owner || !*owner)
        return TALOS_RT_INVALID_BYTECODE;
      task.programOwner = *owner;
      programRoot = true;
    }
    task.initializationRandomScope =
        talos_rt_random_initialization_scope_unlocked(context);
    talos_rt_random_split_unlocked(context, task.random);
    task.function = function;
    if (countsSlotRuns(context))
      if (talos_rt_status status = talos_rt_note_spawn_unlocked(
              context, nullptr, function, task.slotRuns);
          status != TALOS_RT_OK)
        return status;
    task.startupProcess =
        (signature.flags & TALOS_RT_INTRINSIC_SPAWN_STARTUP) != 0;
    task.prioritySignal =
        (signature.flags & TALOS_RT_INTRINSIC_SPAWN_PRIORITY_SIGNAL) != 0;
    task.urgent = task.startupProcess;
    task.scheduleRank = static_cast<uint32_t>(callee.initialScheduleRank);
    task.scratchOffset = scratchOffset;
    task.scratchSize = callee.scratchSize;
    task.frame = context->designTaskFrames.acquire(
        static_cast<size_t>(scratchOffset + callee.scratchSize));
    uint32_t copied = 0;
    std::unordered_map<uint32_t, uint64_t> retainedAutomaticStates;
    const auto [firstCapture, endCapture] =
        processCaptures(image, function, callee);
    for (uint64_t index = firstCapture; index != endCapture; ++index) {
      CaptureRecord capture = captureAt(image, index);
      ++copied;
      if (capture.valueOffset == UINT64_MAX)
        continue;
      uint32_t sourceRegister = inputRegister(capture.argument);
      Layout source = layoutAt(image, frame.function, sourceRegister);
      if (source.kind == TALOS_RT_DBREG_HANDLE) {
        uint64_t stable = UINT64_MAX;
        if (!encodeCanonicalHandle(frame.data + source.offset, stable))
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(task.frame.data() + capture.valueOffset, &stable, 8);
        uint32_t automaticID = 0;
        int64_t automaticOffset = 0;
        if (decodeAutomaticHandle(stable, automaticID, automaticOffset) &&
            ++retainedAutomaticStates[automaticID] == 0)
          return TALOS_RT_OUT_OF_RESOURCES;
        continue;
      }
      std::memcpy(task.frame.data() + capture.valueOffset,
                  frame.data + source.offset, capture.planeSize);
      if (capture.unknownOffset != UINT64_MAX) {
        // Four-state registers use whole-limb planes, while the canonical
        // activation frame may use a smaller target-ABI plane.
        uint64_t sourcePlane = source.kind == TALOS_RT_DBREG_LOGIC
                                   ? limbCount(source.width) * sizeof(uint64_t)
                                   : capture.planeSize;
        std::memcpy(task.frame.data() + capture.unknownOffset,
                    frame.data + source.offset + sourcePlane,
                    capture.planeSize);
      }
    }
    if (copied != callee.argumentCount)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t id = 0;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (context->nextDesignTaskID == 0 ||
          context->nextDesignTaskID > uint64_t{INT64_MAX} ||
          context->nextProcessInsertionSequence == 0 ||
          context->nextProcessInsertionSequence == UINT64_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      for (const auto &[automaticID, count] : retainedAutomaticStates) {
        auto found = context->nativeAutomaticStates.find(automaticID);
        if (found == context->nativeAutomaticStates.end())
          return TALOS_RT_INVALID_HANDLE;
        if (count > UINT64_MAX - found->second.referenceCount)
          return TALOS_RT_OUT_OF_RESOURCES;
      }
      id = context->nextDesignTaskID++;
      // Process creation is the structural boundary that may make a rejected
      // slow-dominant scheduler shape profitable.
      talos_rt_invalidate_design_ready_cohort(context);
      task.id = id;
      task.phase = (callee.flags & TALOS_RT_DESIGN_FUNCTION_FINAL) != 0 ? 1 : 0;
      // Detached final tasks are the assertion coordinators.
      task.finalProcedure =
          task.phase == 1 &&
          (signature.flags & TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS) == 0;
      task.homeRegion = functionHomeRegion(callee);
      if (signature.id == TALOS_RT_INTRINSIC_V1_SPAWN_INHERIT_HOME) {
        if (!talos_rt_is_process_home_region(context->activeHomeRegion))
          return TALOS_RT_INVALID_LIFECYCLE;
        task.homeRegion = context->activeHomeRegion;
      }
      task.queuedRegion = task.homeRegion;
      if (task.phase == 0 && context->activeDesignTaskID != 0)
        task.phase = context->activeDesignTaskPhase;
      if (task.phase == 0 && context->activeNativeProcess)
        for (const ScheduledProcess &process : context->scheduledProcesses)
          if (process.instance == context->activeNativeProcess) {
            task.phase = process.phase;
            break;
          }
      if ((signature.flags & TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS) == 0)
        task.controls = context->activeControls;
      task.forked = talos_rt_forks_unlocked(context);
      task.insertionSequence = context->nextProcessInsertionSequence++;
      task.observedEpoch = context->schedulerEpoch;
      for (const auto &[automaticID, count] : retainedAutomaticStates)
        context->nativeAutomaticStates.find(automaticID)
            ->second.referenceCount += count;
      TALOS_RT_TRY {
        context->scheduledDesignTasks.push_back(std::move(task));
        noteDesignTaskQueuedUnlocked(context);
        uint64_t scheduledID = context->scheduledDesignTasks.back().id;
        TALOS_RT_TRY {
          context->scheduledDesignTaskIndices[scheduledID] =
              context->scheduledDesignTasks.size() - 1;
          context->designPollCandidates.insert(scheduledID);
          // A final procedure goes last and holds nothing back.
          if ((signature.flags & TALOS_RT_INTRINSIC_SPAWN_DETACHED_CONTROLS) ==
                  0 &&
              !context->scheduledDesignTasks.back().finalProcedure)
            talos_rt_register_unstarted_actor(
                context, context->scheduledDesignTasks.back().phase,
                scheduledID);
          if (context->scheduledDesignTasks.back().programOwner)
            talos_rt_program_register_unlocked(
                context, scheduledID,
                context->scheduledDesignTasks.back().programOwner, programRoot);
        }
        TALOS_RT_CATCH_ALL {
          if (context->scheduledDesignTasks.back().programOwner)
            talos_rt_program_complete_unlocked(
                context, scheduledID,
                context->scheduledDesignTasks.back().programOwner);
          context->scheduledDesignTaskIndices.erase(scheduledID);
          context->designPollCandidates.erase(scheduledID);
          talos_rt_unregister_unstarted_actor(
              context, context->scheduledDesignTasks.back().phase, scheduledID);
          context->scheduledDesignTasks.pop_back();
          TALOS_RT_RETHROW;
        }
        talos_rt_retain_controls_unlocked(
            context, context->scheduledDesignTasks.back().controls);
      }
      TALOS_RT_CATCH_ALL {
        for (const auto &[automaticID, count] : retainedAutomaticStates)
          context->nativeAutomaticStates.find(automaticID)
              ->second.referenceCount -= count;
        TALOS_RT_RETHROW;
      }
    }
    if ((signature.flags & TALOS_RT_INTRINSIC_SPAWN_PRIME) != 0) {
      talos_rt_status status = talos_rt_prime_design_task(context, id);
      if (status != TALOS_RT_OK)
        return status;
    }
    if (context->saif)
      talos_rt_saif_clone_task_unlocked(
          context, context->scheduledDesignTasks
                       [context->scheduledDesignTaskIndices.find(id)->second]);
    uint32_t destinationRegister = outputRegister(0);
    Layout destination = layoutAt(image, frame.function, destinationRegister);
    uint8_t *address = frame.data + destination.offset;
    std::memset(address, 0, destination.size);
    if (destination.kind == TALOS_RT_DBREG_BITS && destination.width == 64 &&
        destination.size == sizeof(id)) {
      std::memcpy(address, &id, sizeof(id));
      return TALOS_RT_OK;
    }
    if (destination.kind != TALOS_RT_DBREG_HANDLE || destination.size < 32)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t kind = TALOS_RT_DESCRIPTOR_PROCESS;
    int64_t begin = static_cast<int64_t>(id);
    int64_t end = id == uint64_t{INT64_MAX} ? begin : begin + 1;
    std::memcpy(address, &kind, 4);
    std::memcpy(address + 8, &begin, 8);
    std::memcpy(address + 16, &begin, 8);
    std::memcpy(address + 24, &end, 8);
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_CONTINUOUS_UPDATE:
    return scheduleContinuousUpdate(image, frame, context, site);
  case TALOS_RT_INTRINSIC_V1_INERTIAL_DRIVER: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto rise = scalar(2);
    auto fall = scalar(3);
    auto turnoff = scalar(4);
    auto codeUnit = scalar(5);
    auto component = scalar(6);
    auto flags = scalar(7);
    if (!rise || !fall || !turnoff || !codeUnit || !component || !flags ||
        *component > UINT32_MAX || *flags > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    Logic value = readLogic(frame.data,
                            layoutAt(image, frame.function, inputRegister(0)));
    Layout destination = layoutAt(image, frame.function, inputRegister(1));
    return scheduleInertialDrive(
        context, value, frame.data + destination.offset,
        {*rise, *fall, *turnoff}, *codeUnit, static_cast<uint32_t>(*component),
        static_cast<uint32_t>(*flags));
  }
  case TALOS_RT_INTRINSIC_V1_INERTIAL_PATH_DRIVER: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto rise = scalar(6);
    auto fall = scalar(7);
    auto turnoff = scalar(8);
    auto codeUnit = scalar(9);
    auto component = scalar(10);
    auto group = scalar(11);
    auto groupCount = scalar(12);
    auto flags = scalar(13);
    if (!rise || !fall || !turnoff || !codeUnit || !component || !group ||
        !groupCount || !flags || *component > UINT32_MAX ||
        *group > UINT32_MAX || *groupCount > UINT32_MAX || *flags > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
    Logic value = readLogic(frame.data, valueLayout);
    Layout destination = layoutAt(image, frame.function, inputRegister(1));
    uint32_t kind = 0;
    uint64_t objectBase = 0;
    int64_t begin = 0, start = kInvalidHandleStart, end = 0;
    const uint8_t *address = frame.data + destination.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&objectBase, address + 8, 8);
    std::memcpy(&start, address + 16, 8);
    std::memcpy(&end, address + 24, 8);
    uint32_t staticID = 0;
    if (kind != TALOS_RT_DESCRIPTOR_DRIVER ||
        !decodeStaticHandle(objectBase, staticID, begin) || begin > end ||
        start == kInvalidHandleStart || start < begin || start > end ||
        end - start < static_cast<int64_t>(value.width))
      return TALOS_RT_INVALID_HANDLE;
    uint64_t stable = encodeStaticHandle(staticID, start);
    if (stable == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    size_t bytes = static_cast<size_t>((value.width + 7) / 8);
    auto pack = [&](const Logic &logic) {
      std::vector<uint8_t> packed(bytes, 0);
      for (uint64_t bitIndex = 0; bitIndex != value.width; ++bitIndex)
        if (bit(logic.value, bitIndex))
          packed[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
      return packed;
    };
    std::vector<uint8_t> packedValue = pack(value);
    std::vector<uint8_t> packedUnknown(bytes, 0);
    if (value.fourState)
      for (uint64_t bitIndex = 0; bitIndex != value.width; ++bitIndex)
        if (bit(value.unknown, bitIndex))
          packedUnknown[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
    std::array<std::vector<uint8_t>, 4> masks;
    for (unsigned index = 0; index != masks.size(); ++index)
      masks[index] =
          pack(readLogic(frame.data, layoutAt(image, frame.function,
                                              inputRegister(index + 2))));
    if (site.inputCount == 14)
      return talos_rt_v1_scheduler_inertial_path_driver(
          context, queuedValuePlane(), queuedUnknownPlane(),
          context->execution->state_bit_count, stable, value.width, *codeUnit,
          static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
          static_cast<uint32_t>(*groupCount), static_cast<uint32_t>(*flags),
          *rise, *fall, *turnoff, packedValue.data(), packedUnknown.data(),
          masks[0].data(), masks[1].data(), masks[2].data(), masks[3].data());
    auto pulseReject = scalar(14);
    auto pulseError = scalar(15);
    if (!pulseReject || !pulseError)
      return TALOS_RT_INVALID_BYTECODE;
    Logic pulseTransitions = readLogic(
        frame.data, layoutAt(image, frame.function, inputRegister(16)));
    bool exactTransitions =
        (*flags & TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS) != 0;
    if (!exactTransitions || pulseTransitions.width != value.width * 12)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint8_t> packedPulseTransitions;
    if (exactTransitions) {
      packedPulseTransitions.assign(
          static_cast<size_t>((pulseTransitions.width + 7) / 8), 0);
      for (uint64_t bitIndex = 0; bitIndex != pulseTransitions.width;
           ++bitIndex)
        if (bit(pulseTransitions.value, bitIndex))
          packedPulseTransitions[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
    }
    return talos_rt_v1_scheduler_inertial_path_driver_pulse(
        context, queuedValuePlane(), queuedUnknownPlane(),
        context->execution->state_bit_count, stable, value.width, *codeUnit,
        static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
        static_cast<uint32_t>(*groupCount), static_cast<uint32_t>(*flags),
        *rise, *fall, *turnoff, *pulseReject, *pulseError, packedValue.data(),
        packedUnknown.data(), masks[0].data(), masks[1].data(), masks[2].data(),
        masks[3].data(),
        exactTransitions ? packedPulseTransitions.data() : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_INERTIAL_PATH_STORAGE: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto rise = scalar(7);
    auto fall = scalar(8);
    auto turnoff = scalar(9);
    auto siteID = scalar(10);
    auto component = scalar(11);
    auto group = scalar(12);
    auto groupCount = scalar(13);
    auto nonblocking = scalar(14);
    if (!rise || !fall || !turnoff || !siteID || !component || !group ||
        !groupCount || !nonblocking || *component > UINT32_MAX ||
        *group > UINT32_MAX || *groupCount > UINT32_MAX || *nonblocking > 1)
      return TALOS_RT_INVALID_BYTECODE;
    Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
    Logic value = readLogic(frame.data, valueLayout);
    Layout destination = layoutAt(image, frame.function, inputRegister(1));
    uint32_t kind = 0;
    uint64_t objectBase = 0;
    int64_t begin = 0, start = kInvalidHandleStart, end = 0;
    const uint8_t *address = frame.data + destination.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&objectBase, address + 8, 8);
    std::memcpy(&start, address + 16, 8);
    std::memcpy(&end, address + 24, 8);
    uint32_t staticID = 0;
    if (kind != TALOS_RT_DESCRIPTOR_STORAGE ||
        !decodeStaticHandle(objectBase, staticID, begin) || begin > end ||
        start == kInvalidHandleStart || start < begin || start > end ||
        end - start < static_cast<int64_t>(value.width))
      return TALOS_RT_INVALID_HANDLE;
    uint64_t stable = encodeStaticHandle(staticID, start);
    if (stable == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    size_t bytes = static_cast<size_t>((value.width + 7) / 8);
    auto pack = [&](const Logic &logic) {
      std::vector<uint8_t> packed(bytes, 0);
      for (uint64_t bitIndex = 0; bitIndex != value.width; ++bitIndex)
        if (bit(logic.value, bitIndex))
          packed[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
      return packed;
    };
    std::vector<uint8_t> packedValue = pack(value);
    std::vector<uint8_t> packedUnknown(bytes, 0);
    if (value.fourState)
      for (uint64_t bitIndex = 0; bitIndex != value.width; ++bitIndex)
        if (bit(value.unknown, bitIndex))
          packedUnknown[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
    std::array<std::vector<uint8_t>, 5> masks;
    for (unsigned index = 0; index != masks.size(); ++index)
      masks[index] =
          pack(readLogic(frame.data, layoutAt(image, frame.function,
                                              inputRegister(index + 2))));
    if (site.inputCount == 15)
      return talos_rt_v1_scheduler_inertial_path_storage(
          context, queuedValuePlane(), queuedUnknownPlane(),
          context->execution->state_bit_count, stable, value.width, *siteID,
          static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
          static_cast<uint32_t>(*groupCount),
          static_cast<uint32_t>(*nonblocking), *rise, *fall, *turnoff,
          packedValue.data(), packedUnknown.data(), masks[0].data(),
          masks[1].data(), masks[2].data(), masks[3].data(), masks[4].data());
    auto pulseFlags = scalar(15);
    auto pulseReject = scalar(16);
    auto pulseError = scalar(17);
    if (!pulseFlags || !pulseReject || !pulseError || *pulseFlags > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    Logic pulseTransitions = readLogic(
        frame.data, layoutAt(image, frame.function, inputRegister(18)));
    bool exactTransitions =
        (*pulseFlags & TALOS_RT_INERTIAL_PATH_EXACT_TRANSITIONS) != 0;
    if (!exactTransitions || pulseTransitions.width != value.width * 12)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<uint8_t> packedPulseTransitions;
    if (exactTransitions) {
      packedPulseTransitions.assign(
          static_cast<size_t>((pulseTransitions.width + 7) / 8), 0);
      for (uint64_t bitIndex = 0; bitIndex != pulseTransitions.width;
           ++bitIndex)
        if (bit(pulseTransitions.value, bitIndex))
          packedPulseTransitions[static_cast<size_t>(bitIndex / 8)] |=
              static_cast<uint8_t>(1u << (bitIndex % 8));
    }
    return talos_rt_v1_scheduler_inertial_path_storage_pulse(
        context, queuedValuePlane(), queuedUnknownPlane(),
        context->execution->state_bit_count, stable, value.width, *siteID,
        static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
        static_cast<uint32_t>(*groupCount), static_cast<uint32_t>(*nonblocking),
        static_cast<uint32_t>(*pulseFlags), *rise, *fall, *turnoff,
        *pulseReject, *pulseError, packedValue.data(), packedUnknown.data(),
        masks[0].data(), masks[1].data(), masks[2].data(), masks[3].data(),
        masks[4].data(),
        exactTransitions ? packedPulseTransitions.data() : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_PROCEDURAL_PATH_REGISTER: {
    if (!context || !context->execution || site.inputCount < 50 ||
        site.outputCount != 0)
      return TALOS_RT_INVALID_BYTECODE;
    auto decodeStaticHandleReg = [&](uint32_t inputIdx, uint64_t &outHandle) {
      Layout reg = layoutAt(image, frame.function, inputRegister(inputIdx));
      if (reg.kind != TALOS_RT_DBREG_HANDLE)
        return false;
      uint32_t kind = 0;
      uint64_t objectBase = 0;
      int64_t begin = 0, start = kInvalidHandleStart, end = 0;
      const uint8_t *address = frame.data + reg.offset;
      std::memcpy(&kind, address, 4);
      std::memcpy(&objectBase, address + 8, 8);
      std::memcpy(&start, address + 16, 8);
      std::memcpy(&end, address + 24, 8);
      uint32_t staticID = 0;
      if ((kind != TALOS_RT_DESCRIPTOR_STORAGE &&
           kind != TALOS_RT_DESCRIPTOR_NET) ||
          !decodeStaticHandle(objectBase, staticID, begin) ||
          start == kInvalidHandleStart || start < begin || start > end)
        return false;
      outHandle = encodeStaticHandle(staticID, start);
      return outHandle != UINT64_MAX;
    };
    uint64_t destHandle = UINT64_MAX;
    if (!decodeStaticHandleReg(0, destHandle))
      return TALOS_RT_INVALID_HANDLE;
    auto destWidth = scalar(1), siteID = scalar(2), outputLow = scalar(3),
         outputWidth = scalar(4), flags = scalar(5), conditionGroup = scalar(6),
         conditionObserverID = scalar(7), conditionCaptureCount = scalar(8),
         inputCountValue = scalar(9);
    if (!destWidth || !siteID || !outputLow || !outputWidth || !flags ||
        !conditionGroup || !conditionObserverID || !conditionCaptureCount ||
        !inputCountValue || *flags > UINT32_MAX ||
        *conditionCaptureCount > UINT32_MAX || *inputCountValue == 0 ||
        *inputCountValue > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t inputCount = static_cast<uint32_t>(*inputCountValue);
    uint32_t captureCount = static_cast<uint32_t>(*conditionCaptureCount);
    uint64_t expectedInputs =
        uint64_t{46} + uint64_t{inputCount} * 4 + captureCount;
    unsigned sdfCount =
        *flags & TALOS_RT_PROCEDURAL_PATH_SDF_TRANSITIONS ? 12 : 3;
    bool hasSDFCells = site.inputCount == expectedInputs + sdfCount;
    if (site.inputCount != expectedInputs && !hasSDFCells)
      return TALOS_RT_INVALID_BYTECODE;

    std::array<uint64_t, 12> delays{}, pulseReject{}, pulseError{};
    for (unsigned i = 0; i != 12; ++i) {
      auto d = scalar(10 + i), r = scalar(22 + i), e = scalar(34 + i);
      if (!d || !r || !e)
        return TALOS_RT_INVALID_BYTECODE;
      delays[i] = *d;
      pulseReject[i] = *r;
      pulseError[i] = *e;
    }
    std::vector<uint64_t> inputHandles(inputCount);
    std::vector<uint64_t> inputLows(inputCount);
    std::vector<uint64_t> inputWidths(inputCount);
    std::vector<uint64_t> inputLsbs(inputCount);
    uint32_t cursor = 46;
    for (uint32_t i = 0; i != inputCount; ++i) {
      if (!decodeStaticHandleReg(cursor++, inputHandles[i]))
        return TALOS_RT_INVALID_HANDLE;
      auto lo = scalar(cursor++), w = scalar(cursor++), lsb = scalar(cursor++);
      if (!lo || !w || !lsb)
        return TALOS_RT_INVALID_BYTECODE;
      inputLows[i] = *lo;
      inputWidths[i] = *w;
      inputLsbs[i] = *lsb;
    }
    std::vector<talos_rt_computed_capture_v1> captures;
    if (*conditionObserverID != 0) {
      const talos_rt_observer_descriptor_v1 *condDesc =
          talos::process::findObserverDescriptor(context->execution,
                                                 *conditionObserverID);
      if (!condDesc || condDesc->capture_count != captureCount ||
          condDesc->result_width != 1 || condDesc->flags != 0)
        return TALOS_RT_INVALID_BYTECODE;
      captures.resize(captureCount);
      for (uint32_t i = 0; i != captureCount; ++i)
        if (!readObserverCapture(image, frame, inputRegister(cursor++),
                                 condDesc->capture_abi[i], captures[i]))
          return TALOS_RT_INVALID_BYTECODE;
    } else if (captureCount != 0) {
      return TALOS_RT_INVALID_BYTECODE;
    }
    std::array<uint64_t, 12> sdfCells;
    if (hasSDFCells)
      for (unsigned slot = 0; slot != sdfCount; ++slot)
        if (!decodeStaticHandleReg(cursor++, sdfCells[slot]))
          return TALOS_RT_INVALID_HANDLE;
    return talos_rt_v1_scheduler_procedural_path_register(
        context, destHandle, *destWidth, *siteID, *outputLow, *outputWidth,
        static_cast<uint32_t>(*flags), static_cast<int32_t>(*conditionGroup),
        *conditionObserverID, captures.empty() ? nullptr : captures.data(),
        captureCount, /*nativeCondition=*/0, inputCount, inputHandles.data(),
        inputLows.data(), inputWidths.data(), inputLsbs.data(), delays.data(),
        pulseReject.data(), pulseError.data(),
        hasSDFCells ? sdfCells.data() : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_PROCEDURAL_PATH_STORE: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto siteID = scalar(2);
    auto nonblocking = scalar(3);
    auto nbaDelay = scalar(4);
    if (!siteID || !nonblocking || !nbaDelay || *nonblocking > 1)
      return TALOS_RT_INVALID_BYTECODE;
    Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
    Logic value = readLogic(frame.data, valueLayout);
    Layout destination = layoutAt(image, frame.function, inputRegister(1));
    uint32_t kind = 0;
    uint64_t objectBase = 0;
    int64_t begin = 0, start = kInvalidHandleStart, end = 0;
    const uint8_t *address = frame.data + destination.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&objectBase, address + 8, 8);
    std::memcpy(&start, address + 16, 8);
    std::memcpy(&end, address + 24, 8);
    if (start == kInvalidHandleStart)
      return TALOS_RT_OK;
    bool automatic = (kind & kAutomaticHandleKind) != 0;
    uint32_t descriptorKind = kind & ~kAutomaticHandleKind;
    uint32_t objectID = 0;
    bool boundedStatic =
        !automatic && decodeStaticHandle(objectBase, objectID, begin);
    if (automatic) {
      if (!decodeAutomaticHandle(objectBase, objectID, begin))
        return TALOS_RT_INVALID_HANDLE;
    } else if (!boundedStatic) {
      begin = static_cast<int64_t>(objectBase);
    }
    if (descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE || begin > end)
      return TALOS_RT_INVALID_HANDLE;
    // Clip partial dynamic overhang to [begin, end) (IEEE 1800-2023 11.5.1).
    __int128 selEnd =
        static_cast<__int128>(start) + static_cast<__int128>(value.width);
    if (selEnd <= begin || start >= end)
      return TALOS_RT_OK;
    uint64_t firstBit =
        start < begin ? static_cast<uint64_t>(begin - start) : 0;
    uint64_t lastBit =
        selEnd > end ? static_cast<uint64_t>(end - start) : value.width;
    uint64_t clippedWidth = lastBit - firstBit;
    int64_t selectedStart = start + static_cast<int64_t>(firstBit);
    uint64_t stable =
        automatic       ? encodeAutomaticHandle(objectID, selectedStart)
        : boundedStatic ? encodeStaticHandle(objectID, selectedStart)
                        : static_cast<uint64_t>(selectedStart);
    if (stable == UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    size_t bytes = static_cast<size_t>((clippedWidth + 7) / 8);
    std::vector<uint8_t> packedValue(bytes, 0);
    std::vector<uint8_t> packedUnknown(bytes, 0);
    for (uint64_t bitIndex = 0; bitIndex != clippedWidth; ++bitIndex) {
      if (bit(value.value, firstBit + bitIndex))
        packedValue[static_cast<size_t>(bitIndex / 8)] |=
            static_cast<uint8_t>(1u << (bitIndex % 8));
      if (value.fourState && bit(value.unknown, firstBit + bitIndex))
        packedUnknown[static_cast<size_t>(bitIndex / 8)] |=
            static_cast<uint8_t>(1u << (bitIndex % 8));
    }
    return talos_rt_v1_scheduler_procedural_path_store(
        context, queuedValuePlane(), queuedUnknownPlane(),
        context->execution->state_bit_count, stable, clippedWidth, clippedWidth,
        0, static_cast<uint32_t>(*nonblocking), *nbaDelay, packedValue.data(),
        value.fourState ? packedUnknown.data() : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_INERTIAL_DRIVER_STRENGTH_PAIR: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto rise = scalar(5);
    auto fall = scalar(6);
    auto turnoff = scalar(7);
    auto codeUnit = scalar(8);
    auto component = scalar(9);
    if (!rise || !fall || !turnoff || !codeUnit || !component ||
        *component > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    auto logicInput = [&](uint32_t index) {
      return readLogic(frame.data,
                       layoutAt(image, frame.function, inputRegister(index)));
    };
    auto handleInput = [&](uint32_t index) {
      return frame.data +
             layoutAt(image, frame.function, inputRegister(index)).offset;
    };
    return scheduleInertialStrengthPair(
        context, logicInput(0), handleInput(1), logicInput(2), handleInput(3),
        logicInput(4), {*rise, *fall, *turnoff}, *codeUnit,
        static_cast<uint32_t>(*component));
  }
  case TALOS_RT_INTRINSIC_V1_INERTIAL_PATH_STRENGTH_PAIR: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto rise = scalar(9);
    auto fall = scalar(10);
    auto turnoff = scalar(11);
    auto codeUnit = scalar(12);
    auto component = scalar(13);
    auto group = scalar(14);
    auto groupCount = scalar(15);
    if (!rise || !fall || !turnoff || !codeUnit || !component || !group ||
        !groupCount || *component > UINT32_MAX || *group > UINT32_MAX ||
        *groupCount > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    Logic low = readLogic(frame.data,
                          layoutAt(image, frame.function, inputRegister(0)));
    Logic high = readLogic(frame.data,
                           layoutAt(image, frame.function, inputRegister(2)));
    Logic transition = readLogic(
        frame.data, layoutAt(image, frame.function, inputRegister(4)));
    struct Selection {
      uint64_t stable = UINT64_MAX;
      int64_t first = 0;
      int64_t last = 0;
    };
    auto select = [&](unsigned inputIndex) -> std::optional<Selection> {
      Layout destination =
          layoutAt(image, frame.function, inputRegister(inputIndex));
      uint32_t kind = 0;
      uint64_t objectBase = 0;
      int64_t begin = 0, start = kInvalidHandleStart, end = 0;
      const uint8_t *address = frame.data + destination.offset;
      std::memcpy(&kind, address, 4);
      std::memcpy(&objectBase, address + 8, 8);
      std::memcpy(&start, address + 16, 8);
      std::memcpy(&end, address + 24, 8);
      uint32_t staticID = 0;
      if (kind != TALOS_RT_DESCRIPTOR_DRIVER ||
          !decodeStaticHandle(objectBase, staticID, begin) || begin > end ||
          start == kInvalidHandleStart)
        return std::nullopt;
      int64_t first = start < begin ? begin - start : 0;
      int64_t last = static_cast<int64_t>(low.width);
      if (start > end || end - start < last)
        last = end - start;
      if (first >= last)
        return std::nullopt;
      uint64_t stable = encodeStaticHandle(staticID, start + first);
      if (stable == UINT64_MAX)
        return std::nullopt;
      return Selection{stable, first, last};
    };
    std::optional<Selection> lowSelection = select(1);
    std::optional<Selection> highSelection = select(3);
    if (!lowSelection || !highSelection ||
        lowSelection->first != highSelection->first ||
        lowSelection->last != highSelection->last)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t width =
        static_cast<uint64_t>(lowSelection->last - lowSelection->first);
    uint64_t bytes = (width + 7) / 8;
    struct Planes {
      std::vector<uint8_t> value;
      std::vector<uint8_t> unknown;
    };
    auto extract = [&](const Logic &source) {
      Planes planes{std::vector<uint8_t>(static_cast<size_t>(bytes), 0),
                    std::vector<uint8_t>(static_cast<size_t>(bytes), 0)};
      for (uint64_t bitIndex = 0; bitIndex != width; ++bitIndex) {
        uint64_t sourceBit =
            static_cast<uint64_t>(lowSelection->first) + bitIndex;
        uint8_t mask = static_cast<uint8_t>(1u << (bitIndex % 8));
        if (bit(source.value, sourceBit))
          planes.value[bitIndex / 8] |= mask;
        if (source.fourState && bit(source.unknown, sourceBit))
          planes.unknown[bitIndex / 8] |= mask;
      }
      return planes;
    };
    auto extractMask = [&](unsigned inputIndex) {
      Logic source = readLogic(frame.data, layoutAt(image, frame.function,
                                                    inputRegister(inputIndex)));
      return extract(source).value;
    };
    Planes lowPlanes = extract(low);
    Planes highPlanes = extract(high);
    Planes transitionPlanes = extract(transition);
    std::array<std::vector<uint8_t>, 4> masks;
    for (unsigned index = 0; index != masks.size(); ++index)
      masks[index] = extractMask(index + 5);
    if (site.inputCount == 20) {
      auto pulseFlags = scalar(16);
      auto pulseReject = scalar(17);
      auto pulseError = scalar(18);
      if (!pulseFlags || !pulseReject || !pulseError ||
          *pulseFlags > UINT32_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      Logic sourceTransitions = readLogic(
          frame.data, layoutAt(image, frame.function, inputRegister(19)));
      uint64_t packedWidth = width * 12;
      std::vector<uint8_t> pulseTransitions(
          static_cast<size_t>((packedWidth + 7) / 8), 0);
      // Each 30.5.1 transition class is an independent packed mask. A clipped
      // driver view must select the same bit window from every class rather
      // than one contiguous window from the first class.
      for (uint64_t transitionIndex = 0; transitionIndex != 12;
           ++transitionIndex)
        for (uint64_t bitIndex = 0; bitIndex != width; ++bitIndex) {
          uint64_t sourceBit = transitionIndex * low.width +
                               static_cast<uint64_t>(lowSelection->first) +
                               bitIndex;
          if (bit(sourceTransitions.value, sourceBit))
            pulseTransitions[(transitionIndex * width + bitIndex) / 8] |=
                static_cast<uint8_t>(
                    1u << ((transitionIndex * width + bitIndex) % 8));
        }
      return talos_rt_v1_scheduler_inertial_path_strength_pair_pulse(
          context, queuedValuePlane(), queuedUnknownPlane(),
          context->execution->state_bit_count, lowSelection->stable,
          highSelection->stable, width, *codeUnit,
          static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
          static_cast<uint32_t>(*groupCount),
          static_cast<uint32_t>(*pulseFlags), *rise, *fall, *turnoff,
          *pulseReject, *pulseError, lowPlanes.value.data(),
          lowPlanes.unknown.data(), highPlanes.value.data(),
          highPlanes.unknown.data(), transitionPlanes.value.data(),
          transitionPlanes.unknown.data(), masks[0].data(), masks[1].data(),
          masks[2].data(), masks[3].data(), pulseTransitions.data());
    }
    return talos_rt_v1_scheduler_inertial_path_strength_pair(
        context, queuedValuePlane(), queuedUnknownPlane(),
        context->execution->state_bit_count, lowSelection->stable,
        highSelection->stable, width, *codeUnit,
        static_cast<uint32_t>(*component), static_cast<uint32_t>(*group),
        static_cast<uint32_t>(*groupCount), *rise, *fall, *turnoff,
        lowPlanes.value.data(), lowPlanes.unknown.data(),
        highPlanes.value.data(), highPlanes.unknown.data(),
        transitionPlanes.value.data(), transitionPlanes.unknown.data(),
        masks[0].data(), masks[1].data(), masks[2].data(), masks[3].data());
  }
  case TALOS_RT_INTRINSIC_V1_POWER_CANCEL_NBA: {
    auto width = scalar(1);
    if (!width || !context)
      return TALOS_RT_INVALID_BYTECODE;
    Layout target = layoutAt(image, frame.function, inputRegister(0));
    const uint8_t *address = frame.data + target.offset;
    uint32_t kind = 0, id = 0;
    uint64_t base = 0;
    int64_t begin = 0, start = 0;
    std::memcpy(&kind, address, 4);
    std::memcpy(&base, address + 8, 8);
    std::memcpy(&start, address + 16, 8);
    if (kind != TALOS_RT_DESCRIPTOR_STORAGE)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t stable = decodeStaticHandle(base, id, begin)
                          ? encodeStaticHandle(id, start)
                          : static_cast<uint64_t>(start);
    return talos_rt_v1_power_cancel_nba(context, stable, *width);
  }
  case TALOS_RT_INTRINSIC_V1_POWER_NBA:
  case TALOS_RT_INTRINSIC_V1_POWER_NBA_VIEW: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto storageHandle = [&](unsigned index,
                             uint64_t &result) -> talos_rt_status {
      Layout layout = layoutAt(image, frame.function, inputRegister(index));
      const uint8_t *address = frame.data + layout.offset;
      uint32_t kind = 0, id = 0;
      uint64_t base = 0;
      int64_t start = kInvalidHandleStart, begin = 0;
      std::memcpy(&kind, address, 4);
      std::memcpy(&base, address + 8, 8);
      std::memcpy(&start, address + 16, 8);
      if (kind != TALOS_RT_DESCRIPTOR_STORAGE)
        return TALOS_RT_INVALID_HANDLE;
      if (start == kInvalidHandleStart) {
        result = UINT64_MAX;
        return TALOS_RT_OK;
      }
      result = decodeStaticHandle(base, id, begin)
                   ? encodeStaticHandle(id, start)
                   : static_cast<uint64_t>(start);
      return TALOS_RT_OK;
    };
    bool view = signature.id == TALOS_RT_INTRINSIC_V1_POWER_NBA_VIEW;
    uint64_t backing = 0, visible = 0, domain = 0, strategy = 0;
    std::array<std::pair<unsigned, uint64_t *>, 4> handles;
    size_t handleCount = 0;
    handles[handleCount++] = {1u, &backing};
    if (!view)
      handles[handleCount++] = {2u, &visible};
    handles[handleCount++] = {view ? 6u : 3u, &domain};
    handles[handleCount++] = {view ? 8u : 5u, &strategy};
    for (size_t index = 0; index != handleCount; ++index) {
      auto pair = handles[index];
      auto status = storageHandle(pair.first, *pair.second);
      if (status != TALOS_RT_OK)
        return status;
    }
    auto domainEpoch = scalar(view ? 7 : 4),
         strategyEpoch = scalar(view ? 9 : 6),
         evaluator = scalar(view ? 11 : 7);
    if (!domainEpoch || !strategyEpoch || !evaluator)
      return TALOS_RT_INVALID_BYTECODE;
    Logic value = readLogic(frame.data,
                            layoutAt(image, frame.function, inputRegister(0)));
    std::vector<uint8_t> bits((uint64_t{value.width} + 7) / 8),
        unknown(bits.size());
    for (uint64_t index = 0; index != value.width; ++index) {
      uint8_t mask = static_cast<uint8_t>(1u << (index % 8));
      if (bit(value.value, index))
        bits[index / 8] |= mask;
      if (value.fourState && bit(value.unknown, index))
        unknown[index / 8] |= mask;
    }
    talos_rt_power_nba_guard_v1 guard{*evaluator, domain, *domainEpoch,
                                      strategy, *strategyEpoch};
    unsigned delayIndex = view ? 12 : 8;
    auto delay = site.inputCount == delayIndex + 1 ? scalar(delayIndex)
                                                   : std::optional<uint64_t>{0};
    if (!delay)
      return TALOS_RT_INVALID_BYTECODE;
    if (view) {
      auto start = scalar(2), lower = scalar(3), upper = scalar(4),
           valid = scalar(5), rootWidth = scalar(10);
      if (!start || !lower || !upper || !valid || !rootWidth)
        return TALOS_RT_INVALID_BYTECODE;
      return talos_rt_v1_power_nba_view(
          context, queuedValuePlane(),
          value.fourState ? queuedUnknownPlane() : nullptr,
          context->execution->state_bit_count, backing, *rootWidth,
          static_cast<int64_t>(*start), static_cast<int64_t>(*lower),
          static_cast<int64_t>(*upper), static_cast<uint32_t>(*valid),
          value.width, *delay, bits.data(),
          value.fourState ? unknown.data() : nullptr, &guard);
    }
    return talos_rt_v1_power_nba_after(
        context, queuedValuePlane(),
        value.fourState ? queuedUnknownPlane() : nullptr,
        context->execution->state_bit_count, backing, visible, value.width,
        *delay, bits.data(), value.fourState ? unknown.data() : nullptr,
        &guard);
  }
  case TALOS_RT_INTRINSIC_V1_REAL_AGGREGATE_NBA:
    return invokeRealAggregateNBA(image, frame, context, site, siteIndex);
  case TALOS_RT_INTRINSIC_V1_NBA:
  case TALOS_RT_INTRINSIC_V1_STATIC_NBA:
  case TALOS_RT_INTRINSIC_V1_CLOCKING_NBA: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout destination = layoutAt(image, frame.function, inputRegister(1));
    uint32_t kind = 0;
    int64_t begin = 0, start = kInvalidHandleStart, end = 0;
    const uint8_t *address = frame.data + destination.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&start, address + 16, 8);
    std::memcpy(&end, address + 24, 8);
    bool automatic = (kind & kAutomaticHandleKind) != 0;
    uint32_t descriptorKind = kind & ~kAutomaticHandleKind;
    uint64_t objectBase = 0;
    uint32_t objectID = 0;
    std::memcpy(&objectBase, address + 8, 8);
    bool boundedStatic =
        !automatic && decodeStaticHandle(objectBase, objectID, begin);
    if (automatic) {
      if (!decodeAutomaticHandle(objectBase, objectID, begin))
        return TALOS_RT_INVALID_HANDLE;
    } else if (!boundedStatic) {
      begin = static_cast<int64_t>(objectBase);
    }
    bool driver = descriptorKind == TALOS_RT_DESCRIPTOR_DRIVER;
    if ((descriptorKind != TALOS_RT_DESCRIPTOR_STORAGE && !driver) ||
        begin > end)
      return TALOS_RT_INVALID_HANDLE;
    // An invalid dynamic selection is an ignored assignment, matching direct
    // state stores and the native scheduler ABI.
    if (start == kInvalidHandleStart)
      return TALOS_RT_OK;
    Layout valueLayout = layoutAt(image, frame.function, inputRegister(0));
    bool stringValue = valueLayout.kind == TALOS_RT_DBREG_STRING;
    bool managedValue = valueLayout.kind == TALOS_RT_DBREG_MANAGED;
    talos_rt_string_v1 rootedString = 0;
    if (stringValue && !readString(inputRegister(0), rootedString))
      return TALOS_RT_INVALID_HANDLE;
    talos_rt_object_v1 *rootedManaged =
        managedValue ? readManaged(inputRegister(0)) : nullptr;
    Logic value;
    if (valueLayout.kind == TALOS_RT_DBREG_HANDLE) {
      uint64_t eventWord = UINT64_MAX;
      if (!readEventWord(frame.data, valueLayout, eventWord))
        return TALOS_RT_INVALID_HANDLE;
      value = {64, false, {eventWord}, {0}};
    } else {
      value = readLogic(frame.data, valueLayout);
    }
    uint8_t realWidth = 0;
    if (valueLayout.kind == TALOS_RT_DBREG_REAL32 ||
        valueLayout.kind == TALOS_RT_DBREG_REAL64) [[unlikely]] {
      realWidth = valueLayout.kind == TALOS_RT_DBREG_REAL32 ? 32 : 64;
      if (!realBitsSpecial(value.value[0] & finalMask(realWidth), realWidth))
        realWidth = 0;
    }
    uint64_t delay = 0;
    bool staticSite = signature.id == TALOS_RT_INTRINSIC_V1_STATIC_NBA;
    bool clocking = signature.id == TALOS_RT_INTRINSIC_V1_CLOCKING_NBA;
    uint64_t staticSiteID = UINT64_MAX;
    uint64_t clockingOutput = UINT64_MAX;
    uint32_t delayInputCount = staticSite ? 2
                               : clocking ? site.inputCount - 1
                                          : site.inputCount;
    if (delayInputCount == 3) {
      auto encodedDelay = scalar(2);
      if (!encodedDelay)
        return TALOS_RT_INVALID_BYTECODE;
      delay = *encodedDelay;
    }
    if (staticSite) {
      auto encodedSite = scalar(2);
      if (!encodedSite || *encodedSite == UINT64_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      staticSiteID = *encodedSite;
    }
    if (clocking) {
      auto encodedOutput = scalar(site.inputCount - 1);
      if (!encodedOutput || *encodedOutput == UINT64_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      clockingOutput = *encodedOutput;
    }
    // Compiled code notes its own captures for --debug-check-wakeups.
    auto noteCapture = [&](uint64_t handle, uint64_t width, const uint8_t *bits,
                           const uint8_t *unknownBits) {
      if (context->wakeupCheck) [[unlikely]]
        talos_rt_v1_context_note_nba_capture(
            context, handle, width, 0, 1, UINT32_MAX, width, bits, unknownBits);
    };
    if (managedValue || automatic || boundedStatic) {
      if (driver && (managedValue || automatic || !boundedStatic))
        return TALOS_RT_INVALID_HANDLE;
      int64_t first = start < begin ? begin - start : 0;
      int64_t last = static_cast<int64_t>(value.width);
      if (start > end || end - start < last)
        last = end - start;
      if (first >= last)
        return TALOS_RT_OK;
      if ((stringValue || managedValue) && (first != 0 || last != 64))
        return TALOS_RT_INVALID_BYTECODE;
      int64_t selectedStart = start + first;
      uint64_t stable =
          automatic       ? encodeAutomaticHandle(objectID, selectedStart)
          : boundedStatic ? encodeStaticHandle(objectID, selectedStart)
                          : static_cast<uint64_t>(selectedStart);
      if (stable == UINT64_MAX)
        return TALOS_RT_INVALID_HANDLE;
      uint64_t selectedWidth = static_cast<uint64_t>(last - first);
      if (!driver && staticSiteID != UINT64_MAX && !stringValue &&
          !managedValue && !realWidth && boundedStatic && selectedWidth <= 64 &&
          context->nativeSchedulePlan && !context->nativeScheduleDeoptimized) {
        uint64_t packedValue = extractScalarBits(
            value.value, static_cast<uint64_t>(first), selectedWidth);
        uint64_t packedUnknown =
            value.fourState
                ? extractScalarBits(value.unknown, static_cast<uint64_t>(first),
                                    selectedWidth)
                : 0;
        uint8_t *valuePlane = queuedValuePlane();
        uint8_t *unknownPlane =
            value.fourState ? queuedUnknownPlane() : nullptr;
        noteCapture(stable, selectedWidth,
                    reinterpret_cast<const uint8_t *>(&packedValue),
                    reinterpret_cast<const uint8_t *>(&packedUnknown));
        return talos_rt_v1_scheduler_static_nba(
            context, staticSiteID, valuePlane, unknownPlane,
            context->execution->state_bit_count, stable, selectedWidth,
            reinterpret_cast<const uint8_t *>(&packedValue),
            value.fourState ? reinterpret_cast<const uint8_t *>(&packedUnknown)
                            : nullptr);
      }
      ScheduledNBA update;
      update.valuePlane = nullptr;
      update.unknownPlane = nullptr;
      update.planeBitCount = automatic ? static_cast<uint64_t>(end)
                                       : context->execution->state_bit_count;
      update.bitOffset = stable;
      update.bitWidth = selectedWidth;
      update.realWidth = realWidth;
      update.clockingOutput = clockingOutput;
      update.stringValue = stringValue;
      update.managedValue = managedValue;
      update.driver = driver;
      update.rootedString = rootedString;
      if (managedValue)
        update.rootedManaged = rootedManaged;
      // Use the scheduler's scalar NBA payload for ordinary packed state.
      // Each enqueue keeps its own sequence and both captured planes.
      if (boundedStatic && !driver && !stringValue && !managedValue &&
          selectedWidth <= 64) {
        update.inlinePacked = true;
        update.inlineValue =
            extractScalarBits(value.value, first, selectedWidth);
        if (value.fourState)
          update.inlineUnknown =
              extractScalarBits(value.unknown, first, selectedWidth);
      } else {
        uint64_t bytes = (update.bitWidth + 7) / 8;
        update.value.assign(static_cast<size_t>(bytes), 0);
        if (value.fourState)
          update.unknown.assign(static_cast<size_t>(bytes), 0);
        for (uint64_t offset = 0; offset < update.bitWidth; offset += 64) {
          uint64_t count = std::min<uint64_t>(64, update.bitWidth - offset);
          uint64_t source = static_cast<uint64_t>(first) + offset;
          storePackedBytes(update.value.data(), offset, count,
                           extractScalarBits(value.value, source, count));
          if (value.fourState)
            storePackedBytes(update.unknown.data(), offset, count,
                             extractScalarBits(value.unknown, source, count));
        }
      }
      if (!driver && staticSiteID != UINT64_MAX && !stringValue &&
          !managedValue && !realWidth && boundedStatic &&
          context->nativeSchedulePlan && !context->nativeScheduleDeoptimized) {
        uint8_t *valuePlane = queuedValuePlane();
        uint8_t *unknownPlane =
            value.fourState ? queuedUnknownPlane() : nullptr;
        noteCapture(stable, update.bitWidth, update.value.data(),
                    value.fourState ? update.unknown.data() : nullptr);
        return talos_rt_v1_scheduler_static_nba(
            context, staticSiteID, valuePlane, unknownPlane,
            context->execution->state_bit_count, stable, update.bitWidth,
            update.value.data(),
            value.fourState ? update.unknown.data() : nullptr);
      }
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (context->nextSchedulerSequence == 0)
        return TALOS_RT_OUT_OF_RESOURCES;
      update.execRegion = talos_rt_commit_region(
          context->activeHomeRegion == UINT32_MAX
              ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
              : context->activeHomeRegion);
      if (update.execRegion == UINT32_MAX)
        return TALOS_RT_INVALID_LIFECYCLE;
      const bool watched = boundedStatic && context->observedWriters &&
                           context->observedWriters->rootUsers.count(objectID);
      UpdateOrder order;
      if (talos_rt_status status =
              UpdateOrder::ask(context, update.execRegion, delay,
                               watched ? UpdateOrder::Target::Watched
                                       : UpdateOrder::Target::Variable,
                               order);
          status != TALOS_RT_OK)
        return status;
      if (automatic) {
        auto found = context->nativeAutomaticStates.find(objectID);
        if (found == context->nativeAutomaticStates.end())
          return TALOS_RT_INVALID_HANDLE;
        if (found->second.referenceCount == UINT64_MAX)
          return TALOS_RT_OUT_OF_RESOURCES;
        update.retainedAutomaticID = objectID;
      } else if (update.inlinePacked && !context->nativeSchedulePlan &&
                 clockingOutput == UINT64_MAX && !context->saif &&
                 !context->powerNBAs && !context->wakeupCheck &&
                 !context->vpiState && selectedStart >= 0 &&
                 !staticSignalObjectWatched(context, objectID)) {
        if (const NativeStaticState *state =
                findNativeStaticState(context, objectID);
            state && static_cast<uint64_t>(selectedStart) <= state->bitWidth &&
            selectedWidth <=
                state->bitWidth - static_cast<uint64_t>(selectedStart) &&
            state->bitOffset <= update.planeBitCount &&
            state->bitWidth <= update.planeBitCount - state->bitOffset)
          update.packedPlaneBit =
              state->bitOffset + static_cast<uint64_t>(selectedStart);
      }
      update.sequence = order.next(context);
      update.dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
      if (context->saif)
        talos_rt_saif_event_issued_unlocked(context, update);
      if (!delay && watched)
        context->postponedSlotHooks |= kVPIWriterSlotHook;
      context->enqueueNBA(std::move(update));
      if (automatic)
        ++context->nativeAutomaticStates.find(objectID)->second.referenceCount;
      return TALOS_RT_OK;
    }
    if (clocking || clockingOutput != UINT64_MAX)
      return TALOS_RT_INVALID_HANDLE;
    if (stringValue && (value.width != 64 || start < begin || start < 0 ||
                        end < start || end - start < 64))
      return TALOS_RT_INVALID_BYTECODE;
    ScheduledDesignNBA update;
    update.handleKind = kind;
    update.begin = begin;
    update.start = start;
    update.end = end;
    update.bitWidth = value.width;
    update.realWidth = realWidth;
    update.stringValue = stringValue;
    if (stringValue)
      update.rootedString = rootedString;
    update.value = std::move(value.value).takeVector();
    update.unknown = std::move(value.unknown).takeVector();
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (context->nextSchedulerSequence == 0)
        return TALOS_RT_OUT_OF_RESOURCES;
      update.execRegion = talos_rt_commit_region(
          context->activeHomeRegion == UINT32_MAX
              ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
              : context->activeHomeRegion);
      if (update.execRegion == UINT32_MAX)
        return TALOS_RT_INVALID_LIFECYCLE;
      UpdateOrder order;
      if (talos_rt_status status =
              UpdateOrder::ask(context, update.execRegion, delay,
                               UpdateOrder::Target::Other, order);
          status != TALOS_RT_OK)
        return status;
      update.sequence = order.next(context);
      update.dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
      if (context->saif) {
        update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
        update.saifInputTime = context->schedulerTime;
      }
      context->scheduledDesignNBAs.push_back(std::move(update));
    }
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_EVENT_TRIGGER: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout event = layoutAt(image, frame.function, inputRegister(0));
    uint32_t kind = 0;
    int64_t start = -1;
    const uint8_t *address = frame.data + event.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&start, address + 16, 8);
    if (kind != TALOS_RT_DESCRIPTOR_EVENT)
      return TALOS_RT_INVALID_HANDLE;
    // The canonical event-null bytecode handle carries an all-ones start.
    // IEEE 1800-2017 15.5.5.2 makes every trigger of it a no-op, including
    // delayed and nonblocking triggers.
    if (start == -1)
      return TALOS_RT_OK;
    if (start < 0)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t stableID = static_cast<uint64_t>(start);
    uint64_t delay = 0;
    if (site.inputCount == 2) {
      std::optional<uint64_t> encodedDelay = scalar(1);
      if (!encodedDelay)
        return TALOS_RT_INVALID_BYTECODE;
      delay = *encodedDelay;
    }
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    uint32_t retainedAutomaticID = 0;
    int64_t automaticOffset = 0;
    if (decodeAutomaticHandle(stableID, retainedAutomaticID, automaticOffset)) {
      auto found = context->nativeAutomaticStates.find(retainedAutomaticID);
      if (found == context->nativeAutomaticStates.end())
        return TALOS_RT_INVALID_HANDLE;
      if (signature.flags != 0 && found->second.referenceCount == UINT64_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
    }
    if (signature.flags != 0) {
      if (context->nextSchedulerSequence == 0)
        return TALOS_RT_OUT_OF_RESOURCES;
      uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                             ? UINT64_MAX
                             : context->schedulerTime + delay;
      uint32_t execRegion = talos_rt_commit_region(
          context->activeHomeRegion == UINT32_MAX
              ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
              : context->activeHomeRegion);
      if (execRegion == UINT32_MAX)
        return TALOS_RT_INVALID_LIFECYCLE;
      UpdateOrder order;
      if (talos_rt_status status = UpdateOrder::ask(
              context, execRegion, delay, UpdateOrder::Target::Other, order);
          status != TALOS_RT_OK)
        return status;
      context->scheduledDesignEvents.push_back({order.next(context), dueTime,
                                                execRegion, stableID,
                                                retainedAutomaticID});
      if (retainedAutomaticID != 0)
        ++context->nativeAutomaticStates.find(retainedAutomaticID)
              ->second.referenceCount;
      return TALOS_RT_OK;
    }
    EventState &eventState = context->events[stableID];
    if (++eventState.generation == 0)
      eventState.generation = 1;
    eventState.lastTriggeredTime = context->schedulerTime;
    if (!talos_rt_notify_event_order_waiters_unlocked(context, stableID))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                     : context->schedulerStatus;
    if (!talos_rt_notify_observer_event_unlocked(context, stableID))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                     : context->schedulerStatus;
    if (++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_EVENT_REPLACE_AFTER: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout event = layoutAt(image, frame.function, inputRegister(0));
    uint32_t kind = 0;
    int64_t start = -1;
    const uint8_t *address = frame.data + event.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&start, address + 16, 8);
    if (kind != TALOS_RT_DESCRIPTOR_EVENT)
      return TALOS_RT_INVALID_HANDLE;
    // IEEE 1800-2017 15.5.5.2 makes a null named event inert for both
    // scheduling and cancellation.
    if (start == -1)
      return TALOS_RT_OK;
    if (start < 0)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t delay = 0;
    if (site.inputCount == 2) {
      std::optional<uint64_t> encodedDelay = scalar(1);
      if (!encodedDelay)
        return TALOS_RT_INVALID_BYTECODE;
      delay = *encodedDelay;
    }
    talos_rt_v1_scheduler_event_replace_after(
        context, static_cast<uint64_t>(start), site.inputCount == 2 ? 1u : 0u,
        delay);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    return context->schedulerStatus;
  }
  case TALOS_RT_INTRINSIC_V1_EVENT_TRIGGERED: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout event = layoutAt(image, frame.function, inputRegister(0));
    uint32_t kind = 0;
    int64_t start = -1;
    const uint8_t *address = frame.data + event.offset;
    std::memcpy(&kind, address, 4);
    std::memcpy(&start, address + 16, 8);
    if (kind != TALOS_RT_DESCRIPTOR_EVENT)
      return TALOS_RT_INVALID_HANDLE;
    // IEEE 15.5.3: a null named event has no persistent triggered state.
    if (start == -1)
      return sentinel(0, 0);
    if (start < 0)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t triggered = talos_rt_v1_scheduler_event_triggered(
        context, static_cast<uint64_t>(start));
    return sentinel(0, triggered);
  }
  case TALOS_RT_INTRINSIC_V1_WAIT_ORDER_FAILED:
    return sentinel(0, talos_rt_v1_scheduler_wait_order_failed(context));
  case TALOS_RT_INTRINSIC_V1_CLOCK_OCCURRENCE_CONSUME:
    return sentinel(
        0, talos_rt_v1_clock_occurrence_consume(context, signature.flags));
  case TALOS_RT_INTRINSIC_V1_TIME_STEP_NOTIFY: {
    Layout step = layoutAt(image, frame.function, inputRegister(0));
    uint64_t stable = UINT64_MAX;
    if (step.kind != TALOS_RT_DBREG_HANDLE ||
        !encodeCanonicalHandle(frame.data + step.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    return talos_rt_v1_time_step_notify(context, stable, signature.flags);
  }
  case TALOS_RT_INTRINSIC_V1_CLOCKING_OUTPUT_TRACK:
  case TALOS_RT_INTRINSIC_V1_CLOCKING_OUTPUT_CURRENT:
  case TALOS_RT_INTRINSIC_V1_CLOCKING_BLOCK_EVENT_PENDING:
  case TALOS_RT_INTRINSIC_V1_CLOCKING_BLOCK_EVENT_OCCURRED: {
    Layout clock = layoutAt(image, frame.function, inputRegister(0));
    auto width = scalar(1);
    if (clock.kind != TALOS_RT_DBREG_HANDLE || !width || *width == 0)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t stable = UINT64_MAX;
    if (!encodeCanonicalHandle(frame.data + clock.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    if (signature.id == TALOS_RT_INTRINSIC_V1_CLOCKING_OUTPUT_TRACK)
      return talos_rt_v1_clocking_output_track(context, stable, *width,
                                               signature.flags);
    if (signature.id == TALOS_RT_INTRINSIC_V1_CLOCKING_BLOCK_EVENT_PENDING)
      return sentinel(0, talos_rt_v1_clocking_block_event_pending(
                             context, stable, *width, signature.flags));
    if (signature.id == TALOS_RT_INTRINSIC_V1_CLOCKING_BLOCK_EVENT_OCCURRED)
      return sentinel(0, talos_rt_v1_clocking_block_event_occurred(
                             context, stable, *width, signature.flags));
    return sentinel(0, talos_rt_v1_clocking_output_current(
                           context, stable, *width, signature.flags));
  }
  case TALOS_RT_INTRINSIC_V1_NOCHANGE_UPDATE: {
    std::optional<uint64_t> mask = readScalar(image, frame, inputRegister(0));
    std::optional<uint64_t> start = readScalar(image, frame, inputRegister(1));
    std::optional<uint64_t> end = readScalar(image, frame, inputRegister(2));
    if (!mask || !start || !end)
      return TALOS_RT_INVALID_DESIGN;
    return sentinel(0,
                    talos_rt_v1_nochange_update(context, signature.flags, *mask,
                                                static_cast<int64_t>(*start),
                                                static_cast<int64_t>(*end)));
  }
  case TALOS_RT_INTRINSIC_V1_STATE_ALLOC:
  case TALOS_RT_INTRINSIC_V1_STATE_ALLOC_TYPED: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout initialLayout = layoutAt(image, frame.function, inputRegister(0));
    uint64_t stable = UINT64_MAX;
    uint64_t initialWidth = initialLayout.width;
    talos_rt_status status = TALOS_RT_OK;
    if (initialLayout.kind == TALOS_RT_DBREG_MANAGED) {
      talos_rt_object_v1 *initial = readManaged(inputRegister(0));
      status = talos_rt_native_state_alloc_managed(context, initial, &stable);
    } else if (initialLayout.kind == TALOS_RT_DBREG_HANDLE &&
               (initialLayout.flags & TALOS_RT_DBREG_EVENT)) {
      uint64_t identity = UINT64_MAX;
      if (signature.id != TALOS_RT_INTRINSIC_V1_STATE_ALLOC ||
          site.inputCount != 1 ||
          read32(frame.data + initialLayout.offset) !=
              TALOS_RT_DESCRIPTOR_EVENT ||
          !encodeCanonicalHandle(frame.data + initialLayout.offset, identity))
        return TALOS_RT_INVALID_BYTECODE;
      initialWidth = 64;
      status = talos_rt_v1_native_state_alloc(
          context, initialWidth, reinterpret_cast<const uint8_t *>(&identity),
          nullptr, &stable);
    } else {
      Logic initial = readLogic(frame.data, initialLayout);
      initialWidth = initial.width;
      const uint8_t *value =
          reinterpret_cast<const uint8_t *>(initial.value.data());
      const uint8_t *unknown =
          initial.fourState
              ? reinterpret_cast<const uint8_t *>(initial.unknown.data())
              : nullptr;
      if (signature.id == TALOS_RT_INTRINSIC_V1_STATE_ALLOC_TYPED) {
        if (site.inputCount < 4 || ((site.inputCount - 1) % 3) != 0)
          return TALOS_RT_INVALID_BYTECODE;
        std::vector<talos_rt_managed_root_slot_v1> slots;
        slots.reserve((site.inputCount - 1) / 3);
        for (uint32_t index = 1; index != site.inputCount; index += 3) {
          std::optional<uint64_t> bitOffset = scalar(index);
          std::optional<uint64_t> kindMask = scalar(index + 1);
          std::optional<uint64_t> flags = scalar(index + 2);
          if (!bitOffset || !kindMask || !flags || *kindMask > UINT32_MAX ||
              *flags > UINT32_MAX)
            return TALOS_RT_INVALID_BYTECODE;
          slots.push_back({*bitOffset, static_cast<uint32_t>(*kindMask),
                           static_cast<uint32_t>(*flags)});
        }
        status = talos_rt_v1_native_state_alloc_with_typed_roots(
            context, initial.width, value, unknown, slots.data(), slots.size(),
            &stable);
      } else if (site.inputCount > 1) {
        std::vector<uint64_t> rootOffsets;
        rootOffsets.reserve(site.inputCount - 1);
        for (uint32_t index = 1; index != site.inputCount; ++index) {
          std::optional<uint64_t> rootOffset = scalar(index);
          if (!rootOffset)
            return TALOS_RT_INVALID_BYTECODE;
          rootOffsets.push_back(*rootOffset);
        }
        status = talos_rt_native_state_alloc_with_root_offsets(
            context, initial.width, value, unknown, std::move(rootOffsets),
            &stable);
      } else
        status = talos_rt_v1_native_state_alloc(context, initial.width, value,
                                                unknown, &stable);
    }
    if (status != TALOS_RT_OK)
      return status;
    uint32_t id = 0;
    int64_t offset = 0;
    if (!decodeAutomaticHandle(stable, id, offset) || offset != 0)
      return TALOS_RT_INVALID_HANDLE;
    Layout destination = layoutAt(image, frame.function, outputRegister(0));
    uint8_t *address = frame.data + destination.offset;
    std::memset(address, 0, destination.size);
    uint32_t kind = kAutomaticHandleKind | TALOS_RT_DESCRIPTOR_STORAGE;
    uint64_t base = stable;
    int64_t begin = 0;
    int64_t start = 0;
    int64_t end = static_cast<int64_t>(initialWidth);
    std::memcpy(address, &kind, sizeof(kind));
    std::memcpy(address + 8, &base, sizeof(base));
    std::memcpy(address + 16, &start, sizeof(start));
    std::memcpy(address + 24, &end, sizeof(end));
    (void)begin;
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_STATE_RELEASE_OWNER: {
    // The allocating frame gives up its owner reference to automatic storage
    // after the storage's last use; references held elsewhere keep it.
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    Layout reference = layoutAt(image, frame.function, inputRegister(0));
    uint64_t stable = UINT64_MAX;
    if (!encodeCanonicalHandle(frame.data + reference.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    return talos_rt_v1_native_state_release(context, stable, 1);
  }
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FRAME_RETAIN:
  case TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FRAME_RELEASE: {
    // A reference to automatic storage held past its owner's release keeps
    // the storage until this activation releases it or ends. Managed and path
    // references are kept by their owning objects instead.
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_object_v1 *owner = nullptr;
    uint64_t payload = 0;
    uint32_t managed = 0;
    if (!readArgumentRef(inputRegister(0), owner, payload, managed))
      return TALOS_RT_INVALID_BYTECODE;
    if (managed != 0)
      return TALOS_RT_OK;
    return signature.id == TALOS_RT_INTRINSIC_V1_ARGUMENT_REF_FRAME_RETAIN
               ? talos_rt_v1_native_state_frame_retain(context, payload)
               : talos_rt_v1_native_state_frame_release(context, payload);
  }
  case TALOS_RT_INTRINSIC_V1_DISABLE_CHILDREN:
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    return talos_rt_v1_scheduler_disable_children(context);
  case TALOS_RT_INTRINSIC_V1_CONTROL_ENTER: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t activation = 0;
    talos_rt_status status =
        talos_rt_v1_control_enter(context, signature.flags, &activation);
    return status == TALOS_RT_OK ? sentinel(0, activation) : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_BOUNDARY: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> activation = scalar(0);
    if (!activation || signature.flags == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_control_boundary(context, *activation, signature.flags);
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_BIND_ASSERTION_EPOCH: {
    auto activation = scalar(0);
    Layout epoch = layoutAt(image, frame.function, inputRegister(1));
    uint64_t stable = 0;
    if (!context || !activation || epoch.kind != TALOS_RT_DBREG_HANDLE ||
        !encodeCanonicalHandle(frame.data + epoch.offset, stable))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_control_bind_assertion_epoch(context, *activation,
                                                    stable);
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_LEAVE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> activation = scalar(0);
    if (!activation)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_control_leave(context, *activation);
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_DISABLE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t activation = 0;
    if (site.inputCount != 0) {
      std::optional<uint64_t> value = scalar(0);
      if (!value)
        return TALOS_RT_INVALID_BYTECODE;
      activation = *value;
    }
    // See BytecodeOperationEncoding: bit 31 all activations, bit 30 an
    // outermost procedure scope, then the target ID.
    uint32_t flags =
        ((signature.flags >> 31) ? TALOS_RT_CONTROL_DISABLE_ALL : 0) |
        (((signature.flags >> 30) & 1) ? TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE
                                       : 0);
    talos_rt_status status = talos_rt_v1_control_disable(
        context, signature.flags & ((UINT32_C(1) << 30) - 1), activation,
        flags);
    return status == TALOS_RT_OK && disableKilledCurrent(context)
               ? TALOS_RT_PROCESS_KILLED_CURRENT
               : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_DISABLE_SELECTED: {
    auto target = scalar(0), activation = scalar(1), flags = scalar(2);
    if (!target || !activation || !flags ||
        *flags > (TALOS_RT_CONTROL_DISABLE_ALL |
                  TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE))
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t selected = 0;
    auto status = talos_rt_v1_control_disable_selected(
        context, *target, *activation, static_cast<uint32_t>(*flags),
        &selected);
    if (status == TALOS_RT_OK && disableKilledCurrent(context))
      return TALOS_RT_PROCESS_KILLED_CURRENT;
    return status == TALOS_RT_OK ? sentinel(0, selected) : status;
  }
  case TALOS_RT_INTRINSIC_V1_CONTROL_ESCAPE_PENDING:
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    return sentinel(0, talos_rt_v1_control_escape_pending(context));
  case TALOS_RT_INTRINSIC_V1_STATIC_ONCE:
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    return sentinel(0, talos_rt_v1_static_once(context, signature.flags));
  case TALOS_RT_INTRINSIC_V1_DEFERRED_ONCE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> siteID = scalar(0);
    if (!siteID || *siteID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0, talos_rt_v1_deferred_once(context, *siteID));
  }
  case TALOS_RT_INTRINSIC_V1_DEFERRED_ENQUEUE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> siteID = scalar(0);
    if (!siteID || *siteID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    if (site.inputCount == 2) {
      std::optional<uint64_t> assertionID = scalar(1);
      if (!assertionID || *assertionID == 0)
        return TALOS_RT_INVALID_BYTECODE;
      return sentinel(0, talos_rt_v1_deferred_enqueue_for_assertion(
                             context, *siteID, *assertionID));
    }
    return sentinel(0, talos_rt_v1_deferred_enqueue(context, *siteID));
  }
  case TALOS_RT_INTRINSIC_V1_DEFERRED_FLUSH:
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_v1_deferred_flush(context);
    return TALOS_RT_OK;
  case TALOS_RT_INTRINSIC_V1_DEFERRED_MATURE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> ticket = scalar(0);
    if (!ticket || *ticket == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0, talos_rt_v1_deferred_mature(context, *ticket));
  }
  case TALOS_RT_INTRINSIC_V1_UPF_ASSERTION_CONTROL: {
    auto assertionID = scalar(0);
    if (!assertionID)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_upf_assertion_control(context, signature.flags,
                                             *assertionID);
  }
  case TALOS_RT_INTRINSIC_V1_ASSERTION_CONTROL: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t action = signature.flags;
    size_t assertionIDIndex = 0;
    if (action == 0) {
      std::optional<uint64_t> dynamicAction = scalar(0);
      if (!dynamicAction || *dynamicAction > UINT32_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      action = static_cast<uint32_t>(*dynamicAction);
      assertionIDIndex = 1;
    }
    std::optional<uint64_t> assertionID = scalar(assertionIDIndex);
    if (!assertionID || *assertionID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_assertion_control(context, action, *assertionID);
  }
  case TALOS_RT_INTRINSIC_V1_ASSERTION_ENABLED: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> assertionID = scalar(0);
    if (!assertionID || *assertionID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0, talos_rt_v1_assertion_enabled(context, *assertionID));
  }
  case TALOS_RT_INTRINSIC_V1_ASSERTION_ACTION_STATE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> assertionID = scalar(0);
    if (!assertionID || *assertionID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0,
                    talos_rt_v1_assertion_action_state(context, *assertionID));
  }
  case TALOS_RT_INTRINSIC_V1_ASSERTION_KILL_EPOCH: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    std::optional<uint64_t> assertionID = scalar(0);
    if (!assertionID || *assertionID == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0, talos_rt_v1_assertion_kill_epoch(context, *assertionID));
  }
  case TALOS_RT_INTRINSIC_V1_MONITOR_REGISTER: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    uint32_t descriptor = 0;
    uint64_t epoch = 0;
    if (signature.flags) {
      auto channels = scalar(1), changes = scalar(2);
      if (!channels || !changes)
        return TALOS_RT_INVALID_BYTECODE;
      descriptor = static_cast<uint32_t>(*channels);
      epoch = *changes;
    }
    Layout process = layoutAt(image, frame.function, inputRegister(0));
    if (process.kind == TALOS_RT_DBREG_BITS && process.width == 64 &&
        process.size == sizeof(uint64_t)) {
      uint64_t logicalProcess = 0;
      std::memcpy(&logicalProcess, frame.data + process.offset,
                  sizeof(logicalProcess));
      return signature.flags ? talos_rt_v1_file_monitor_register_logical(
                                   context, logicalProcess, descriptor, epoch)
                             : talos_rt_v1_monitor_register_logical(
                                   context, logicalProcess);
    }
    if (process.kind != TALOS_RT_DBREG_HANDLE || process.size < 32)
      return TALOS_RT_INVALID_BYTECODE;
    const uint8_t *address = frame.data + process.offset;
    uint32_t kind = 0;
    int64_t begin = 0, start = kInvalidHandleStart, end = 0;
    std::memcpy(&kind, address, 4);
    std::memcpy(&begin, address + 8, 8);
    std::memcpy(&start, address + 16, 8);
    std::memcpy(&end, address + 24, 8);
    if (kind != TALOS_RT_DESCRIPTOR_PROCESS || begin <= 0 || begin != start ||
        end != begin + 1)
      return TALOS_RT_INVALID_HANDLE;
    return signature.flags
               ? talos_rt_v1_file_monitor_register_logical(
                     context, static_cast<uint64_t>(begin), descriptor, epoch)
               : talos_rt_v1_monitor_register(context,
                                              static_cast<uint64_t>(begin), 1);
  }
  case TALOS_RT_INTRINSIC_V1_PROCESS_CURRENT:
    return sentinel(0, talos_rt_v1_process_current(context));
  case TALOS_RT_INTRINSIC_V1_PROCESS_STATUS: {
    auto logicalProcess = scalar(0);
    talos_rt_process_state state = TALOS_RT_PROCESS_FINISHED;
    if (!logicalProcess)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_process_status(context, *logicalProcess, &state);
    return status == TALOS_RT_OK ? sentinel(0, state) : status;
  }
  case TALOS_RT_INTRINSIC_V1_PROCESS_EVENT_PENDING: {
    auto logicalProcess = scalar(0);
    uint32_t pending = 0;
    if (!logicalProcess)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_process_event_pending(context, *logicalProcess, &pending);
    return status == TALOS_RT_OK ? sentinel(0, pending) : status;
  }
  case TALOS_RT_INTRINSIC_V1_PROCESS_RANDOM_GET: {
    auto logicalProcess = scalar(0);
    talos_rt_random_state_v1 state{};
    if (!logicalProcess)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_process_random_get(context, *logicalProcess, &state);
    if (status != TALOS_RT_OK)
      return status;
    status = sentinel(0, state.state);
    return status == TALOS_RT_OK ? sentinel(1, state.increment) : status;
  }
  case TALOS_RT_INTRINSIC_V1_PROCESS_RANDOM_SET: {
    auto logicalProcess = scalar(0);
    auto state = scalar(1);
    auto increment = scalar(2);
    if (!logicalProcess || !state || !increment)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_random_state_v1 snapshot{*state, *increment};
    return talos_rt_v1_process_random_set(context, *logicalProcess, &snapshot);
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_OPEN: {
    auto path = bytes(0);
    if (!path)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_open(context, path->data, path->size);
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_OPEN_STRING: {
    talos_rt_string_v1 path = 0;
    if (!readString(inputRegister(0), path))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_open_string(context, path);
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_TIMESCALE: {
    auto exponent = scalar(0);
    if (!exponent)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_timescale(
        context, static_cast<int32_t>(static_cast<uint32_t>(*exponent)));
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_VARS: {
    auto levels = scalar(0);
    auto scope = bytes(1);
    if (!levels || !scope)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_vars(context, *levels, scope->data, scope->size);
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_ALL:
    return talos_rt_v1_dump_all(context);
  case TALOS_RT_INTRINSIC_V1_DUMP_LIMIT: {
    auto limit = scalar(0);
    if (!limit)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_limit(context, *limit);
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_FLUSH:
    return talos_rt_v1_dump_flush(context);
  case TALOS_RT_INTRINSIC_V1_DUMP_CONTROL:
    return talos_rt_v1_dump_control(context, signature.flags);
  case TALOS_RT_INTRINSIC_V1_DUMP_PORTS: {
    talos_rt_string_v1 path = 0;
    auto exponent = scalar(1);
    if (!readString(inputRegister(0), path) || !exponent)
      return TALOS_RT_INVALID_BYTECODE;
    std::vector<talos_rt_string_span_v1> scopes(site.inputCount - 2);
    for (uint32_t index = 2; index != site.inputCount; ++index)
      if (!readString(inputRegister(index), scopes[index - 2].string))
        return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_ports(
        context, path, scopes.data(), scopes.size(),
        static_cast<int32_t>(static_cast<uint32_t>(*exponent)));
  }
  case TALOS_RT_INTRINSIC_V1_DUMP_PORTS_CONTROL: {
    talos_rt_string_v1 path = 0;
    auto value = scalar(1);
    if (!readString(inputRegister(0), path) || !value)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_dump_ports_control(context, path, signature.flags,
                                          *value);
  }
  case TALOS_RT_INTRINSIC_V1_MONITOR_CONTROL:
    return talos_rt_v1_monitor_control(context, signature.flags);
  case TALOS_RT_INTRINSIC_V1_MONITOR_SAMPLED:
    return sentinel(0, talos_rt_v1_monitor_sampled(context));
  case TALOS_RT_INTRINSIC_V1_MONITOR_CURRENT:
    return sentinel(0, talos_rt_v1_monitor_current(context));
  case TALOS_RT_INTRINSIC_V1_MONITOR_ENABLED:
    return sentinel(0, talos_rt_v1_monitor_enabled(context));
  case TALOS_RT_INTRINSIC_V1_IMPORT:
  case TALOS_RT_INTRINSIC_V1_DPI_IMPORT: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT &&
        (!designBytecodeDpiOpenAggregatePack ||
         !designBytecodeDpiOpenAggregateUnpack ||
         !designBytecodeDpiOpenPrepareRecursive ||
         !designBytecodeDpiOpenFinishRecursive ||
         !designBytecodeDpiAggregatePack || !designBytecodeDpiAggregateUnpack ||
         !designBytecodeDpiOpenAggregateRootsPush ||
         !designBytecodeDpiAggregateRootsPop))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t firstInput = 0;
    talos_rt_import_site_v1 importSite{
        TALOS_RT_VERSION,
        0,
        signature.flags,
        0,
        UINT64_MAX,
        nullptr,
        0,
        0,
        0,
        0,
    };
    uint32_t dataOutputCount = site.outputCount;
    std::vector<uint8_t> dpiInputFlags;
    std::vector<uint8_t> dpiOutputFlags;
    struct DPIABIEntry {
      uint32_t kind = 0;
      uint32_t direction = 0;
      uint32_t width = 0;
      uint32_t flags = 0;
    };
    std::vector<DPIABIEntry> dpiEntries;
    struct DPIOpenLayout {
      uint32_t storage = 0;
      uint32_t elementKind = 0;
      uint32_t elementWidth = 0;
      uint32_t fourState = 0;
      uint32_t transportFourState = 0;
      uint64_t transportWidth = 0;
      uint64_t elementCSize = 0;
      uint64_t elementStringCount = 0;
      uint32_t elementCAlignment = 0;
      int64_t packedLeft = 0;
      int64_t packedRight = 0;
      std::vector<int64_t> elementPlan;
      std::vector<int64_t> ranges;
      std::vector<int64_t> sourceRanges;
      std::vector<int64_t> shapePlan;
    };
    struct DPIOpenStorage {
      std::vector<uint8_t> data;
      std::vector<uint8_t> flatValue;
      std::vector<uint8_t> flatUnknown;
      std::vector<talos_rt_dpi_dimension_v1> dimensions;
      talos_rt_dpi_open_array_v1 descriptor{};
      std::unique_ptr<void, decltype(&std::free)> recursiveAllocation{
          nullptr, &std::free};
      talos_rt_object_v1 *container = nullptr;
      uint64_t elementCount = 0;
      uint64_t elementSize = 0;
      uint64_t dataSize = 0;
      uint64_t planeSize = 0;
      uint64_t totalWidth = 0;
      bool dynamic = false;
    };
    struct DPIAggregateLayout {
      uint64_t cSize = 0;
      uint64_t stringCount = 0;
      uint32_t cAlignment = 0;
      std::vector<int64_t> plan;
    };
    struct DPIAggregateStorage {
      std::vector<uint8_t> data;
    };
    std::vector<std::optional<DPIOpenLayout>> dpiOpenLayouts;
    std::vector<std::optional<DPIAggregateLayout>> dpiAggregateLayouts;
    if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT) {
      auto metadata = bytes(0);
      if (!metadata || metadata->size < 56 || site.outputCount == 0)
        return TALOS_RT_INVALID_BYTECODE;
      importSite.version = read32(metadata->data);
      importSite.flags = read32(metadata->data + 4);
      importSite.import_id = read32(metadata->data + 8);
      importSite.reserved = read32(metadata->data + 12);
      importSite.scope_id = read64(metadata->data + 16);
      importSite.source_line = read32(metadata->data + 24);
      importSite.source_column = read32(metadata->data + 28);
      importSite.source_file_size = read64(metadata->data + 32);
      importSite.abi_signature = read64(metadata->data + 40);
      uint32_t logicalInputs = read32(metadata->data + 48);
      uint32_t logicalOutputs = read32(metadata->data + 52);
      uint64_t entryCount = uint64_t{logicalInputs} + uint64_t{logicalOutputs};
      if (entryCount > (UINT64_MAX - 56) / 16)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t layoutOffset = 56 + entryCount * 16;
      if (layoutOffset > metadata->size)
        return TALOS_RT_INVALID_BYTECODE;
      dpiOpenLayouts.resize(static_cast<size_t>(entryCount));
      for (uint64_t index = 0; index != entryCount; ++index) {
        if (layoutOffset > metadata->size - 4)
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t recordSize = read32(metadata->data + layoutOffset);
        if (recordSize == 0) {
          layoutOffset += 4;
          continue;
        }
        if (recordSize < 80 || recordSize > metadata->size - layoutOffset)
          return TALOS_RT_INVALID_BYTECODE;
        const uint8_t *record = metadata->data + layoutOffset;
        DPIOpenLayout layout;
        layout.storage = read32(record + 4);
        layout.elementKind = read32(record + 8);
        layout.elementWidth = read32(record + 12);
        layout.fourState = read32(record + 16);
        layout.transportWidth = read64(record + 20);
        layout.packedLeft = static_cast<int64_t>(read64(record + 28));
        layout.packedRight = static_cast<int64_t>(read64(record + 36));
        uint32_t dimensions = read32(record + 44);
        layout.elementCAlignment = read32(record + 48);
        layout.transportFourState = read32(record + 52);
        layout.elementCSize = read64(record + 56);
        layout.elementStringCount = read64(record + 64);
        uint64_t planWords = read64(record + 72);
        uint64_t shapeWords =
            layout.storage == 2 ? uint64_t{dimensions} * 8 : uint64_t{0};
        if (planWords == 0 || planWords % 8 != 0 ||
            planWords > (UINT32_MAX - 80) / 8 ||
            uint64_t{dimensions} > (UINT32_MAX - 80 - planWords * 8) / 32 ||
            shapeWords >
                (UINT32_MAX - 80 - planWords * 8 - uint64_t{dimensions} * 32) /
                    8 ||
            recordSize != 80 + planWords * 8 + uint64_t{dimensions} * 32 +
                              shapeWords * 8 ||
            layout.storage > 2 || layout.elementWidth == 0 ||
            layout.fourState > 1 || layout.transportFourState > 1 ||
            (layout.storage == 1 &&
             (layout.transportFourState != 0 || dimensions != 1)) ||
            layout.transportWidth == 0 || layout.elementCSize == 0 ||
            layout.elementCAlignment == 0 ||
            (layout.elementCAlignment & (layout.elementCAlignment - 1)) != 0 ||
            layout.elementStringCount > (UINT64_MAX - layout.elementCSize) / 8)
          return TALOS_RT_INVALID_BYTECODE;
        layout.elementPlan.reserve(static_cast<size_t>(planWords));
        for (uint64_t word = 0; word != planWords; ++word)
          layout.elementPlan.push_back(static_cast<int64_t>(
              read64(record + 80 + word * sizeof(uint64_t))));
        uint64_t rangesOffset = 80 + planWords * 8;
        layout.ranges.reserve(uint64_t{dimensions} * 2);
        for (uint32_t dimension = 0; dimension != dimensions; ++dimension) {
          layout.ranges.push_back(static_cast<int64_t>(
              read64(record + rangesOffset + uint64_t{dimension} * 16)));
          layout.ranges.push_back(static_cast<int64_t>(
              read64(record + rangesOffset + 8 + uint64_t{dimension} * 16)));
        }
        uint64_t sourceRangesOffset = rangesOffset + uint64_t{dimensions} * 16;
        layout.sourceRanges.reserve(uint64_t{dimensions} * 2);
        for (uint32_t dimension = 0; dimension != dimensions; ++dimension) {
          layout.sourceRanges.push_back(static_cast<int64_t>(
              read64(record + sourceRangesOffset + uint64_t{dimension} * 16)));
          layout.sourceRanges.push_back(static_cast<int64_t>(read64(
              record + sourceRangesOffset + 8 + uint64_t{dimension} * 16)));
        }
        uint64_t shapeOffset = sourceRangesOffset + uint64_t{dimensions} * 16;
        layout.shapePlan.reserve(static_cast<size_t>(shapeWords));
        for (uint64_t word = 0; word != shapeWords; ++word)
          layout.shapePlan.push_back(static_cast<int64_t>(
              read64(record + shapeOffset + word * sizeof(uint64_t))));
        dpiOpenLayouts[index] = std::move(layout);
        layoutOffset += recordSize;
      }
      dpiAggregateLayouts.resize(static_cast<size_t>(entryCount));
      for (uint64_t index = 0; index != entryCount; ++index) {
        if (layoutOffset > metadata->size - 4)
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t recordSize = read32(metadata->data + layoutOffset);
        if (recordSize == 0) {
          layoutOffset += 4;
          continue;
        }
        if (recordSize < 32 || recordSize > metadata->size - layoutOffset)
          return TALOS_RT_INVALID_BYTECODE;
        const uint8_t *record = metadata->data + layoutOffset;
        DPIAggregateLayout layout;
        layout.cAlignment = read32(record + 4);
        layout.cSize = read64(record + 8);
        layout.stringCount = read64(record + 16);
        uint64_t planWords = read64(record + 24);
        if (layout.cAlignment == 0 ||
            (layout.cAlignment & (layout.cAlignment - 1)) != 0 ||
            layout.cSize == 0 || planWords == 0 || planWords % 8 != 0 ||
            planWords > (UINT32_MAX - 32) / 8 ||
            recordSize != 32 + planWords * 8 ||
            layout.stringCount > (UINT64_MAX - layout.cSize) / 8)
          return TALOS_RT_INVALID_BYTECODE;
        layout.plan.reserve(static_cast<size_t>(planWords));
        for (uint64_t word = 0; word != planWords; ++word)
          layout.plan.push_back(static_cast<int64_t>(
              read64(record + 32 + word * sizeof(uint64_t))));
        dpiAggregateLayouts[index] = std::move(layout);
        layoutOffset += recordSize;
      }
      uint64_t sourceOffset = layoutOffset;
      if (sourceOffset > metadata->size ||
          importSite.source_file_size != metadata->size - sourceOffset ||
          uint64_t{site.inputCount} != uint64_t{logicalInputs} + 1 ||
          uint64_t{site.outputCount} != uint64_t{logicalOutputs} + 1)
        return TALOS_RT_INVALID_BYTECODE;
      importSite.source_file =
          importSite.source_file_size
              ? reinterpret_cast<const char *>(metadata->data + sourceOffset)
              : nullptr;

      auto entry = [&](uint64_t index) {
        const uint8_t *data = metadata->data + 56 + index * 16;
        return DPIABIEntry{read32(data), read32(data + 4), read32(data + 8),
                           read32(data + 12)};
      };
      auto validEntry = [](DPIABIEntry abi) {
        if (abi.kind > 13 || abi.direction > 3 || abi.width == 0 ||
            (abi.flags & ~uint32_t{3}) != 0)
          return false;
        bool fourState = (abi.flags & 1) != 0;
        switch (abi.kind) {
        case 0:
          return abi.width == 1 && !fourState;
        case 1:
          return abi.width == 1;
        case 2:
          return abi.width == 8 && !fourState;
        case 3:
          return abi.width == 16 && !fourState;
        case 4:
          return abi.width == 32 && !fourState;
        case 5:
          return abi.width == 64 && !fourState;
        case 6:
          return !fourState;
        case 7:
          return true;
        case 8:
        case 9:
          return abi.width == 64 && !fourState && (abi.flags & 2) == 0;
        case 10:
          return abi.width == 32 && !fourState && (abi.flags & 2) == 0;
        case 11:
          return abi.width == 64 && !fourState && (abi.flags & 2) == 0;
        case 12:
          return (abi.flags & 2) == 0;
        case 13:
          return true;
        }
        return false;
      };
      auto sameValue = [](DPIABIEntry left, DPIABIEntry right) {
        return left.kind == right.kind && left.width == right.width &&
               left.flags == right.flags;
      };
      auto matchesLayout = [&](DPIABIEntry abi, Layout layout, uint64_t index) {
        if (abi.kind == 12) {
          if (!dpiOpenLayouts[index])
            return false;
          const DPIOpenLayout &open = *dpiOpenLayouts[index];
          if (layout.width != open.transportWidth)
            return false;
          if (open.storage == 1)
            return layout.kind == TALOS_RT_DBREG_MANAGED;
          if (open.transportFourState != 0)
            return layout.kind == TALOS_RT_DBREG_LOGIC;
          // Recursive provenance can be rooted in a managed dynamic/queue
          // handle or in a fixed two-state aggregate of managed handles.
          return layout.kind == TALOS_RT_DBREG_BITS ||
                 (open.storage == 2 && layout.kind == TALOS_RT_DBREG_MANAGED);
        }
        if (abi.kind == 8)
          return layout.kind == TALOS_RT_DBREG_STRING && layout.width == 64;
        if (abi.kind == 9)
          return layout.kind == TALOS_RT_DBREG_BITS && layout.width == 64;
        if (abi.kind == 10)
          return layout.kind == TALOS_RT_DBREG_REAL32 && layout.width == 32;
        if (abi.kind == 11)
          return layout.kind == TALOS_RT_DBREG_REAL64 && layout.width == 64;
        uint8_t expectedKind =
            (abi.flags & 1) != 0 ? TALOS_RT_DBREG_LOGIC : TALOS_RT_DBREG_BITS;
        return layout.kind == expectedKind && layout.width == abi.width;
      };
      uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
      auto appendHash = [&](uint64_t value, unsigned bytes) {
        hash = talos_stable_hash_append_uint_le(hash, value, bytes);
      };
      appendHash(logicalInputs, 8);
      appendHash(logicalOutputs, 8);
      dpiEntries.reserve(static_cast<size_t>(entryCount));
      for (uint64_t index = 0; index != entryCount; ++index) {
        DPIABIEntry abi = entry(index);
        if (!validEntry(abi) ||
            ((abi.kind == 12) != dpiOpenLayouts[index].has_value()) ||
            ((abi.kind == 13) != dpiAggregateLayouts[index].has_value()))
          return TALOS_RT_INVALID_BYTECODE;
        dpiEntries.push_back(abi);
        appendHash(abi.kind, 4);
        appendHash(abi.direction, 4);
        appendHash(abi.width, 4);
        appendHash((abi.flags & 1) != 0, 1);
        appendHash((abi.flags & 2) != 0, 1);
      }
      if (hash == 0)
        hash = 1;
      if (importSite.abi_signature != 0 && hash != importSite.abi_signature)
        return TALOS_RT_INVALID_BYTECODE;
      for (uint32_t index = 0; index != logicalInputs; ++index) {
        DPIABIEntry abi = entry(index);
        if (abi.direction == 3 ||
            !matchesLayout(
                abi, layoutAt(image, frame.function, inputRegister(index + 1)),
                index))
          return TALOS_RT_INVALID_BYTECODE;
        dpiInputFlags.push_back((abi.flags & 2) != 0 ? TALOS_RT_DBREG_SIGNED
                                                     : 0);
      }
      for (uint32_t index = 0; index != logicalOutputs; ++index) {
        DPIABIEntry abi = entry(uint64_t{logicalInputs} + index);
        if (!matchesLayout(
                abi, layoutAt(image, frame.function, outputRegister(index)),
                uint64_t{logicalInputs} + index))
          return TALOS_RT_INVALID_BYTECODE;
        dpiOutputFlags.push_back((abi.flags & 2) != 0 ? TALOS_RT_DBREG_SIGNED
                                                      : 0);
      }
      Layout statusLayout =
          layoutAt(image, frame.function, outputRegister(logicalOutputs));
      if (statusLayout.kind != TALOS_RT_DBREG_STATUS)
        return TALOS_RT_INVALID_BYTECODE;

      uint64_t outputCursor = logicalInputs;
      bool task = (importSite.flags & TALOS_RT_IMPORT_TASK) != 0;
      if (!task && outputCursor < entryCount &&
          entry(outputCursor).direction == 3)
        ++outputCursor;
      for (uint32_t index = 0; index != logicalInputs; ++index) {
        DPIABIEntry input = entry(index);
        if (input.direction == 0)
          continue;
        if (outputCursor >= entryCount)
          return TALOS_RT_INVALID_BYTECODE;
        DPIABIEntry output = entry(outputCursor++);
        if (output.direction != 1 || !sameValue(input, output))
          return TALOS_RT_INVALID_BYTECODE;
      }
      if (outputCursor != entryCount)
        return TALOS_RT_INVALID_BYTECODE;

      firstInput = 1;
      dataOutputCount = logicalOutputs;
    }
    uint32_t inputCount = site.inputCount - firstInput;
    std::vector<talos_rt_import_input_v1> inputs;
    std::vector<talos_rt_import_output_v1> outputs;
    std::vector<std::optional<DPIOpenStorage>> dpiOpenInputs(inputCount);
    std::vector<int64_t> dpiOpenOutputSources(dataOutputCount, -1);
    std::vector<std::optional<DPIAggregateStorage>> dpiAggregateInputs(
        inputCount);
    std::vector<int64_t> dpiAggregateOutputSources(dataOutputCount, -1);
    inputs.reserve(inputCount);
    outputs.reserve(dataOutputCount);
    auto describe = [&](Layout layout, uint8_t *address) {
      uint64_t limbs = layout.kind == TALOS_RT_DBREG_STATUS ? 1
                       : layout.kind == TALOS_RT_DBREG_HANDLE
                           ? 4
                           : limbCount(layout.width);
      uint32_t width = layout.kind == TALOS_RT_DBREG_STATUS ? 32 : layout.width;
      return std::tuple<uint32_t, uint64_t, uint64_t *, uint64_t *>{
          width, limbs, reinterpret_cast<uint64_t *>(address),
          layout.kind == TALOS_RT_DBREG_LOGIC
              ? reinterpret_cast<uint64_t *>(address + limbs * 8)
              : nullptr};
    };
    auto prepareOpenInput = [&](uint32_t index,
                                Layout registerLayout) -> talos_rt_status {
      const DPIOpenLayout &layout = *dpiOpenLayouts[index];
      dpiOpenInputs[index].emplace();
      DPIOpenStorage &storage = *dpiOpenInputs[index];
      if (layout.storage == 1 && dpiEntries[index].direction == 1)
        return TALOS_RT_INVALID_BYTECODE;
      if (layout.storage == 2) {
        if (layout.shapePlan.empty() ||
            (dpiEntries[index].direction == 1 && layout.shapePlan.front() != 0))
          return TALOS_RT_INVALID_BYTECODE;
        uint64_t rootPlaneSize = limbCount(registerLayout.width) * uint64_t{8};
        uint8_t *address = frame.data + registerLayout.offset;
        talos_rt_dpi_open_array_storage_v1 prepared{};
        talos_rt_status recursiveStatus = designBytecodeDpiOpenPrepareRecursive(
            address,
            layout.transportFourState ? address + rootPlaneSize : nullptr,
            rootPlaneSize, layout.transportWidth, layout.transportFourState,
            dpiEntries[index].direction != 0 ? 1 : 0, layout.elementKind,
            layout.elementWidth, layout.fourState,
            static_cast<int32_t>(layout.packedLeft),
            static_cast<int32_t>(layout.packedRight), layout.elementCSize,
            layout.elementCAlignment, layout.elementStringCount,
            layout.elementPlan.data(), layout.elementPlan.size(),
            layout.shapePlan.data(),
            static_cast<uint32_t>(layout.ranges.size() / 2), &prepared);
        if (recursiveStatus != TALOS_RT_OK)
          return recursiveStatus;
        storage.descriptor = prepared.descriptor;
        storage.recursiveAllocation.reset(prepared.allocation);
        storage.elementSize = layout.elementCSize;
        storage.dataSize = storage.descriptor.data_size;
        return TALOS_RT_OK;
      }
      storage.dynamic = layout.storage == 1;
      storage.elementSize = layout.elementCSize;
      if (storage.elementSize == 0)
        return TALOS_RT_INVALID_BYTECODE;

      if (storage.dynamic) {
        storage.container = readManaged(inputRegister(index + firstInput));
        storage.elementCount = talos_rt_v1_container_size(storage.container);
        storage.totalWidth = storage.elementCount * layout.elementWidth;
        if (layout.elementWidth != 0 &&
            storage.totalWidth / layout.elementWidth != storage.elementCount)
          return TALOS_RT_INVALID_BYTECODE;
        storage.planeSize =
            storage.totalWidth / 8 + ((storage.totalWidth & 7) != 0);
      } else {
        storage.elementCount = 1;
        for (size_t range = 0; range != layout.ranges.size(); range += 2) {
          int64_t left = layout.ranges[range];
          int64_t right = layout.ranges[range + 1];
          uint64_t extent = static_cast<uint64_t>(std::max(left, right) -
                                                  std::min(left, right)) +
                            1;
          if (extent == 0 || storage.elementCount > UINT64_MAX / extent)
            return TALOS_RT_INVALID_BYTECODE;
          storage.elementCount *= extent;
        }
        storage.totalWidth = layout.transportWidth;
        storage.planeSize = uint64_t{limbCount(registerLayout.width)} * 8;
        if (storage.elementCount > UINT64_MAX / layout.elementWidth ||
            storage.elementCount * layout.elementWidth != storage.totalWidth)
          return TALOS_RT_INVALID_BYTECODE;
      }
      if (storage.elementCount > UINT64_MAX / storage.elementSize ||
          storage.elementCount * storage.elementSize > SIZE_MAX ||
          storage.planeSize > SIZE_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      storage.dataSize = storage.elementCount * storage.elementSize;
      if (layout.elementStringCount != 0 &&
          storage.elementCount > UINT64_MAX / layout.elementStringCount)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t strings = storage.elementCount * layout.elementStringCount;
      if (strings > (UINT64_MAX - storage.dataSize) / 8 ||
          storage.dataSize + strings * 8 > SIZE_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t capacity = storage.dataSize + strings * 8;
      storage.data.resize(static_cast<size_t>(capacity));

      if (storage.dynamic) {
        if (storage.elementCount != 0) {
          storage.flatValue.resize(static_cast<size_t>(storage.planeSize));
          if (layout.fourState)
            storage.flatUnknown.resize(static_cast<size_t>(storage.planeSize));
          if (dpiEntries[index].direction != 1) {
            talos_rt_status status = talos_rt_v1_container_export_fixed(
                storage.container, storage.flatValue.data(),
                layout.fourState ? storage.flatUnknown.data() : nullptr,
                storage.planeSize, storage.totalWidth, layout.fourState,
                layout.elementWidth, storage.elementCount);
            if (status != TALOS_RT_OK)
              return status;
          }
          talos_rt_status status = designBytecodeDpiOpenAggregatePack(
              storage.flatValue.data(),
              layout.fourState ? storage.flatUnknown.data() : nullptr,
              storage.planeSize, storage.totalWidth, layout.fourState,
              layout.elementWidth, storage.elementCount, 0, nullptr, 0,
              storage.data.data(), storage.dataSize, capacity,
              layout.elementCSize, layout.elementStringCount,
              layout.elementPlan.data(), layout.elementPlan.size());
          if (status != TALOS_RT_OK)
            return status;
        }
      } else if (dpiEntries[index].direction != 1) {
        uint8_t *address = frame.data + registerLayout.offset;
        uint64_t *unknown =
            layout.fourState
                ? reinterpret_cast<uint64_t *>(address + storage.planeSize)
                : nullptr;
        talos_rt_status status = designBytecodeDpiOpenAggregatePack(
            address, unknown, storage.planeSize, storage.totalWidth,
            layout.fourState, layout.elementWidth, storage.elementCount, 0,
            layout.sourceRanges.data(),
            static_cast<uint32_t>(layout.sourceRanges.size() / 2),
            storage.data.data(), storage.dataSize, capacity,
            layout.elementCSize, layout.elementStringCount,
            layout.elementPlan.data(), layout.elementPlan.size());
        if (status != TALOS_RT_OK)
          return status;
      }

      uint64_t dimensionCount = layout.ranges.size() / 2;
      if (storage.dynamic)
        dimensionCount = 1;
      storage.dimensions.resize(static_cast<size_t>(dimensionCount));
      uint64_t stride = storage.elementSize;
      for (uint64_t dimension = dimensionCount; dimension-- != 0;) {
        int64_t left = storage.dynamic ? 0 : layout.ranges[dimension * 2];
        int64_t right =
            storage.dynamic
                ? (storage.elementCount == 0
                       ? -1
                       : static_cast<int64_t>(storage.elementCount - 1))
                : layout.ranges[dimension * 2 + 1];
        if (left < INT32_MIN || left > INT32_MAX || right < INT32_MIN ||
            right > INT32_MAX)
          return TALOS_RT_INVALID_BYTECODE;
        storage.dimensions[dimension] = {
            static_cast<int32_t>(left), static_cast<int32_t>(right), stride,
            storage.dynamic
                ? TALOS_RT_DPI_DIMENSION_RUNTIME |
                      (storage.elementCount == 0 ? TALOS_RT_DPI_DIMENSION_EMPTY
                                                 : 0)
                : 0,
            0};
        uint64_t extent = storage.dynamic
                              ? storage.elementCount
                              : static_cast<uint64_t>(std::max(left, right) -
                                                      std::min(left, right)) +
                                    1;
        if (dimension != 0 && extent != 0 && stride > UINT64_MAX / extent)
          return TALOS_RT_INVALID_BYTECODE;
        stride *= extent;
      }
      bool packed = layout.elementKind <= 7;
      bool cLayout = true;
      uint32_t flags =
          (dpiEntries[index].direction != 0 ? TALOS_RT_DPI_OPEN_ARRAY_WRITABLE
                                            : 0) |
          (cLayout ? TALOS_RT_DPI_OPEN_ARRAY_C_LAYOUT : 0) |
          (packed ? TALOS_RT_DPI_OPEN_ARRAY_PACKED : 0) |
          (layout.elementKind == 1 || layout.elementKind == 7
               ? TALOS_RT_DPI_OPEN_ARRAY_FOUR_STATE
               : 0) |
          (storage.dynamic && storage.elementCount == 0
               ? TALOS_RT_DPI_OPEN_ARRAY_EMPTY
               : 0);
      storage.descriptor = {
          TALOS_RT_DPI_OPEN_ARRAY_MAGIC,
          flags,
          static_cast<uint32_t>(dimensionCount),
          layout.elementWidth,
          static_cast<int32_t>(layout.packedLeft),
          static_cast<int32_t>(layout.packedRight),
          storage.elementSize,
          storage.data.empty() ? nullptr : storage.data.data(),
          storage.dataSize,
          storage.dimensions.empty() ? nullptr : storage.dimensions.data(),
          0};
      return TALOS_RT_OK;
    };
    auto prepareAggregateInput = [&](uint32_t index,
                                     Layout registerLayout) -> talos_rt_status {
      const DPIAggregateLayout &layout = *dpiAggregateLayouts[index];
      uint64_t capacity = layout.cSize + layout.stringCount * uint64_t{8};
      if (capacity > SIZE_MAX)
        return TALOS_RT_INVALID_BYTECODE;
      dpiAggregateInputs[index].emplace();
      DPIAggregateStorage &storage = *dpiAggregateInputs[index];
      storage.data.resize(static_cast<size_t>(capacity));
      if (dpiEntries[index].direction == 1)
        return TALOS_RT_OK;
      uint64_t planeSize = limbCount(registerLayout.width) * uint64_t{8};
      uint8_t *address = frame.data + registerLayout.offset;
      const void *unknown =
          (dpiEntries[index].flags & 1) != 0 ? address + planeSize : nullptr;
      return designBytecodeDpiAggregatePack(
          address, unknown, planeSize, dpiEntries[index].width,
          dpiEntries[index].flags & 1, storage.data.data(), layout.cSize,
          capacity, layout.plan.data(), layout.plan.size());
    };
    for (uint32_t index = 0; index != inputCount; ++index) {
      Layout layout =
          layoutAt(image, frame.function, inputRegister(index + firstInput));
      if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT &&
          dpiEntries[index].kind == 12) {
        talos_rt_status status = prepareOpenInput(index, layout);
        if (status != TALOS_RT_OK)
          return status;
        auto *descriptor = &dpiOpenInputs[index]->descriptor;
        inputs.push_back({TALOS_RT_DBREG_OPEN_ARRAY, 0, 0, 64,
                          reinterpret_cast<uint64_t *>(descriptor), nullptr,
                          1});
        continue;
      }
      if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT &&
          dpiEntries[index].kind == 13) {
        talos_rt_status status = prepareAggregateInput(index, layout);
        if (status != TALOS_RT_OK)
          return status;
        inputs.push_back({TALOS_RT_DBREG_AGGREGATE, 0, 0, 64,
                          reinterpret_cast<uint64_t *>(
                              dpiAggregateInputs[index]->data.data()),
                          nullptr, 1});
        continue;
      }
      auto [width, limbs, value, unknown] =
          describe(layout, frame.data + layout.offset);
      uint8_t flags = signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT
                          ? dpiInputFlags[index]
                          : layout.flags;
      inputs.push_back({layout.kind, flags, 0, width, value, unknown, limbs});
    }
    if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT) {
      uint64_t outputCursor = 0;
      bool task = (importSite.flags & TALOS_RT_IMPORT_TASK) != 0;
      if (!task && dataOutputCount != 0 &&
          dpiEntries[inputCount].direction == 3)
        outputCursor = 1;
      for (uint32_t input = 0; input != inputCount; ++input) {
        if (dpiEntries[input].direction == 0)
          continue;
        if (outputCursor >= dataOutputCount)
          return TALOS_RT_INVALID_BYTECODE;
        if (dpiEntries[input].kind == 12)
          dpiOpenOutputSources[outputCursor] = input;
        if (dpiEntries[input].kind == 13)
          dpiAggregateOutputSources[outputCursor] = input;
        ++outputCursor;
      }
    }
    for (uint32_t index = 0; index != dataOutputCount; ++index) {
      Layout layout = layoutAt(image, frame.function, outputRegister(index));
      if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT &&
          dpiEntries[inputCount + index].kind == 12) {
        int64_t source = dpiOpenOutputSources[index];
        if (source < 0 || !dpiOpenInputs[static_cast<size_t>(source)])
          return TALOS_RT_INVALID_BYTECODE;
        auto *descriptor =
            &dpiOpenInputs[static_cast<size_t>(source)]->descriptor;
        outputs.push_back({TALOS_RT_DBREG_OPEN_ARRAY, 0, 0, 64,
                           reinterpret_cast<uint64_t *>(descriptor), nullptr,
                           1});
        continue;
      }
      if (signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT &&
          dpiEntries[inputCount + index].kind == 13) {
        int64_t source = dpiAggregateOutputSources[index];
        if (source < 0 || !dpiAggregateInputs[static_cast<size_t>(source)])
          return TALOS_RT_INVALID_BYTECODE;
        outputs.push_back(
            {TALOS_RT_DBREG_AGGREGATE, 0, 0, 64,
             reinterpret_cast<uint64_t *>(
                 dpiAggregateInputs[static_cast<size_t>(source)]->data.data()),
             nullptr, 1});
        continue;
      }
      uint8_t *address = frame.data + layout.offset;
      auto [width, limbs, value, unknown] = describe(layout, address);
      uint8_t flags = signature.id == TALOS_RT_INTRINSIC_V1_DPI_IMPORT
                          ? dpiOutputFlags[index]
                          : layout.flags;
      outputs.push_back({layout.kind, flags, 0, width, value, unknown, limbs});
    }
    talos_rt_status importStatus =
        (importSite.flags & TALOS_RT_IMPORT_CONTEXT) != 0
            ? talos_rt_v1_import_call(context, &importSite, inputs.data(),
                                      inputCount, outputs.data(),
                                      dataOutputCount)
            : talos_rt_v1_import_call_noncontext(
                  context, &importSite, inputs.data(), inputCount,
                  outputs.data(), dataOutputCount);
    if (signature.id != TALOS_RT_INTRINSIC_V1_DPI_IMPORT)
      return importStatus;
    if (importStatus == TALOS_RT_OK) {
      for (uint32_t index = 0; index != dataOutputCount; ++index) {
        int64_t aggregateSource = dpiAggregateOutputSources[index];
        if (aggregateSource >= 0) {
          size_t sourceIndex = static_cast<size_t>(aggregateSource);
          DPIAggregateStorage &storage = *dpiAggregateInputs[sourceIndex];
          const DPIAggregateLayout &aggregate =
              *dpiAggregateLayouts[sourceIndex];
          Layout output =
              layoutAt(image, frame.function, outputRegister(index));
          uint64_t planeSize = limbCount(output.width) * uint64_t{8};
          uint8_t *address = frame.data + output.offset;
          void *unknown = (dpiEntries[inputCount + index].flags & 1) != 0
                              ? address + planeSize
                              : nullptr;
          talos_rt_status status = designBytecodeDpiAggregateUnpack(
              context, storage.data.data(), aggregate.cSize,
              aggregate.plan.data(), aggregate.plan.size(), address, unknown,
              planeSize, dpiEntries[inputCount + index].width,
              dpiEntries[inputCount + index].flags & 1);
          if (status != TALOS_RT_OK)
            return status;
          continue;
        }
        int64_t source = dpiOpenOutputSources[index];
        if (source < 0)
          continue;
        DPIOpenStorage &storage = *dpiOpenInputs[static_cast<size_t>(source)];
        const DPIOpenLayout &open =
            *dpiOpenLayouts[static_cast<size_t>(source)];
        Layout output = layoutAt(image, frame.function, outputRegister(index));
        if (open.storage == 2) {
          Layout input = layoutAt(
              image, frame.function,
              inputRegister(static_cast<uint32_t>(source) + firstInput));
          uint64_t rootPlaneSize = limbCount(input.width) * uint64_t{8};
          uint8_t *inputAddress = frame.data + input.offset;
          talos_rt_dpi_open_array_storage_v1 recursive{
              storage.descriptor, storage.recursiveAllocation.get()};
          talos_rt_status status = designBytecodeDpiOpenFinishRecursive(
              TALOS_RT_OK, context, &recursive, inputAddress,
              open.transportFourState ? inputAddress + rootPlaneSize : nullptr,
              rootPlaneSize, open.transportWidth, open.transportFourState,
              open.elementWidth, open.fourState, open.elementCSize,
              open.elementPlan.data(), open.elementPlan.size(),
              open.shapePlan.data(),
              static_cast<uint32_t>(open.ranges.size() / 2));
          if (status != TALOS_RT_OK || input.size != output.size)
            return status != TALOS_RT_OK ? status : TALOS_RT_INVALID_BYTECODE;
          std::memcpy(frame.data + output.offset, inputAddress, input.size);
          continue;
        }
        if (storage.dynamic) {
          if (!writeManaged(outputRegister(index), storage.container))
            return TALOS_RT_INVALID_BYTECODE;
          if (storage.elementCount == 0)
            continue;
          talos_rt_status status = designBytecodeDpiOpenAggregateUnpack(
              context, storage.data.data(), storage.dataSize, open.elementCSize,
              open.elementPlan.data(), open.elementPlan.size(),
              storage.elementCount, 0, nullptr, 0, storage.flatValue.data(),
              open.fourState ? storage.flatUnknown.data() : nullptr,
              storage.planeSize, storage.totalWidth, open.fourState,
              open.elementWidth);
          if (status != TALOS_RT_OK)
            return status;
          void *aggregateRoots = nullptr;
          if (open.elementStringCount != 0) {
            status = designBytecodeDpiOpenAggregateRootsPush(
                context, storage.flatValue.data(), storage.planeSize,
                storage.totalWidth, open.elementWidth, storage.elementCount, 0,
                nullptr, 0, open.elementCSize, open.elementPlan.data(),
                open.elementPlan.size(), &aggregateRoots);
            if (status != TALOS_RT_OK)
              return status;
          }
          talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
          if (!lane) {
            if (aggregateRoots)
              (void)designBytecodeDpiAggregateRootsPop(context, aggregateRoots);
            return TALOS_RT_INVALID_LIFECYCLE;
          }
          status = talos_rt_v1_container_import_fixed(
              lane, storage.container, storage.flatValue.data(),
              open.fourState ? storage.flatUnknown.data() : nullptr,
              storage.planeSize, storage.totalWidth, open.fourState,
              open.elementWidth, storage.elementCount);
          talos_rt_status popStatus =
              designBytecodeDpiAggregateRootsPop(context, aggregateRoots);
          if (status != TALOS_RT_OK)
            return status;
          if (popStatus != TALOS_RT_OK)
            return popStatus;
          continue;
        }
        uint8_t *address = frame.data + output.offset;
        talos_rt_status status = designBytecodeDpiOpenAggregateUnpack(
            context, storage.data.data(), storage.dataSize, open.elementCSize,
            open.elementPlan.data(), open.elementPlan.size(),
            storage.elementCount, 0, open.sourceRanges.data(),
            static_cast<uint32_t>(open.sourceRanges.size() / 2), address,
            open.fourState ? address + storage.planeSize : nullptr,
            storage.planeSize, storage.totalWidth, open.fourState,
            open.elementWidth);
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    Layout statusLayout =
        layoutAt(image, frame.function, outputRegister(dataOutputCount));
    uint8_t *statusAddress = frame.data + statusLayout.offset;
    std::memset(statusAddress, 0, statusLayout.size);
    uint64_t statusBits = static_cast<uint32_t>(importStatus);
    std::memcpy(statusAddress, &statusBits, sizeof(statusBits));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_FORMAT:
  case TALOS_RT_INTRINSIC_V1_DISPLAY: {
    bool stringOutput = signature.id == TALOS_RT_INTRINSIC_V1_FORMAT;
    auto metadata = bytes(0);
    auto descriptor = stringOutput ? std::optional<uint64_t>(0) : scalar(1);
    if (!metadata || !descriptor || *descriptor > UINT32_MAX ||
        metadata->size < 44 || read32(metadata->data) != 1)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t newline = read32(metadata->data + 4);
    uint32_t radix = read32(metadata->data + 8);
    uint32_t itemCount = read32(metadata->data + 12);
    uint64_t scopeSize = read64(metadata->data + 16);
    uint64_t librarySize = read64(metadata->data + 24);
    uint64_t multiplier = read64(metadata->data + 32);
    int32_t precision = static_cast<int32_t>(read32(metadata->data + 40));
    uint64_t flagsSize = uint64_t{itemCount} * 4;
    if (newline > 1 ||
        (radix != TALOS_RT_RADIX_BINARY && radix != TALOS_RT_RADIX_OCTAL &&
         radix != TALOS_RT_RADIX_DECIMAL && radix != TALOS_RT_RADIX_HEX) ||
        multiplier == 0 || flagsSize > metadata->size - 44 ||
        scopeSize > metadata->size - 44 - flagsSize ||
        librarySize > metadata->size - 44 - flagsSize - scopeSize)
      return TALOS_RT_INVALID_BYTECODE;
    const uint8_t *flags = metadata->data + 44;
    const char *scope = reinterpret_cast<const char *>(flags + flagsSize);
    const char *library = scope + scopeSize;
    uint32_t physical = stringOutput ? 1 : 2;
    std::vector<Logic> values;
    values.reserve(site.inputCount - physical);
    std::vector<double> realValues;
    realValues.reserve(itemCount);
    std::vector<talos_rt_arg_v1> arguments;
    arguments.reserve(itemCount);
    std::vector<talos_rt_enum_arg_v1> enumArguments;
    enumArguments.reserve(itemCount);
    std::vector<talos_rt_net_arg_v1> netArguments;
    netArguments.reserve(itemCount);
    std::vector<talos_rt_raw_aggregate_arg_v1> rawAggregateArguments;
    rawAggregateArguments.reserve(itemCount);
    for (uint32_t index = 0; index != itemCount; ++index) {
      uint32_t itemFlags = read32(flags + uint64_t{index} * 4);
      if ((itemFlags & ~uint32_t{TALOS_RT_OUTPUT_ITEM_ALL}) != 0 ||
          ((itemFlags & TALOS_RT_OUTPUT_ITEM_REAL) != 0 &&
           (itemFlags &
            (TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_OMITTED)) != 0))
        return TALOS_RT_INVALID_BYTECODE;
      if ((itemFlags & TALOS_RT_OUTPUT_ITEM_OMITTED) != 0) {
        arguments.push_back({TALOS_RT_ARG_EMPTY, 0, 0, nullptr, nullptr});
        continue;
      }
      if (physical >= site.inputCount)
        return TALOS_RT_INVALID_BYTECODE;
      uint32_t reg = inputRegister(physical++);
      Layout layout = layoutAt(image, frame.function, reg);
      if ((itemFlags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0 &&
          (itemFlags &
           (TALOS_RT_OUTPUT_ITEM_NET | TALOS_RT_OUTPUT_ITEM_CONTAINER)) == 0) {
        if (itemFlags != TALOS_RT_OUTPUT_ITEM_ENUM &&
            itemFlags !=
                (TALOS_RT_OUTPUT_ITEM_ENUM | TALOS_RT_OUTPUT_ITEM_SIGNED))
          return TALOS_RT_INVALID_BYTECODE;
        if (physical >= site.inputCount ||
            (layout.kind != TALOS_RT_DBREG_BITS &&
             layout.kind != TALOS_RT_DBREG_LOGIC))
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t nameReg = inputRegister(physical++);
        Layout nameLayout = layoutAt(image, frame.function, nameReg);
        if (nameLayout.kind != TALOS_RT_DBREG_STRING || nameLayout.size != 8)
          return TALOS_RT_INVALID_BYTECODE;
        values.push_back(readLogic(frame.data, layout));
        Logic &value = values.back();
        talos_rt_string_v1 name = 0;
        std::memcpy(&name, frame.data + nameLayout.offset, sizeof(name));
        enumArguments.push_back(
            {value.width,
             static_cast<uint32_t>((itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED)
                                       ? TALOS_RT_ARG_SIGNED
                                       : 0),
             0, value.value.data(),
             value.fourState ? value.unknown.data() : nullptr, name});
        arguments.push_back(
            {TALOS_RT_ARG_ENUM,
             static_cast<talos_rt_arg_flags>(
                 (itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED) ? TALOS_RT_ARG_SIGNED
                                                           : 0),
             0, &enumArguments.back(), nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_NET) != 0) {
        if ((itemFlags &
             ~(TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_ENUM)) !=
            TALOS_RT_OUTPUT_ITEM_NET)
          return TALOS_RT_INVALID_BYTECODE;
        talos_rt_string_v1 name = 0;
        if ((itemFlags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0) {
          if (physical >= site.inputCount)
            return TALOS_RT_INVALID_BYTECODE;
          Layout nameLayout =
              layoutAt(image, frame.function, inputRegister(physical++));
          if (nameLayout.kind != TALOS_RT_DBREG_STRING || nameLayout.size != 8)
            return TALOS_RT_INVALID_BYTECODE;
          std::memcpy(&name, frame.data + nameLayout.offset, sizeof(name));
        }
        if (physical >= site.inputCount ||
            (layout.kind != TALOS_RT_DBREG_BITS &&
             layout.kind != TALOS_RT_DBREG_LOGIC))
          return TALOS_RT_INVALID_BYTECODE;
        uint32_t handleReg = inputRegister(physical++);
        Layout handleLayout = layoutAt(image, frame.function, handleReg);
        if (handleLayout.kind != TALOS_RT_DBREG_HANDLE)
          return TALOS_RT_INVALID_BYTECODE;
        uint64_t stable = UINT64_MAX;
        if (!encodeCanonicalHandle(frame.data + handleLayout.offset, stable))
          return TALOS_RT_INVALID_HANDLE;
        values.push_back(readLogic(frame.data, layout));
        Logic &value = values.back();
        netArguments.push_back(
            {value.width,
             static_cast<uint32_t>((itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED)
                                       ? TALOS_RT_ARG_SIGNED
                                       : 0),
             context->nativeSchedulePlan && !context->nativeScheduleDeoptimized
                 ? 1u
                 : 0u,
             value.value.data(),
             value.fourState ? value.unknown.data() : nullptr, stable, name});
        arguments.push_back(
            {TALOS_RT_ARG_NET,
             static_cast<talos_rt_arg_flags>(
                 (itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED) ? TALOS_RT_ARG_SIGNED
                                                           : 0),
             0, &netArguments.back(), nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE) != 0) {
        if (itemFlags != TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE ||
            physical + 1 >= site.inputCount)
          return TALOS_RT_INVALID_BYTECODE;
        talos_rt_string_v1 strings[3] = {};
        Layout stringLayouts[3] = {
            layout, layoutAt(image, frame.function, inputRegister(physical++)),
            layoutAt(image, frame.function, inputRegister(physical++))};
        for (unsigned ordinal = 0; ordinal != 3; ++ordinal) {
          if (stringLayouts[ordinal].kind != TALOS_RT_DBREG_STRING ||
              stringLayouts[ordinal].size != sizeof(talos_rt_string_v1))
            return TALOS_RT_INVALID_BYTECODE;
          std::memcpy(&strings[ordinal],
                      frame.data + stringLayouts[ordinal].offset,
                      sizeof(strings[ordinal]));
        }
        rawAggregateArguments.push_back({strings[0], strings[1], strings[2]});
        arguments.push_back({TALOS_RT_ARG_RAW_AGGREGATE, 0, 0,
                             &rawAggregateArguments.back(), nullptr});
      } else if (layout.kind == TALOS_RT_DBREG_BYTES) {
        auto value = readByteSpan(image, frame, reg);
        if (!value || (itemFlags != 0 &&
                       itemFlags != TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT))
          return TALOS_RT_INVALID_BYTECODE;
        arguments.push_back(
            {TALOS_RT_ARG_STRING,
             static_cast<talos_rt_arg_flags>(
                 TALOS_RT_ARG_FORMAT_STRING |
                 ((itemFlags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT)
                      ? TALOS_RT_ARG_DESIGNATED_FORMAT
                      : 0)),
             value->size, value->data, nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_STRING) != 0) {
        if (layout.kind != TALOS_RT_DBREG_STRING || layout.size != 8 ||
            (itemFlags != TALOS_RT_OUTPUT_ITEM_STRING &&
             itemFlags != (TALOS_RT_OUTPUT_ITEM_STRING |
                           TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) &&
             itemFlags != (TALOS_RT_OUTPUT_ITEM_STRING |
                           TALOS_RT_OUTPUT_ITEM_STRING_LITERAL) &&
             itemFlags !=
                 (TALOS_RT_OUTPUT_ITEM_STRING | TALOS_RT_OUTPUT_ITEM_PATTERN)))
          return TALOS_RT_INVALID_BYTECODE;
        arguments.push_back(
            {TALOS_RT_ARG_MANAGED_STRING,
             static_cast<talos_rt_arg_flags>(
                 (itemFlags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT)
                     ? TALOS_RT_ARG_FORMAT_STRING |
                           TALOS_RT_ARG_DESIGNATED_FORMAT
                 : (itemFlags & TALOS_RT_OUTPUT_ITEM_STRING_LITERAL)
                     ? TALOS_RT_ARG_STRING_LITERAL
                 : (itemFlags & TALOS_RT_OUTPUT_ITEM_PATTERN)
                     ? TALOS_RT_ARG_PATTERN
                     : 0),
             0, frame.data + layout.offset, nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_CONTAINER) != 0) {
        if (layout.kind != TALOS_RT_DBREG_MANAGED || layout.size != 8 ||
            (itemFlags &
             ~(TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_PATTERN |
               TALOS_RT_OUTPUT_ITEM_ENUM)) != TALOS_RT_OUTPUT_ITEM_CONTAINER)
          return TALOS_RT_INVALID_BYTECODE;
        const uint64_t *name = nullptr;
        if ((itemFlags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0) {
          if (physical >= site.inputCount)
            return TALOS_RT_INVALID_BYTECODE;
          Layout nameLayout =
              layoutAt(image, frame.function, inputRegister(physical++));
          if (nameLayout.kind != TALOS_RT_DBREG_STRING || nameLayout.size != 8)
            return TALOS_RT_INVALID_BYTECODE;
          name = reinterpret_cast<const uint64_t *>(frame.data +
                                                    nameLayout.offset);
        }
        talos_rt_arg_flags containerFlags = 0;
        if ((itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0)
          containerFlags |= TALOS_RT_ARG_SIGNED;
        if ((itemFlags & TALOS_RT_OUTPUT_ITEM_PATTERN) != 0)
          containerFlags |= TALOS_RT_ARG_PATTERN;
        arguments.push_back({TALOS_RT_ARG_MANAGED_CONTAINER, containerFlags, 0,
                             frame.data + layout.offset, name});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_CLASS) != 0) {
        if (layout.kind != TALOS_RT_DBREG_MANAGED || layout.size != 8 ||
            itemFlags != TALOS_RT_OUTPUT_ITEM_CLASS)
          return TALOS_RT_INVALID_BYTECODE;
        arguments.push_back({TALOS_RT_ARG_MANAGED_OBJECT, 0, 0,
                             frame.data + layout.offset, nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE) != 0) {
        if (itemFlags != TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE ||
            layout.kind != TALOS_RT_DBREG_BITS || layout.width != 64 ||
            layout.size != 8)
          return TALOS_RT_INVALID_BYTECODE;
        arguments.push_back({TALOS_RT_ARG_VIRTUAL_INTERFACE, 0, 0,
                             frame.data + layout.offset, nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_PROCESS) != 0) {
        if (itemFlags != TALOS_RT_OUTPUT_ITEM_PROCESS ||
            layout.kind != TALOS_RT_DBREG_BITS || layout.width != 64 ||
            layout.size != 8)
          return TALOS_RT_INVALID_BYTECODE;
        arguments.push_back(
            {TALOS_RT_ARG_PROCESS, 0, 0, frame.data + layout.offset, nullptr});
      } else if ((itemFlags & TALOS_RT_OUTPUT_ITEM_REAL) != 0) {
        if (itemFlags != TALOS_RT_OUTPUT_ITEM_REAL &&
            itemFlags !=
                (TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_REAL_TIME))
          return TALOS_RT_INVALID_BYTECODE;
        if (layout.kind != TALOS_RT_DBREG_REAL32 &&
            layout.kind != TALOS_RT_DBREG_REAL64)
          return TALOS_RT_INVALID_BYTECODE;
        double real = 0.0;
        if (layout.kind == TALOS_RT_DBREG_REAL32) {
          float value = 0.0f;
          std::memcpy(&value, frame.data + layout.offset, sizeof(value));
          real = value;
        } else {
          std::memcpy(&real, frame.data + layout.offset, sizeof(real));
        }
        realValues.push_back(real);
        arguments.push_back({TALOS_RT_ARG_REAL,
                             static_cast<talos_rt_arg_flags>(
                                 (itemFlags & TALOS_RT_OUTPUT_ITEM_REAL_TIME)
                                     ? TALOS_RT_ARG_REAL_TIME
                                     : 0),
                             0, &realValues.back(), nullptr});
      } else {
        if (itemFlags != 0 && itemFlags != TALOS_RT_OUTPUT_ITEM_SIGNED)
          return TALOS_RT_INVALID_BYTECODE;
        values.push_back(readLogic(frame.data, layout));
        Logic &value = values.back();
        arguments.push_back(
            {TALOS_RT_ARG_LOGIC,
             static_cast<talos_rt_arg_flags>(
                 (itemFlags & TALOS_RT_OUTPUT_ITEM_SIGNED) ? TALOS_RT_ARG_SIGNED
                                                           : 0),
             value.width, value.value.data(),
             value.fourState ? value.unknown.data() : nullptr});
      }
    }
    if (physical != site.inputCount)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_format_env_v1 environment{scope,       scopeSize, library,
                                       librarySize, 0,         precision,
                                       nullptr,     0,         multiplier};
    if (!stringOutput)
      return talos_rt_v1_display(context, static_cast<uint32_t>(*descriptor),
                                 newline, static_cast<talos_rt_radix>(radix),
                                 arguments.data(), arguments.size(),
                                 &environment);
    talos_rt_string_v1 result = 0;
    talos_rt_status status = talos_rt_v1_string_output_format(
        context, static_cast<talos_rt_radix>(radix), arguments.data(),
        arguments.size(), &environment, &result);
    if (status != TALOS_RT_OK)
      return status;
    return writeString(outputRegister(0), result) ? TALOS_RT_OK
                                                  : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_FINISH:
  case TALOS_RT_INTRINSIC_V1_STOP:
  case TALOS_RT_INTRINSIC_V1_FATAL: {
    auto verbosity = scalar(0);
    if (!verbosity || *verbosity > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (signature.id == TALOS_RT_INTRINSIC_V1_FINISH)
      return talos_rt_v1_scheduler_finish(context,
                                          static_cast<uint32_t>(*verbosity));
    if (signature.id == TALOS_RT_INTRINSIC_V1_STOP)
      return talos_rt_v1_scheduler_stop(context,
                                        static_cast<uint32_t>(*verbosity));
    return talos_rt_v1_scheduler_fatal(context,
                                       static_cast<uint32_t>(*verbosity));
  }
  case TALOS_RT_INTRINSIC_V1_ERROR:
    return talos_rt_v1_scheduler_error(context);
  case TALOS_RT_INTRINSIC_V1_PROGRAM_EXIT:
    return talos_rt_v1_scheduler_program_exit(context);
  case TALOS_RT_INTRINSIC_V1_TERMINATION_REQUESTED:
    return sentinel(0, talos_rt_v1_scheduler_termination_requested(context));
  case TALOS_RT_INTRINSIC_V1_PROGRAM_OWNED:
    return sentinel(0, talos_rt_v1_scheduler_program_owned(context));
  case TALOS_RT_INTRINSIC_V1_NET_COUNT_DRIVERS: {
    Layout net = layoutAt(image, frame.function, inputRegister(0));
    if (net.kind != TALOS_RT_DBREG_HANDLE)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t stable = UINT64_MAX;
    if (!encodeCanonicalHandle(frame.data + net.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    uint32_t forced = 0, total = 0, zero = 0, one = 0, unknown = 0;
    talos_rt_status query = talos_rt_count_design_drivers(
        context, stable, &forced, &total, &zero, &one, &unknown, false);
    if (query != TALOS_RT_OK)
      return query;
    const uint32_t values[] = {forced, total, zero, one, unknown};
    for (uint32_t index = 0; index != 5; ++index) {
      uint32_t value = values[index];
      talos_rt_status written = sentinel(index, value);
      if (written != TALOS_RT_OK)
        return written;
    }
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_PASS_SWITCH_CONTROL: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Logic control = readLogic(frame.data, input);
    if (control.width != 1 || control.value.empty())
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t value = static_cast<uint32_t>(control.value[0] & 1);
    uint32_t unknown = control.fourState && !control.unknown.empty()
                           ? static_cast<uint32_t>(control.unknown[0] & 1)
                           : 0;
    return talos_rt_v1_pass_switch_control(context, signature.flags, value,
                                           unknown);
  }
  case TALOS_RT_INTRINSIC_V1_MOS_ATTACH_DELAY_SOURCE: {
    Layout source = layoutAt(image, frame.function, inputRegister(0));
    auto width = scalar(1), flags = scalar(2);
    auto scale = scalar(3), quantum = scalar(4);
    uint64_t stable;
    if (!width || *width > UINT32_MAX || !flags || *flags > UINT32_MAX ||
        !scale || !quantum || source.kind != TALOS_RT_DBREG_HANDLE ||
        !encodeCanonicalHandle(frame.data + source.offset, stable))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_mos_attach_delay_source(
        context, signature.flags, stable, *width, *flags, *scale, *quantum);
  }
  case TALOS_RT_INTRINSIC_V1_MOS_ATTACH_DELAY_EVALUATOR: {
    auto codeUnit = scalar(0);
    if (!codeUnit)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_mos_attach_delay_evaluator(context, signature.flags,
                                                 *codeUnit);
  }
  case TALOS_RT_INTRINSIC_V1_NET_ATTACH_DELAY_EVALUATOR: {
    Layout net = layoutAt(image, frame.function, inputRegister(0));
    auto codeUnit = scalar(1);
    uint64_t stable = UINT64_MAX;
    if (net.kind != TALOS_RT_DBREG_HANDLE || !codeUnit ||
        !encodeCanonicalHandle(frame.data + net.offset, stable))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_net_attach_delay_evaluator(context, stable, *codeUnit);
  }
  case TALOS_RT_INTRINSIC_V1_PASS_SWITCH_CONTROL_DELAYED: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Logic control = readLogic(frame.data, input);
    auto turnOn = scalar(1);
    auto turnOff = scalar(2);
    auto unknownDelay = scalar(3);
    if (control.width != 1 || control.value.empty() || !turnOn || !turnOff ||
        !unknownDelay)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t value = static_cast<uint32_t>(control.value[0] & 1);
    uint32_t unknown = control.fourState && !control.unknown.empty()
                           ? static_cast<uint32_t>(control.unknown[0] & 1)
                           : 0;
    return talos_rt_v1_pass_switch_control_delayed(context, signature.flags,
                                                   value, unknown, *turnOn,
                                                   *turnOff, *unknownDelay);
  }
  case TALOS_RT_INTRINSIC_V1_MOS_DRIVE_DELAYED: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Logic control = readLogic(frame.data, input);
    auto rise = scalar(1);
    auto fall = scalar(2);
    auto turnoff = scalar(3);
    if (control.width != 1 || control.value.empty() || !rise || !fall ||
        !turnoff)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t value = static_cast<uint32_t>(control.value[0] & 1);
    uint32_t unknown = control.fourState && !control.unknown.empty()
                           ? static_cast<uint32_t>(control.unknown[0] & 1)
                           : 0;
    return talos_rt_v1_mos_drive_delayed(context, signature.flags, value,
                                         unknown, *rise, *fall, *turnoff);
  }
  case TALOS_RT_INTRINSIC_V1_TIME_NOW:
    return sentinel(0, talos_rt_v1_scheduler_time(context));
  case TALOS_RT_INTRINSIC_V1_SCHEDULER_COHORT:
    return sentinel(0, talos_rt_v1_scheduler_cohort(context));
  case TALOS_RT_INTRINSIC_V1_SAMPLED_READ: {
    Layout source = layoutAt(image, frame.function, inputRegister(0));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (source.kind != TALOS_RT_DBREG_HANDLE)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t stable = UINT64_MAX;
    if (!encodeCanonicalHandle(frame.data + source.offset, stable))
      return TALOS_RT_INVALID_HANDLE;
    // Array offsets encode an invalid lane at the end of the array and clip
    // its bytecode view to an empty interval. Canonical handles do not carry
    // that interval: preserve the invalid selection before crossing the ABI,
    // rather than reading the following object or reporting a missing handle.
    int64_t start = 0, end = 0;
    std::memcpy(&start, frame.data + source.offset + 16, sizeof(start));
    std::memcpy(&end, frame.data + source.offset + 24, sizeof(end));
    if (start != kInvalidHandleStart && end <= start)
      stable = UINT64_MAX;
    // IEEE 1800-2023 16.5.1 reads the Preponed value. Real bits, immutable
    // strings, class handles, and container snapshots each fit in one word.
    if (output.kind == TALOS_RT_DBREG_REAL32 ||
        output.kind == TALOS_RT_DBREG_REAL64 ||
        output.kind == TALOS_RT_DBREG_STRING ||
        output.kind == TALOS_RT_DBREG_MANAGED) {
      uint64_t value = 0, unknown = 0;
      uint64_t width = output.kind == TALOS_RT_DBREG_REAL32 ? 32 : 64;
      if (output.size * 8 != width)
        return TALOS_RT_INVALID_BYTECODE;
      talos_rt_status status = talos_rt_v1_sampled_read(
          context, stable, width, reinterpret_cast<uint8_t *>(&value),
          reinterpret_cast<uint8_t *>(&unknown));
      if (status == TALOS_RT_OK)
        std::memcpy(frame.data + output.offset, &value, output.size);
      return status;
    }
    Logic sampled{output.width, output.kind == TALOS_RT_DBREG_LOGIC,
                  LimbVector(limbCount(output.width)),
                  LimbVector(limbCount(output.width))};
    talos_rt_status status = talos_rt_v1_sampled_read(
        context, stable, output.width,
        reinterpret_cast<uint8_t *>(sampled.value.data()),
        reinterpret_cast<uint8_t *>(sampled.unknown.data()));
    if (status == TALOS_RT_OK)
      writeLogic(frame.data, output, sampled);
    return status;
  }
  case TALOS_RT_INTRINSIC_V1_SAMPLED_HISTORY: {
    auto siteID = scalar(0), depth = scalar(1), gate = scalar(2);
    if (!siteID || !depth || !gate || *gate > 1)
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(3));
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    Logic current = readLogic(frame.data, input);
    Logic previous{output.width, output.kind == TALOS_RT_DBREG_LOGIC,
                   LimbVector(limbCount(output.width)),
                   LimbVector(limbCount(output.width))};
    talos_rt_status status = talos_rt_v1_sampled_history(
        context, *siteID, current.width, *depth, current.fourState, *gate,
        reinterpret_cast<const uint8_t *>(current.value.data()),
        current.fourState
            ? reinterpret_cast<const uint8_t *>(current.unknown.data())
            : nullptr,
        reinterpret_cast<uint8_t *>(previous.value.data()),
        reinterpret_cast<uint8_t *>(previous.unknown.data()));
    if (status == TALOS_RT_OK)
      writeLogic(frame.data, output, previous);
    return status;
  }
  case TALOS_RT_INTRINSIC_V1_CLOCKED_SAMPLE_UPDATE: {
    auto siteID = scalar(0), depth = scalar(1), gate = scalar(2);
    if (!siteID || !depth || !gate || *gate > 1)
      return TALOS_RT_INVALID_BYTECODE;
    Layout input = layoutAt(image, frame.function, inputRegister(3));
    Logic current = readLogic(frame.data, input);
    return talos_rt_v1_clocked_sample_update(
        context, *siteID, current.width, *depth, current.fourState, *gate,
        reinterpret_cast<const uint8_t *>(current.value.data()),
        current.fourState
            ? reinterpret_cast<const uint8_t *>(current.unknown.data())
            : nullptr);
  }
  case TALOS_RT_INTRINSIC_V1_CLOCKED_SAMPLE_READ: {
    auto siteID = scalar(0), depth = scalar(1), age = scalar(2);
    if (!siteID || !depth || !age)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    Logic sampled{output.width, output.kind == TALOS_RT_DBREG_LOGIC,
                  LimbVector(limbCount(output.width)),
                  LimbVector(limbCount(output.width))};
    talos_rt_status status = talos_rt_v1_clocked_sample_read(
        context, *siteID, sampled.width, *depth, *age, sampled.fourState,
        reinterpret_cast<uint8_t *>(sampled.value.data()),
        reinterpret_cast<uint8_t *>(sampled.unknown.data()));
    if (status == TALOS_RT_OK)
      writeLogic(frame.data, output, sampled);
    return status;
  }
  case TALOS_RT_INTRINSIC_V1_TIME_TO_REAL: {
    auto ticks = scalar(0);
    auto scale = scalar(1);
    if (!ticks || !scale || *scale == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return writeReal(0,
                     static_cast<double>(*ticks) / static_cast<double>(*scale));
  }
  case TALOS_RT_INTRINSIC_V1_TIME_FROM_REAL: {
    auto value = realInput(0);
    auto scale = scalar(1);
    auto quantum = scalar(2);
    if (!value || !scale || !quantum || *scale == 0 || *quantum == 0 ||
        *scale % *quantum != 0)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0, timing::realDelayTicks(*value, *scale, *quantum));
  }
  case TALOS_RT_INTRINSIC_V1_REAL_FROM_INTEGER: {
    Layout input = layoutAt(image, frame.function, inputRegister(0));
    Logic integer = readLogic(frame.data, input);
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (output.kind == TALOS_RT_DBREG_REAL32) {
      float value = integerToFloat(std::move(integer), signature.flags != 0);
      std::memcpy(frame.data + output.offset, &value, sizeof(value));
      return TALOS_RT_OK;
    }
    return writeReal(0,
                     integerToDouble(std::move(integer), signature.flags != 0));
  }
  case TALOS_RT_INTRINSIC_V1_REAL_TO_INTEGER: {
    auto value = realInput(0);
    if (!value)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    Logic integer = doubleToInteger(*value, output.width);
    writeLogic(frame.data, output, integer);
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_REAL_COMPARE: {
    auto lhs = realInput(0);
    auto rhs = realInput(1);
    if (!lhs || !rhs)
      return TALOS_RT_INVALID_BYTECODE;
    bool result;
    switch (signature.flags) {
    case 0:
      result = *lhs == *rhs;
      break;
    case 1:
      result = *lhs != *rhs;
      break;
    case 2:
      result = *lhs < *rhs;
      break;
    case 3:
      result = *lhs <= *rhs;
      break;
    case 4:
      result = *lhs > *rhs;
      break;
    case 5:
      result = *lhs >= *rhs;
      break;
    default:
      return TALOS_RT_INVALID_BYTECODE;
    }
    return sentinel(0, result ? 1 : 0);
  }
  case TALOS_RT_INTRINSIC_V1_COUNT_BITS: {
    Logic input = readLogic(frame.data,
                            layoutAt(image, frame.function, inputRegister(0)));
    bool selected[4] = {};
    for (uint32_t index = 1; index != site.inputCount; ++index) {
      Logic control = readLogic(
          frame.data, layoutAt(image, frame.function, inputRegister(index)));
      unsigned state = (bit(control.unknown, 0) ? 2u : 0u) |
                       (bit(control.value, 0) ? 1u : 0u);
      selected[state] = true;
    }
    uint32_t count = 0;
    for (size_t index = 0; index != input.value.size(); ++index) {
      uint64_t value = input.value[index];
      uint64_t unknown = input.unknown[index];
      uint64_t known = ~unknown;
      uint64_t matches = 0;
      if (selected[0])
        matches |= ~value & known;
      if (selected[1])
        matches |= value & known;
      if (selected[2])
        matches |= ~value & unknown;
      if (selected[3])
        matches |= value & unknown;
      if (index + 1 == input.value.size())
        matches &= finalMask(input.width);
      while (matches) {
        matches &= matches - 1;
        ++count;
      }
    }
    return sentinel(0, count);
  }
  case TALOS_RT_INTRINSIC_V1_LOGIC_CASE_DIFFERENCE_MASK: {
    Logic lhs = readLogic(frame.data,
                          layoutAt(image, frame.function, inputRegister(0)));
    Logic rhs = readLogic(frame.data,
                          layoutAt(image, frame.function, inputRegister(1)));
    if (lhs.width != rhs.width)
      return TALOS_RT_INVALID_BYTECODE;
    Logic result{lhs.width, false, LimbVector(limbCount(lhs.width)), {}};
    for (size_t index = 0; index != result.value.size(); ++index)
      result.value[index] = (lhs.value[index] ^ rhs.value[index]) |
                            (lhs.unknown[index] ^ rhs.unknown[index]);
    if (!result.value.empty())
      result.value.back() &= finalMask(lhs.width);
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    writeLogic(frame.data, output, result);
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_CLOG2: {
    Logic input = readLogic(frame.data,
                            layoutAt(image, frame.function, inputRegister(0)));
    std::vector<uint64_t> value(input.value.size());
    bool nonzero = false;
    for (size_t index = 0; index != value.size(); ++index) {
      value[index] = input.value[index] & ~input.unknown[index];
      nonzero |= value[index] != 0;
    }
    if (!nonzero)
      return sentinel(0, 0);
    for (size_t index = 0; index != value.size(); ++index) {
      uint64_t previous = value[index];
      --value[index];
      if (previous != 0)
        break;
    }
    uint32_t result = 0;
    for (size_t index = value.size(); index != 0; --index) {
      uint64_t limb = value[index - 1];
      if (limb == 0)
        continue;
      unsigned activeBits = 0;
      while (limb) {
        ++activeBits;
        limb >>= 1;
      }
      result = static_cast<uint32_t>((index - 1) * 64 + activeBits);
      break;
    }
    return sentinel(0, result);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_OPEN_MCD:
  case TALOS_RT_INTRINSIC_V1_FILE_OPEN: {
    auto path = bytes(0);
    auto mode = signature.id == TALOS_RT_INTRINSIC_V1_FILE_OPEN
                    ? bytes(1)
                    : std::optional<ByteSpan>{};
    if (!path || (signature.id == TALOS_RT_INTRINSIC_V1_FILE_OPEN && !mode))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t descriptor = 0;
    talos_rt_status status =
        signature.id == TALOS_RT_INTRINSIC_V1_FILE_OPEN_MCD
            ? talos_rt_v1_file_open_mcd(
                  context, reinterpret_cast<const char *>(path->data),
                  path->size, &descriptor)
            : talos_rt_v1_file_open(
                  context, reinterpret_cast<const char *>(path->data),
                  path->size, reinterpret_cast<const char *>(mode->data),
                  mode->size, &descriptor);
    return sentinel(0, status == TALOS_RT_OK ? descriptor : 0);
  }
  case TALOS_RT_INTRINSIC_V1_SDF_ANNOTATE: {
    talos_rt_string_v1 path = 0, logPath = 0;
    auto table = bytes(2);
    if (!readString(inputRegister(0), path) ||
        !readString(inputRegister(1), logPath) || !table)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_sdf_annotate(
        context, talos_rt_v1_gc_current_lane(context), path, logPath,
        reinterpret_cast<const char *>(table->data), table->size);
  }
  case TALOS_RT_INTRINSIC_V1_SDF_ANNOTATION_LOG: {
    talos_rt_string_v1 path = 0, entries = 0;
    if (!readString(inputRegister(0), path) ||
        !readString(inputRegister(1), entries))
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_sdf_annotation_log(context, path, entries);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_OPEN_STRING_MCD:
  case TALOS_RT_INTRINSIC_V1_FILE_OPEN_STRING: {
    talos_rt_string_v1 path = 0;
    talos_rt_string_v1 mode = 0;
    bool withMode = signature.id == TALOS_RT_INTRINSIC_V1_FILE_OPEN_STRING;
    if (!readString(inputRegister(0), path) ||
        (withMode && !readString(inputRegister(1), mode)))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t descriptor = 0;
    talos_rt_status status =
        withMode
            ? talos_rt_v1_file_open_string(context, path, mode, &descriptor)
            : talos_rt_v1_file_open_string_mcd(context, path, &descriptor);
    return sentinel(0, status == TALOS_RT_OK ? descriptor : 0);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_GETLINE_STRING: {
    auto descriptor = scalar(0);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 string = 0;
    uint32_t count = 0;
    talos_rt_status status = talos_rt_v1_file_getline_string(
        context, lane, static_cast<uint32_t>(*descriptor), &string, &count);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), string))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, count);
  }
  case TALOS_RT_INTRINSIC_V1_TIME_FORMAT: {
    auto units = scalar(0), digits = scalar(1), width = scalar(3);
    auto suffix = bytes(2);
    if (!units || !digits || !width || !suffix)
      return TALOS_RT_INVALID_BYTECODE;
    return talos_rt_v1_time_format(context, static_cast<int32_t>(*units),
                                   static_cast<uint32_t>(*digits),
                                   reinterpret_cast<const char *>(suffix->data),
                                   suffix->size, static_cast<uint32_t>(*width));
  }
  case TALOS_RT_INTRINSIC_V1_TIME_SCAN_SCALE: {
    auto input = realInput(0);
    auto multiplier = scalar(1), precision = scalar(2);
    if (!input || !multiplier || !precision || *multiplier == 0)
      return TALOS_RT_INVALID_BYTECODE;
    return writeReal(
        0, talos_rt_v1_time_scan_scale(context, *input, *multiplier,
                                       static_cast<int32_t>(*precision)));
  }
  case TALOS_RT_INTRINSIC_V1_PLUSARG_TEST: {
    talos_rt_string_v1 name = 0;
    if (!readString(inputRegister(0), name))
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t found = 0;
    talos_rt_status status = talos_rt_v1_plusarg_test(context, name, &found);
    return sentinel(0, status == TALOS_RT_OK ? found : 0);
  }
  case TALOS_RT_INTRINSIC_V1_PLUSARG_VALUE: {
    talos_rt_string_v1 prefix = 0;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), prefix))
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 tail = 0;
    uint32_t found = 0;
    talos_rt_status status =
        talos_rt_v1_plusarg_value(context, lane, prefix, &tail, &found);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), tail))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, found);
  }
  case TALOS_RT_INTRINSIC_V1_PLUSARG_SCAN: {
    talos_rt_string_v1 format = 0;
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!readString(inputRegister(0), format))
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 tail = 0;
    uint32_t conversion = 0;
    uint32_t found = 0;
    talos_rt_status status = talos_rt_v1_plusarg_scan(
        context, lane, format, &tail, &conversion, &found);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), tail))
      return TALOS_RT_INVALID_BYTECODE;
    status = sentinel(1, conversion);
    return status == TALOS_RT_OK ? sentinel(2, found) : status;
  }
  case TALOS_RT_INTRINSIC_V1_PLUSARG_PARSE_LOGIC: {
    talos_rt_string_v1 input = 0;
    auto radix = scalar(1);
    if (!readString(inputRegister(0), input) || !radix)
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (output.kind != TALOS_RT_DBREG_LOGIC || output.width == 0 ||
        output.size % 2 != 0)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t planeSize = output.size / 2;
    // The bytecode register layout rounds each plane up for alignment. Keep
    // those non-value padding bytes deterministic as other logic intrinsics
    // do; the strict parser itself writes exactly ceil(width / 8) bytes.
    std::memset(frame.data + output.offset, 0, output.size);
    return talos_rt_v1_plusarg_parse_logic(
        input, static_cast<uint32_t>(*radix), output.width,
        frame.data + output.offset, planeSize,
        frame.data + output.offset + planeSize, planeSize);
  }
  case TALOS_RT_INTRINSIC_V1_PLUSARG_PARSE_REAL: {
    talos_rt_string_v1 input = 0;
    if (!readString(inputRegister(0), input))
      return TALOS_RT_INVALID_BYTECODE;
    double result = 0.0;
    talos_rt_status status = talos_rt_v1_plusarg_parse_real(input, &result);
    return status == TALOS_RT_OK ? writeReal(0, result) : status;
  }
  case TALOS_RT_INTRINSIC_V1_SYSTEM: {
    talos_rt_string_v1 command = 0;
    if (!readString(inputRegister(0), command))
      return TALOS_RT_INVALID_BYTECODE;
    int32_t result = -1;
    talos_rt_status status = talos_rt_v1_system(context, command, &result);
    return sentinel(0, status == TALOS_RT_OK ? static_cast<uint32_t>(result)
                                             : UINT32_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_ERROR_STRING: {
    auto descriptor = scalar(0);
    talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    talos_rt_string_v1 message = 0;
    int32_t code = 0;
    talos_rt_status status = talos_rt_v1_file_error_string(
        context, lane, static_cast<uint32_t>(*descriptor), &message, &code);
    if (status != TALOS_RT_OK)
      return status;
    if (!writeString(outputRegister(0), message))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, static_cast<uint32_t>(code));
  }
  case TALOS_RT_INTRINSIC_V1_FILE_CLOSE:
  case TALOS_RT_INTRINSIC_V1_FILE_FLUSH: {
    auto descriptor = scalar(0);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    // IEEE exposes these as void system tasks. A bad descriptor may update
    // the runtime's last-error record, but it must not terminate the calling
    // procedural process.
    if (signature.id == TALOS_RT_INTRINSIC_V1_FILE_CLOSE)
      (void)talos_rt_v1_file_close(context, static_cast<uint32_t>(*descriptor));
    else
      (void)talos_rt_v1_file_flush(context, static_cast<uint32_t>(*descriptor));
    return TALOS_RT_OK;
  }
  case TALOS_RT_INTRINSIC_V1_FILE_GETC: {
    auto descriptor = scalar(0);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint8_t byte = 0;
    talos_rt_status status = talos_rt_v1_file_getc(
        context, static_cast<uint32_t>(*descriptor), &byte);
    return sentinel(0, status == TALOS_RT_OK ? byte : UINT32_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_UNGETC: {
    auto byte = scalar(0), descriptor = scalar(1);
    if (!byte || !descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_file_ungetc(context, static_cast<uint32_t>(*descriptor),
                                static_cast<uint8_t>(*byte));
    return sentinel(0, status == TALOS_RT_OK ? 0 : UINT32_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_GETLINE: {
    auto descriptor = scalar(0);
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_buffer_v1 line{};
    talos_rt_status status = talos_rt_v1_file_getline(
        context, static_cast<uint32_t>(*descriptor), output.width / 8, &line);
    bool packed =
        packBytes(image, frame, outputRegister(0), line.data, line.size, false);
    uint64_t count = status == TALOS_RT_OK ? line.size : 0;
    talos_rt_v1_buffer_release(&line);
    if (!packed)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, count);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_READ_PACKED: {
    auto descriptor = scalar(0);
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t capacity = (uint64_t{output.width} + 7) / 8;
    std::vector<uint8_t> data(static_cast<size_t>(capacity));
    uint64_t count = 0;
    talos_rt_status status =
        talos_rt_v1_file_read(context, static_cast<uint32_t>(*descriptor),
                              data.data(), capacity, &count);
    if (!packBytes(image, frame, outputRegister(0), data.data(), count, true))
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(1, status == TALOS_RT_OK ? count : 0);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_READMEM_TOKEN: {
    auto descriptor = scalar(0), radix = scalar(1);
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    if (!descriptor || !radix || *descriptor > UINT32_MAX ||
        (*radix != 2 && *radix != 16) || output.kind != TALOS_RT_DBREG_LOGIC ||
        output.width == 0)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t byteSize = (uint64_t{output.width} + 7) / 8;
    std::vector<uint8_t> value(static_cast<size_t>(byteSize));
    std::vector<uint8_t> unknown(static_cast<size_t>(byteSize));
    uint32_t kind = TALOS_RT_READMEM_EOF;
    uint64_t address = 0;
    talos_rt_status status = talos_rt_v1_file_readmem_token(
        context, static_cast<uint32_t>(*descriptor),
        static_cast<uint32_t>(*radix), output.width, value.data(), byteSize,
        unknown.data(), byteSize, &kind, &address);
    if (status != TALOS_RT_OK)
      return status;
    Logic data{output.width, true, LimbVector(limbCount(output.width)),
               LimbVector(limbCount(output.width))};
    std::memcpy(data.value.data(), value.data(), static_cast<size_t>(byteSize));
    std::memcpy(data.unknown.data(), unknown.data(),
                static_cast<size_t>(byteSize));
    writeLogic(frame.data, output, data);
    status = sentinel(1, kind);
    return status == TALOS_RT_OK ? sentinel(2, address) : status;
  }
  case TALOS_RT_INTRINSIC_V1_STOCHASTIC_QUEUE: {
    auto action = scalar(0), unitScale = scalar(4);
    Layout idLayout = layoutAt(image, frame.function, inputRegister(1));
    Layout firstLayout = layoutAt(image, frame.function, inputRegister(2));
    Layout secondLayout = layoutAt(image, frame.function, inputRegister(3));
    Layout primaryLayout = layoutAt(image, frame.function, outputRegister(0));
    Layout secondaryLayout = layoutAt(image, frame.function, outputRegister(1));
    if (!action || !unitScale || *action > TALOS_RT_STOCHASTIC_QUEUE_EXAM ||
        *unitScale == 0 ||
        (idLayout.kind != TALOS_RT_DBREG_BITS &&
         idLayout.kind != TALOS_RT_DBREG_LOGIC) ||
        idLayout.width != 32 ||
        (firstLayout.kind != TALOS_RT_DBREG_BITS &&
         firstLayout.kind != TALOS_RT_DBREG_LOGIC) ||
        firstLayout.width != 32 ||
        (secondLayout.kind != TALOS_RT_DBREG_BITS &&
         secondLayout.kind != TALOS_RT_DBREG_LOGIC) ||
        secondLayout.width != 32 ||
        primaryLayout.kind != TALOS_RT_DBREG_LOGIC ||
        primaryLayout.width != 64 ||
        secondaryLayout.kind != TALOS_RT_DBREG_LOGIC ||
        secondaryLayout.width != 64)
      return TALOS_RT_INVALID_BYTECODE;
    Logic id = readLogic(frame.data, idLayout);
    Logic first = readLogic(frame.data, firstLayout);
    Logic second = readLogic(frame.data, secondLayout);
    uint64_t primaryValue = 0, primaryUnknown = 0;
    uint64_t secondaryValue = 0, secondaryUnknown = 0;
    talos_rt_stochastic_queue_status_v1 queueStatus = 0;
    talos_rt_status status = talos_rt_v1_stochastic_queue(
        context, static_cast<uint32_t>(*action),
        static_cast<uint32_t>(id.value[0]),
        static_cast<uint32_t>(id.unknown[0]),
        static_cast<uint32_t>(first.value[0]),
        static_cast<uint32_t>(first.unknown[0]),
        static_cast<uint32_t>(second.value[0]),
        static_cast<uint32_t>(second.unknown[0]), *unitScale, &primaryValue,
        &primaryUnknown, &secondaryValue, &secondaryUnknown, &queueStatus);
    if (status != TALOS_RT_OK)
      return status;
    Logic primary{64, true, LimbVector(1), LimbVector(1)};
    primary.value[0] = primaryValue;
    primary.unknown[0] = primaryUnknown;
    Logic secondary{64, true, LimbVector(1), LimbVector(1)};
    secondary.value[0] = secondaryValue;
    secondary.unknown[0] = secondaryUnknown;
    writeLogic(frame.data, primaryLayout, primary);
    writeLogic(frame.data, secondaryLayout, secondary);
    return sentinel(2, queueStatus);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_EOF: {
    auto descriptor = scalar(0);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    uint32_t eof = 0;
    talos_rt_status status =
        talos_rt_v1_file_eof(context, static_cast<uint32_t>(*descriptor), &eof);
    return sentinel(0, status == TALOS_RT_OK ? eof : 0);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_SEEK: {
    auto descriptor = scalar(0), offset = scalar(1), origin = scalar(2);
    if (!descriptor || !offset || !origin || *descriptor > UINT32_MAX ||
        *origin > TALOS_RT_SEEK_END)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_file_seek(context, static_cast<uint32_t>(*descriptor),
                              static_cast<int64_t>(*offset),
                              static_cast<talos_rt_seek_origin>(*origin));
    return sentinel(0, status == TALOS_RT_OK ? 0 : UINT32_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_TELL: {
    auto descriptor = scalar(0);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    int64_t offset = 0;
    talos_rt_status status = talos_rt_v1_file_tell(
        context, static_cast<uint32_t>(*descriptor), &offset);
    return sentinel(0, status == TALOS_RT_OK ? static_cast<uint64_t>(offset)
                                             : UINT64_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_FILE_EPOCH:
    return sentinel(0, talos_rt_v1_file_epoch(context));
  case TALOS_RT_INTRINSIC_V1_FILE_BOUND_CHANNELS: {
    auto descriptor = scalar(0), epoch = scalar(1);
    if (!descriptor || !epoch)
      return TALOS_RT_INVALID_BYTECODE;
    return sentinel(0,
                    talos_rt_v1_file_bound_channels(
                        context, static_cast<uint32_t>(*descriptor), *epoch));
  }
  case TALOS_RT_INTRINSIC_V1_FILE_REWIND: {
    auto descriptor = scalar(0);
    if (!descriptor || *descriptor > UINT32_MAX)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        talos_rt_v1_file_rewind(context, static_cast<uint32_t>(*descriptor));
    return sentinel(0, status == TALOS_RT_OK ? 0 : UINT32_MAX);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_RESOLUTION_PREPARE: {
    auto net = scalar(0);
    if (!net)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t ticket = 0;
    auto status = talos_rt_v1_vpi_resolution_prepare(context, *net, &ticket);
    return status == TALOS_RT_OK ? sentinel(0, ticket) : status;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_CALL_PREPARE: {
    auto call = scalar(0);
    if (!call)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t ticket = 0;
    auto status = talos_rt_v1_vpi_call_prepare(context, *call, &ticket);
    return status == TALOS_RT_OK ? sentinel(0, ticket) : status;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_FRAME_ENTER_PREPARED: {
    auto unit = scalar(0), task = scalar(1);
    if (!unit || !task || *task > 1)
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t activation = 0;
    auto status = talos_rt_v1_vpi_frame_enter_prepared(
        context, *unit, static_cast<uint32_t>(*task), &activation);
    return status == TALOS_RT_OK ? sentinel(0, activation) : status;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_FRAME_ENTER: {
    auto unit = scalar(0), kind = scalar(1), origin = scalar(2);
    if (!unit || !kind || !origin || (*kind != 0 && *kind != 2))
      return TALOS_RT_INVALID_BYTECODE;
    uint64_t activation = 0;
    auto status = talos_rt_v1_vpi_frame_enter(
        context, *unit, static_cast<uint32_t>(*kind), *origin, &activation);
    return status == TALOS_RT_OK ? sentinel(0, activation) : status;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_FRAME_CHECKPOINT: {
    auto statement = scalar(0);
    return statement ? talos_rt_v1_vpi_frame_checkpoint(context, *statement)
                     : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_FRAME_LEAVE: {
    auto activation = scalar(0);
    return activation ? talos_rt_v1_vpi_frame_leave(context, *activation)
                      : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_CALL_FINISH: {
    auto ticket = scalar(0);
    return ticket ? talos_rt_v1_vpi_call_finish(context, *ticket)
                  : TALOS_RT_INVALID_BYTECODE;
  }
  case TALOS_RT_INTRINSIC_V1_VPI_USER_SYSTEM_TASK:
    return talos_rt_v1_vpi_user_system_task(context, signature.flags);
  case TALOS_RT_INTRINSIC_V1_VPI_ROOT: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    talos_rt_status status = talos_rt_cached_design_root(context, &cursor);
    if (!writeScalar(image, frame, outputRegister(0), cursor.offset))
      return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(1, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_CHILD:
  case TALOS_RT_INTRINSIC_V1_VPI_SIBLING: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{}, result{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        signature.id == TALOS_RT_INTRINSIC_V1_VPI_CHILD
            ? talos_rt_cached_design_child(context, cursor, &result)
            : talos_rt_cached_design_sibling(context, cursor, &result);
    if (!writeScalar(image, frame, outputRegister(0), result.offset))
      return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(1, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_CHILD_AT:
  case TALOS_RT_INTRINSIC_V1_VPI_TYPE_CHILD: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{}, result{};
    auto index = scalar(1);
    if (!cursorInput(0, cursor) || !index)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_status status =
        signature.id == TALOS_RT_INTRINSIC_V1_VPI_CHILD_AT
            ? talos_rt_cached_design_child_at(context, cursor, *index, &result)
            : talos_rt_cached_design_type_child(context, cursor, *index,
                                                &result);
    if (!writeScalar(image, frame, outputRegister(0), result.offset))
      return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(1, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_LOOKUP: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    auto name = bytes(0);
    if (!name)
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_design_cursor_v1 cursor{};
    talos_rt_status status =
        talos_rt_cached_design_lookup(context, name->data, name->size, &cursor);
    if (!writeScalar(image, frame, outputRegister(0), cursor.offset))
      return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(1, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_INFO: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_design_info_v1 info{};
    talos_rt_status status =
        talos_rt_cached_design_info(context, cursor, &info);
    std::array<uint64_t, 7> outputs{info.kind,
                                    info.capabilities,
                                    info.handle.id,
                                    info.type_offset,
                                    static_cast<uint64_t>(info.range_left),
                                    static_cast<uint64_t>(info.range_right),
                                    info.bit_width};
    for (uint32_t index = 0; index != outputs.size(); ++index)
      if (!writeScalar(image, frame, outputRegister(index), outputs[index]))
        return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(7, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_NAME: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    const uint8_t *data = nullptr;
    uint64_t size = 0, offset = 0;
    talos_rt_status status =
        talos_rt_cached_design_name(context, cursor, &data, &size);
    if (status == TALOS_RT_OK) {
      const uint8_t *begin = context->execution->design_database;
      uint64_t databaseSize = context->execution->design_database_size;
      uintptr_t dataAddress = reinterpret_cast<uintptr_t>(data);
      uintptr_t beginAddress = reinterpret_cast<uintptr_t>(begin);
      if (dataAddress < beginAddress ||
          dataAddress - beginAddress > databaseSize ||
          size > databaseSize - (dataAddress - beginAddress))
        status = TALOS_RT_INVALID_DESIGN;
      else
        offset = dataAddress - beginAddress;
    }
    if (!writeScalar(image, frame, outputRegister(0), offset) ||
        !writeScalar(image, frame, outputRegister(1), size))
      return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(2, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_TYPE_INFO: {
    if (!context || !context->execution)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    talos_rt_design_type_info_v1 info{};
    talos_rt_status status =
        talos_rt_cached_design_type_info(context, cursor, &info);
    std::array<uint64_t, 11> outputs{info.kind,
                                     info.flags,
                                     info.bit_width,
                                     static_cast<uint64_t>(info.range_left),
                                     static_cast<uint64_t>(info.range_right),
                                     info.element_type.offset,
                                     info.first_child.offset,
                                     info.child_count,
                                     info.ordinal,
                                     info.tag_bits,
                                     info.packed_offset};
    for (uint32_t index = 0; index != outputs.size(); ++index)
      if (!writeScalar(image, frame, outputRegister(index), outputs[index]))
        return TALOS_RT_INVALID_BYTECODE;
    return finishVPI(11, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_READ: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    Layout output = layoutAt(image, frame.function, outputRegister(0));
    Logic value{output.width, output.kind == TALOS_RT_DBREG_LOGIC,
                LimbVector(limbCount(output.width)),
                LimbVector(limbCount(output.width))};
    talos_rt_status status = talos_rt_v1_design_read(
        context, cursor, value.value.data(), value.unknown.data(), value.width);
    writeLogic(frame.data, output, value);
    return finishVPI(1, status);
  }
  case TALOS_RT_INTRINSIC_V1_VPI_WRITE: {
    if (!context)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_design_cursor_v1 cursor{};
    if (!cursorInput(0, cursor))
      return TALOS_RT_INVALID_BYTECODE;
    Logic value = readLogic(frame.data,
                            layoutAt(image, frame.function, inputRegister(1)));
    talos_rt_status status = talos_rt_v1_design_write(
        context, cursor, value.value.data(),
        value.fourState ? value.unknown.data() : nullptr, value.width);
    return finishVPI(0, status);
  }
  case TALOS_RT_INTRINSIC_V1_STRING_SCAN_DYNAMIC:
  case TALOS_RT_INTRINSIC_V1_FILE_SCAN_DYNAMIC:
  case TALOS_RT_INTRINSIC_V1_SCAN_DYNAMIC_VALIDATE:
    if (!invokeDynamicScanIntrinsic)
      return TALOS_RT_INVALID_BYTECODE;
    return invokeDynamicScanIntrinsic(image, frame, context, site,
                                      signature.id);
  case TALOS_RT_INTRINSIC_V1_CONTAINER_EXPORT_BITSTREAM:
  case TALOS_RT_INTRINSIC_V1_AGGREGATE_EXPORT_BITSTREAM:
  case TALOS_RT_INTRINSIC_V1_AGGREGATE_IMPORT_BITSTREAM:
    if (!invokeContainerBitstreamIntrinsic)
      return TALOS_RT_INVALID_BYTECODE;
    return invokeContainerBitstreamIntrinsic(image, frame, context, site,
                                             siteIndex, signature.id);
  default:
    return TALOS_RT_INVALID_BYTECODE;
  }
}

} // namespace talos::designbytecode
