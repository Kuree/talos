//===- VPIDelays.cpp - Delays and module paths ----------------------------===//
//
// Procedural, module-path and banked delays: vpi_get_delays/vpi_put_delays.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "SDFState.h"
#include "VPIGateDelays.h"
#include "VPIHandleToken.h"
#include "VPITimingCheckAccess.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <cmath>
#include <cstring>

using namespace talos::runtime::vpi;

static uint64_t proceduralDelayTimeFactor(int64_t exponent) {
  if (exponent < 0 || exponent > 18)
    return 0;
  uint64_t factor = 1;
  for (; exponent != 0; --exponent)
    factor *= 10;
  return factor;
}

static std::optional<uint64_t> readProceduralDelayTicks(
    __vpiHandle &operand, const VPIExpressionInfo *expression,
    VPIExpressionPhase *phase, uint64_t scale, uint64_t quantum) {
  // IEEE 1800-2023 3.14.3. One step is expressed in global ticks.
  if (expression && expression->kind == vpiConstant &&
      expression->code == vpiOneStepConst)
    return 1;

  const auto *policy = valuePolicyFor(&operand);
  VPIValueSource source{};
  if (!policy || !valueSourceFor(&operand, *policy, source) ||
      !valueRequirementsSatisfied(&operand, source, *policy))
    return std::nullopt;
  std::vector<uint64_t> value, unknown;
  auto semanticCursor = source.semanticCursor;
  uint64_t width = source.info.bit_width;
  if (expression) {
    if (!readExpressionValue(&operand, *expression, value, unknown, phase))
      return std::nullopt;
    if (phase) {
      semanticCursor = phase->semantic;
      width = phase->width;
    }
  } else if (!readValue(&operand, source, value, unknown))
    return std::nullopt;

  talos_rt_design_semantic_type_info_v1 semantic{};
  auto *context = operand.owner->context;
  if (!width || value.empty() ||
      talos_rt_cached_design_semantic_type_info(context, semanticCursor,
                                                &semantic) != TALOS_RT_OK)
    return std::nullopt;
  // IEEE 1800-2023 9.4.1. Unknown integral delays are zero.
  if (std::any_of(unknown.begin(), unknown.end(),
                  [](uint64_t word) { return word != 0; }))
    return 0;
  uint64_t amount = value.front();
  // The simulator currently has separate out-of-range clamps for literal
  // and dynamically evaluated delays. The source expression does not record
  // which lowering path was used, so only return their common exact range.
  constexpr uint64_t maximumTicks = INT64_MAX;
  if (semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
      semantic.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
      semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL) {
    double real = 0;
    if (semantic.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL && width == 32) {
      uint32_t bits = static_cast<uint32_t>(amount);
      float decoded;
      std::memcpy(&decoded, &bits, sizeof(decoded));
      real = decoded;
    } else if (width == 64) {
      std::memcpy(&real, &amount, sizeof(real));
    } else
      return std::nullopt;
    // IEEE 1800-2023 3.14.1. Round in the control's lexical timeprecision
    // before expressing the result in global precision ticks.
    double scaled = real * static_cast<double>(scale / quantum);
    double steps = std::round(scaled);
    if (real < 0 || !std::isfinite(steps) || steps >= std::ldexp(1.0, 63) ||
        steps != std::trunc(scaled + 0.5) ||
        static_cast<uint64_t>(steps) > maximumTicks / quantum)
      return std::nullopt;
    return static_cast<uint64_t>(steps) * quantum;
  }

  uint64_t packedWidth = 0;
  if (talos_rt_cached_design_semantic_bit_width(context, semanticCursor,
                                                &packedWidth) != TALOS_RT_OK ||
      packedWidth != width)
    return std::nullopt;
  bool signedValue = semantic.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED;
  bool negative = signedValue && (value[(width - 1) / 64] &
                                  (UINT64_C(1) << ((width - 1) % 64)));
  // IEEE 1800-2023 9.4.1 interprets negatives as unsigned time. This is
  // beyond the common signed scheduler bound, regardless of their width.
  if (negative || amount > maximumTicks / scale ||
      std::any_of(value.begin() + 1, value.end(),
                  [](uint64_t word) { return word != 0; }))
    return std::nullopt;
  return amount * scale;
}

static void getProceduralDelays(__vpiHandle *control, p_vpi_delay destination) {
  VPIState *state = control->owner;
  if (destination->no_of_delays != 1 || destination->pulsere_flag) {
    setError(state,
             "procedural delay controls have one delay and no pulse limits");
    return;
  }
  size_t count = destination->mtm_flag ? 3 : 1;
  std::array<s_vpi_time, 3> delays{};
  for (auto &delay : delays)
    delay.type = destination->time_type;
  if (destination->time_type == vpiSuppressTime) {
    std::copy_n(delays.begin(), count, destination->da);
    return;
  }

  // IEEE 1800-2023 37.68 and 38.10. Use the already retained expression,
  // with evaluation local to the frame from which the control was reached.
  ContextTransaction transaction(state->context);
  VPIRelationRange range{};
  bool statement = false;
  __vpiHandle operand;
  operand.owner = state;
  if (talos_rt_cached_vpi_relation_range(state->context, control->cursor,
                                         vpiDelay, false,
                                         &range) != TALOS_RT_OK ||
      range.count != 1 ||
      talos_rt_cached_vpi_relation_target(
          state->context, range.first, &operand.cursor, &operand.exactVpiType,
          &statement) != TALOS_RT_OK ||
      statement) {
    setError(state, "procedural delay expression is unavailable", vpiNotice);
    return;
  }
  inheritExpressionContext(operand, *control);
  int32_t globalPrecision = 0;
  if (!globalTimeExponent(state, globalPrecision))
    return;
  auto scope = timeScopeFor(control);
  uint64_t scale = scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) -
                                                     globalPrecision)
                         : 0;
  uint64_t quantum = scope
                         ? proceduralDelayTimeFactor(
                               int64_t(scope->timePrecision) - globalPrecision)
                         : 0;
  if (!quantum || !scale || quantum > scale) {
    setError(state, "procedural delay timescale is unavailable", vpiNotice);
    return;
  }
  VPIExpressionInfo expression{};
  bool computed = talos_rt_cached_vpi_expression(state->context, operand.cursor,
                                                 &expression) == TALOS_RT_OK;
  for (uint32_t index = 0; index != count; ++index) {
    VPIExpressionPhase phase{index};
    auto ticks = readProceduralDelayTicks(
        operand, computed ? &expression : nullptr,
        count == 3 && computed ? &phase : nullptr, scale, quantum);
    if (!ticks) {
      if (!state->errorLevel)
        setError(state, "procedural delay value is unavailable or out of range",
                 vpiNotice);
      return;
    }
    if (destination->time_type == vpiSimTime) {
      delays[index].high = static_cast<PLI_UINT32>(*ticks >> 32);
      delays[index].low = static_cast<PLI_UINT32>(*ticks);
    } else
      delays[index].real =
          static_cast<double>(static_cast<long double>(*ticks) / scale);
    if (index == 0 && !phase.hasAlternatives) {
      std::fill_n(delays.begin() + 1, count - 1, delays.front());
      break;
    }
  }
  // Publish the array only after all requested alternatives were read.
  std::copy_n(delays.begin(), count, destination->da);
}

static void getModulePathDelays(__vpiHandle *path, p_vpi_delay destination) {
  using namespace talos::reflection;
  VPIState *state = path->owner;
  if (!talos::timing::isPathDelayCount(destination->no_of_delays)) {
    setError(state, "VPI module-path delay count must be 1, 2, 3, 6, or 12");
    return;
  }
  const size_t count = destination->no_of_delays;
  const size_t bankCount = destination->pulsere_flag ? 3 : 1;
  const size_t phaseCount = destination->mtm_flag ? 3 : 1;
  if (destination->time_type == vpiSuppressTime) {
    s_vpi_time result{};
    result.type = vpiSuppressTime;
    std::fill_n(destination->da, count * bankCount * phaseCount, result);
    return;
  }

  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(state->context, path->cursor, &value) !=
          TALOS_RT_OK ||
      !isVPIPathTiming(value.kindAndFlags)) {
    setError(state, "VPI module-path timing is unavailable", vpiNotice);
    return;
  }
  uint32_t flags = value.kindAndFlags;
  // Only rows changed by a successful call supersede the frozen banks.
  // A single authored path represents its first terminal pair, as at startup.
  ContextTransaction transaction(state->context);
  const auto &paths = state->context->proceduralSpecifyPaths;
  const SDFState *sdf = paths ? paths->sdf.get() : nullptr;
  uint64_t end = value.payloadSize;
  uint32_t row = 0;
  if (flags & pathTimingSDF) {
    end -= 8;
    row = detail::readU64LE(value.payload + end);
  } else {
    sdf = nullptr;
  }
  bool hasMap = destination->mtm_flag && (flags & pathTimingCornerMap);
  uint64_t map = hasMap ? detail::readU64LE(value.payload + end - 8) : 0;

  // IEEE 1800-2023 38.10: "For path delay objects, the no_of_delays value
  // shall be 1, 2, 3, 6, or 12", whatever count describes the path; only a
  // timing check's count shall match its limits. Which transitions a count
  // reports is not stated. Talos chooses the first `count` transitions in
  // Table 30-2 order, the ones a description with that many values names, in
  // its order: a path described with that count reads back exactly, and any
  // other path reports those transitions rather than an error.
  using Bank = talos::sdf::AnnotatedTiming::Bank;
  std::array<Bank, 9> banks;
  size_t storedCount = value.bitWidth / 64;
  for (unsigned phase = 0; phase != phaseCount; ++phase) {
    const talos::sdf::AnnotatedTiming *live = nullptr;
    if (sdf) {
      const SDFCorner *corner = sdf;
      if (destination->mtm_flag && sdf->alternatives[phase])
        corner = sdf->alternatives[phase].get();
      const auto &changes = corner->committed.paths;
      if (auto found = changes.find(row); found != changes.end())
        live = &found->second;
    }
    for (unsigned bank = 0; bank != bankCount; ++bank) {
      Bank &transitions = banks[bank * phaseCount + phase];
      if (live) {
        const Bank &times = bank == 0   ? live->delays
                            : bank == 1 ? live->reject
                                        : live->error;
        for (size_t i = 0; i != count; ++i) {
          if (times[i] < 0) {
            setError(state,
                     "VPI module-path timing alternatives are unavailable",
                     vpiNotice);
            return;
          }
          transitions[i] = times[i] / sdf->table.precisionFs;
        }
        continue;
      }
      bool invariant =
          flags & (bank ? pathTimingPulseInvariant : pathTimingDelayInvariant);
      unsigned index = pathTimingBankIndex(flags, bank);
      if (hasMap)
        index = pathTimingCornerIndex(map, bank, phase);
      else if (destination->mtm_flag && !invariant)
        index = pathTimingMissingCorner;
      if (index == pathTimingMissingCorner) {
        setError(state, "VPI module-path timing alternatives are unavailable",
                 vpiNotice);
        return;
      }
      const uint8_t *encoded = value.payload + (storedCount * 8) * index;
      Bank ticks{};
      for (size_t transition = 0; transition != storedCount; ++transition)
        ticks[transition] = detail::readU64LE(encoded + transition * 8);
      transitions = talos::timing::expandPathDelays(ticks.data(), storedCount);
    }
  }

  uint64_t scale = 1;
  if (destination->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(path);
    scale =
        scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
              : 0;
    if (!scale) {
      setError(state, "VPI module-path time unit is unavailable", vpiNotice);
      return;
    }
  }
  // Table 38-2 orders the destination slots by transition, delay/reject/error
  // and then min/typ/max. Publish only after every requested bank and time
  // unit resolves.
  s_vpi_time *result = destination->da;
  for (size_t transition = 0; transition != count; ++transition)
    for (size_t slot = 0; slot != bankCount * phaseCount; ++slot) {
      uint64_t ticks = banks[slot][transition];
      s_vpi_time time{};
      time.type = destination->time_type;
      if (time.type == vpiScaledRealTime)
        time.real =
            static_cast<double>(static_cast<long double>(ticks) / scale);
      else {
        time.high = static_cast<PLI_UINT32>(ticks >> 32);
        time.low = static_cast<PLI_UINT32>(ticks);
      }
      *result++ = time;
    }
}

static int64_t frozenDelay(const VPIFrozenValue &value, unsigned bank,
                           size_t count, unsigned slot, bool primitive) {
  auto read = [&](unsigned position) {
    return static_cast<int64_t>(talos::reflection::detail::readU64LE(
        value.payload + (bank * count + position) * 8));
  };
  if (primitive && count == 1)
    return read(0);
  if (primitive && count == 2 && slot == 2)
    return std::min(read(0), read(1));
  return read(slot);
}

static VPITimingLimitBanks originalTimingLimits(const VPIFrozenValue &value,
                                                size_t count) {
  using namespace talos::reflection;
  unsigned distinctBank =
      (value.kindAndFlags & timingCheckActiveMask) >> timingCheckActiveShift;
  unsigned writePhase = (value.kindAndFlags & timingCheckWritePhaseMask) >>
                        timingCheckWritePhaseShift;
  VPITimingLimitBanks limits;
  limits.active = writePhase     ? writePhase - 1
                  : distinctBank ? distinctBank - 1
                                 : 0;
  limits.available =
      distinctBank || (value.kindAndFlags & timingCheckLimitsInvariant)
          ? 7
          : 1u << limits.active;
  bool primitive = isVPIPrimitiveTiming(value.kindAndFlags);
  for (unsigned phase = 0; phase != 3; ++phase)
    if (limits.available & (1u << phase))
      for (size_t slot = 0; slot != (primitive ? 3 : count); ++slot)
        limits.ticks[phase][slot] = frozenDelay(value, distinctBank ? phase : 0,
                                                count, slot, primitive);
  return limits;
}

static bool timingLimitOverride(VPIState *state, uint64_t identity,
                                VPITimingLimitBanks &limits) {
  if (!state)
    return false;
  std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
  auto found = state->timingLimitOverrides.find(identity);
  if (found == state->timingLimitOverrides.end())
    return false;
  limits = found->second;
  return true;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_bind_delay_cells(
    talos_rt_context *context, const uint64_t *cellBits, uint64_t cellCount,
    const uint64_t *owners, uint64_t ownerCount) {
  if (!context || !context->execution || (cellCount && !cellBits) ||
      (ownerCount && !owners) ||
      ownerCount > UINT64_MAX / TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS)
    return TALOS_RT_INVALID_ARGUMENT;
  // Reject cells that leave the state or share a bit, and a table whose
  // records are unordered, overlap, or leave the cells, so vpi_put_delays
  // can trust a binary search and the cell range it finds.
  std::vector<uint64_t> words;
  std::vector<std::pair<uint64_t, uint64_t>> ranges;
  TALOS_RT_TRY {
    words.assign(cellBits, cellBits + cellCount);
    ranges.reserve(ownerCount);
  }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
  uint64_t stateBits = context->execution->state_bit_count;
  std::sort(words.begin(), words.end());
  for (size_t index = 0; index != words.size(); ++index)
    if (words[index] > stateBits || stateBits - words[index] < 64 ||
        (index && words[index] - words[index - 1] < 64))
      return TALOS_RT_INVALID_ARGUMENT;
  for (uint64_t index = 0; index != ownerCount; ++index) {
    const uint64_t *owner = owners + index * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
    if ((owner[0] != TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK &&
         owner[0] != TALOS_RT_VPI_DELAY_CELL_PRIMITIVE) ||
        owner[3] == 0 || owner[2] > cellCount ||
        owner[3] > cellCount - owner[2])
      return TALOS_RT_INVALID_ARGUMENT;
    if (index != 0) {
      const uint64_t *previous = owner - TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
      if (std::make_pair(previous[0], previous[1]) >=
          std::make_pair(owner[0], owner[1]))
        return TALOS_RT_INVALID_ARGUMENT;
    }
    ranges.emplace_back(owner[2], owner[3]);
  }
  std::sort(ranges.begin(), ranges.end());
  for (size_t index = 1; index < ranges.size(); ++index)
    if (ranges[index - 1].first + ranges[index - 1].second >
        ranges[index].first)
      return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  context->vpiDelayCellBits = cellBits;
  context->vpiDelayCellCount = cellCount;
  context->vpiDelayCellOwners = owners;
  context->vpiDelayCellOwnerCount = ownerCount;
  return TALOS_RT_OK;
}

// The delay cells the generated code reads for one writable object, as
// {first cell, cell count}.
static std::optional<std::pair<uint64_t, uint64_t>>
boundDelayCells(const talos_rt_context *context, uint64_t kind,
                uint64_t identity) {
  const uint64_t *begin = context->vpiDelayCellOwners;
  uint64_t low = 0, high = context->vpiDelayCellOwnerCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    const uint64_t *owner = begin + middle * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
    if (std::make_pair(owner[0], owner[1]) < std::make_pair(kind, identity))
      low = middle + 1;
    else
      high = middle;
  }
  if (low == context->vpiDelayCellOwnerCount)
    return std::nullopt;
  const uint64_t *owner = begin + low * TALOS_RT_VPI_DELAY_CELL_OWNER_WORDS;
  if (owner[0] != kind || owner[1] != identity)
    return std::nullopt;
  return std::make_pair(owner[2], owner[3]);
}

// A DEVICE record updates a gate's inertial driver. Read the same active
// delays and their SDF alternatives through the gate handle (38.10).
static SDFState *deviceState(talos_rt_context *context) {
  const auto &paths = context->proceduralSpecifyPaths;
  return paths && paths->sdf && !paths->sdf->gateByObject.empty()
             ? paths->sdf.get()
             : nullptr;
}

static std::optional<uint32_t> readDeviceDelays(__vpiHandle *handle,
                                                VPITimingLimitBanks &limits) {
  auto *sdf = deviceState(handle->owner->context);
  if (!sdf)
    return std::nullopt;
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return std::nullopt;
  auto found = sdf->gateByObject.find(info.handle.id);
  if (found == sdf->gateByObject.end())
    return std::nullopt;
  uint32_t row = found->second;
  auto active = sdf->gates.find(sdf->table.gates[row].codeUnit);
  if (active == sdf->gates.end())
    return std::nullopt;
  limits.available = 0;
  for (unsigned phase = 0; phase != 3; ++phase) {
    if (const auto &other = sdf->alternatives[phase]) {
      const auto &gates = other->committed.gates;
      auto change = gates.find(row);
      if (change == gates.end())
        continue;
      for (unsigned slot = 0; slot != 3; ++slot)
        limits.ticks[phase][slot] =
            change->second[slot] / sdf->table.precisionFs;
    } else {
      limits.active = phase;
      std::copy_n(active->second.begin(), 3, limits.ticks[phase].begin());
    }
    limits.available |= 1u << phase;
  }
  return row;
}

static void getBankedDelays(__vpiHandle *check, p_vpi_delay destination,
                            bool primitive) {
  using namespace talos::reflection;
  VPIState *state = check->owner;
  if (destination->pulsere_flag) {
    setError(state, "VPI delay object has no pulse limits");
    return;
  }
  auto flags =
      talos_rt_cached_vpi_timing_check_flags(state->context, check->cursor);
  const int count = destination->no_of_delays;
  if (primitive ? (count != 2 && count != 3)
                : (!flags || count != int(vpiTimingCheckLimitCount(*flags)))) {
    setError(state, primitive
                        ? "VPI primitives need two or three delays"
                        : "VPI timing-check delay count must match its limits");
    return;
  }
  const size_t limitCount = count;
  const unsigned phases = destination->mtm_flag ? 3 : 1;
  if (destination->time_type == vpiSuppressTime) {
    s_vpi_time time{};
    time.type = vpiSuppressTime;
    std::fill_n(destination->da, limitCount * phases, time);
    return;
  }
  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(state->context, check->cursor, &value) !=
          TALOS_RT_OK ||
      !(primitive ? isVPIPrimitiveTiming(value.kindAndFlags)
                  : isVPITimingCheckLimits(value.kindAndFlags))) {
    setError(state, "VPI delay metadata is unavailable", vpiNotice);
    return;
  }
  ContextTransaction transaction(state->context);
  VPITimingLimitBanks changed;
  bool overridden = primitive && readDeviceDelays(check, changed).has_value();
  if (!overridden && (value.kindAndFlags & timingCheckWritePhaseMask)) {
    if (primitive) {
      if (auto actor = talos_rt_cached_vpi_primitive_delay_actor(
              state->context, check->cursor)) {
        std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
        auto found = state->primitiveDelayOverrides.find(*actor);
        if (found != state->primitiveDelayOverrides.end()) {
          changed = found->second;
          overridden = true;
        }
      }
    } else {
      talos_rt_design_info_v1 info{};
      if (!infoFor(check, info))
        return;
      overridden = timingLimitOverride(state, info.handle.id, changed);
    }
  }
  unsigned distinctBank =
      (value.kindAndFlags & timingCheckActiveMask) >> timingCheckActiveShift;
  bool alternatives =
      overridden
          ? changed.available == 7
          : distinctBank || (value.kindAndFlags & timingCheckLimitsInvariant);
  if (destination->mtm_flag && !alternatives) {
    setError(state, "VPI delay alternatives are unavailable", vpiNotice);
    return;
  }
  uint64_t scale = 1;
  if (destination->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(check);
    scale =
        scope ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
              : 0;
    if (!scale) {
      setError(state, "VPI delay time unit is unavailable", vpiNotice);
      return;
    }
  }
  for (size_t limit = 0; limit != limitCount; ++limit)
    for (unsigned phase = 0; phase != phases; ++phase) {
      unsigned bank =
          distinctBank ? (phases == 3 ? phase : distinctBank - 1) : 0;
      int64_t ticks =
          overridden
              ? changed.ticks[phases == 3 ? phase : changed.active][limit]
              : frozenDelay(value, bank, value.bitWidth / 64, limit, primitive);
      uint64_t bits = static_cast<uint64_t>(ticks);
      s_vpi_time time{};
      time.type = destination->time_type;
      if (time.type == vpiScaledRealTime)
        time.real =
            static_cast<double>(static_cast<long double>(ticks) / scale);
      else {
        time.high = static_cast<PLI_UINT32>(bits >> 32);
        time.low = static_cast<PLI_UINT32>(bits);
      }
      destination->da[limit * phases + phase] = time;
    }
}

extern "C" TALOS_VPI_EXPORT void vpi_put_delays(vpiHandle opaque,
                                                p_vpi_delay source) {
  using namespace talos::reflection;
  VPICallScope vpiCallScope;
  if (rejectCompiletfMutation(
          currentState(),
          "vpi_put_delays is not available while compiletf runs, before "
          "cbEndOfCompile"))
    return;
  __vpiHandle *check = validate(opaque);
  if (!check || !allowProtectedSource(check, "vpi_put_delays"))
    return;
  auto *state = check->owner;
  auto *context = state->context;
  if (!context->execution ||
      !(context->execution->flags & TALOS_RT_EXECUTION_VPI_WRITE)) {
    setError(state, "VPI mutation requires --vpi=full");
    return;
  }
  if (state->activeTimeReason == cbReadOnlySynch) {
    setError(state, "VPI writes are forbidden in the Postponed region");
    return;
  }
  const int type = vpiTypeForHandle(check);
  const bool primitive = type == vpiGate;
  // Module-path delay changes use the cells owned by run-time SDF annotation.
  if ((!primitive && type != vpiTchk) || check->form != VPIObjectForm::Design) {
    setError(state, "VPI delay writes are unavailable for this object");
    return;
  }
  if (!source || !source->da ||
      (source->time_type != vpiSimTime &&
       source->time_type != vpiScaledRealTime)) {
    setError(state, "VPI delay writes require a numeric delay array");
    return;
  }
  auto flags = talos_rt_cached_vpi_timing_check_flags(context, check->cursor);
  int supplied = source->no_of_delays;
  if (source->pulsere_flag ||
      (primitive
           ? supplied != 2 && supplied != 3
           : (!flags || supplied != int(vpiTimingCheckLimitCount(*flags))))) {
    setError(
        state,
        "VPI delay write must supply the declared limits without pulse fields");
    return;
  }
  unsigned count = supplied;

  VPIFrozenValue frozen{};
  if (talos_rt_cached_vpi_frozen_value(context, check->cursor, &frozen) !=
          TALOS_RT_OK ||
      !(primitive ? isVPIPrimitiveTiming(frozen.kindAndFlags)
                  : isVPITimingCheckLimits(frozen.kindAndFlags)) ||
      !(frozen.kindAndFlags & timingCheckWritePhaseMask)) {
    setError(state, "VPI delay writes are unavailable for this object",
             vpiNotice);
    return;
  }
  if (source->mtm_flag && !(frozen.kindAndFlags & timingCheckWriteAllCorners)) {
    setError(state, "VPI cannot replace this object's alternate delays",
             vpiNotice);
    return;
  }
  uint64_t identity;
  if (primitive) {
    auto actor =
        talos_rt_cached_vpi_primitive_delay_actor(context, check->cursor);
    if (!actor)
      return;
    identity = *actor;
  } else {
    talos_rt_design_info_v1 info{};
    if (!infoFor(check, info))
      return;
    identity = info.handle.id;
  }
  uint64_t unit = 1, quantum = 1;
  if (source->time_type == vpiScaledRealTime) {
    int32_t precision = 0;
    if (!globalTimeExponent(state, precision))
      return;
    auto scope = timeScopeFor(check);
    unit = scope
               ? proceduralDelayTimeFactor(int64_t(scope->timeUnit) - precision)
               : 0;
    quantum = scope ? proceduralDelayTimeFactor(int64_t(scope->timePrecision) -
                                                precision)
                    : 0;
    if (!quantum || !unit || unit % quantum) {
      setError(state, "VPI timing-check time unit is unavailable", vpiNotice);
      return;
    }
  }
  std::array<std::array<int64_t, 3>, 3> input{};
  unsigned phases = source->mtm_flag ? 3 : 1;
  for (unsigned phase = 0; phase != phases; ++phase)
    for (unsigned slot = 0; slot != count; ++slot) {
      const s_vpi_time &time = source->da[slot * phases + phase];
      if (source->time_type == vpiSimTime) {
        uint64_t bits = (uint64_t{time.high} << 32) | time.low;
        input[phase][slot] = static_cast<int64_t>(bits);
      } else {
        long double rounded =
            std::round(static_cast<long double>(time.real) * (unit / quantum)) *
            quantum;
        if (!std::isfinite(rounded) || rounded < -0x1p63L ||
            rounded >= 0x1p63L) {
          setError(state, "VPI timing-check limit is out of range");
          return;
        }
        input[phase][slot] = static_cast<int64_t>(rounded);
      }
    }

  // Decode and validate the complete replacement before publishing any
  // field. A selected-only write preserves the other known alternatives.
  const char *error = nullptr;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    auto cells = boundDelayCells(
        context,
        primitive ? TALOS_RT_VPI_DELAY_CELL_PRIMITIVE
                  : TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK,
        identity);
    // A gate without a delay specification has no cells: the runtime keeps
    // the delays VPI gives it (VPIGateDelays.cpp).
    bool gate = !cells && primitive && context->vpiGateSites;
    if (!gate && (!cells || cells->second != (primitive ? 3 : count))) {
      setError(state, "VPI-writable object has no executable delay cells",
               vpiInternal);
      return;
    }
    std::lock_guard<std::mutex> lock(state->timingLimitsMutex);
    auto &overrides = primitive ? state->primitiveDelayOverrides
                                : state->timingLimitOverrides;
    auto found = overrides.find(identity);
    const bool overridden = found != overrides.end();
    auto next = overridden ? found->second
                           : originalTimingLimits(frozen, frozen.bitWidth / 64);
    auto device = primitive ? readDeviceDelays(check, next) : std::nullopt;
    for (unsigned phase = 0; phase != phases && !error; ++phase) {
      unsigned bank = phases == 3 ? phase : next.active;
      if (source->append_flag && !(next.available & (1u << bank))) {
        error = "VPI cannot append to an unknown timing limit";
        break;
      }
      for (unsigned slot = 0; slot != count; ++slot) {
        __int128 ticks = input[phase][slot];
        if (source->append_flag)
          ticks += next.ticks[bank][slot];
        if (ticks < 0 || ticks > INT64_MAX) {
          error = "VPI timing-check write requires limits within the "
                  "nonnegative tick range";
          break;
        }
        next.ticks[bank][slot] = static_cast<int64_t>(ticks);
      }
      if (primitive && count == 2)
        next.ticks[bank][2] =
            std::min(next.ticks[bank][0], next.ticks[bank][1]);
      next.available |= 1u << bank;
    }
    // Allocate the reflected banks before changing any executable state, and
    // publish them only once that change succeeds, so that a failed write
    // leaves both as they were: vpi_get_delays reads the old banks, and a
    // retried append adds its delta once.
    std::remove_reference_t<decltype(overrides)> staged;
    if (!error && !overridden) {
      overrides.reserve(overrides.size() + 1);
      staged.emplace(identity, next);
    }
    if (!error && gate) {
      ContextMutexLock contextLock(context);
      const auto &ticks = next.ticks[next.active];
      talos_rt_status status = talos_rt_vpi_gate_set_delays_unlocked(
          context, identity,
          {static_cast<uint64_t>(ticks[0]), static_cast<uint64_t>(ticks[1]),
           static_cast<uint64_t>(ticks[2])});
      if (status == TALOS_RT_INVALID_ARGUMENT) {
        error = "VPI-writable object has no executable delay cells";
      } else if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        error = "VPI could not move the gate's processes to bytecode";
      }
    }
    if (!error) {
      // Neither store allocates: the node exists, and the reservation
      // leaves room for it.
      if (overridden)
        found->second = next;
      else
        overrides.insert(staged.extract(staged.begin()));
      // IEEE 1800-2023 38.32 sets an object's delays but does not address
      // transitions already scheduled with the old ones. Talos (an
      // implementation choice) schedules the primitive's next output change
      // with the new active bank, choosing among rise, fall and turn-off as
      // 28.16 describes, and a transition already scheduled keeps the delay
      // it was scheduled with. A timing check compares its next event with
      // the new limits. The context transaction serializes these stores with
      // every evaluation, so no code reads a partly published bank.
      // A subsequent VPI write supersedes DEVICE. The next increment
      // starts from the new banks.
      if (device) {
        auto &sdf = *deviceState(context);
        auto &gate = sdf.table.gates[*device];
        sdf.gates.erase(gate.codeUnit);
        for (unsigned phase = 0; phase != 3; ++phase) {
          if (!(next.available & (1u << phase)))
            continue;
          const auto &ticks = next.ticks[phase];
          uint64_t fs = sdf.table.precisionFs;
          if (auto &other = sdf.alternatives[phase]) {
            auto &bank = other->committed.gates.at(*device);
            for (unsigned i = 0; i != 3; ++i)
              bank[i] = ticks[i] * fs;
          } else {
            gate.rise = ticks[0] * fs;
            gate.fall = ticks[1] * fs;
            gate.off = ticks[2] * fs;
          }
        }
      }
      for (uint64_t slot = 0; cells && slot != cells->second; ++slot) {
        [[maybe_unused]] auto status = talos_rt_write_delay_cell(
            context, context->vpiDelayCellBits[cells->first + slot],
            static_cast<uint64_t>(next.ticks[next.active][slot]));
        assert(status == TALOS_RT_OK && "delay cell range validated at bind");
      }
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI timing-check override", vpiSystem);
    return;
  }
  if (error)
    setError(state, error);
}

extern "C" TALOS_VPI_EXPORT void vpi_get_delays(vpiHandle opaque,
                                                p_vpi_delay destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI delay destination is null");
    return;
  }
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return;
  const bool interModPath = handle->kind == VPIHandleKind::InterModPath;
  const bool procedural =
      handle->statement && vpiTypeForHandle(handle) == vpiDelayControl;
  const bool modulePath = handle->kind == VPIHandleKind::Object &&
                          !handle->statement &&
                          vpiTypeForHandle(handle) == vpiModPath;
  const bool timingCheck = handle->kind == VPIHandleKind::Object &&
                           !handle->statement &&
                           vpiTypeForHandle(handle) == vpiTchk;
  const bool primitive = handle->kind == VPIHandleKind::Object &&
                         !handle->statement &&
                         vpiTypeForHandle(handle) == vpiGate;
  if (!interModPath && !allowProtectedSource(handle, "vpi_get_delays"))
    return;
  if (!interModPath && handle->kind != VPIHandleKind::Object) {
    setError(state, "VPI handle does not have delay metadata", vpiNotice);
    return;
  }
  talos_rt_design_info_v1 info{};
  if (!interModPath && !procedural && !modulePath && !timingCheck &&
      !primitive) {
    if (!infoFor(handle, info))
      return;
    if (info.kind != TALOS_RT_DESIGN_RECORD_NET) {
      setError(state, "VPI delay metadata is unavailable", vpiNotice);
      return;
    }
  }
  const PLI_INT32 minimumDelayCount = interModPath ? 2 : 1;
  if (!procedural && !modulePath && !timingCheck && !primitive &&
      (destination->no_of_delays < minimumDelayCount ||
       destination->no_of_delays > 3)) {
    setError(state,
             interModPath
                 ? "VPI intermodule-path delay count must be two or three"
                 : "VPI net delay count must be between one and three");
    return;
  }
  switch (destination->time_type) {
  case vpiScaledRealTime:
  case vpiSimTime:
  case vpiSuppressTime:
    break;
  default:
    setError(state, "unsupported VPI delay time format");
    return;
  }
  if (!destination->da) {
    setError(state, "VPI delay value array is null");
    return;
  }
  if (procedural) {
    getProceduralDelays(handle, destination);
    return;
  }
  if (modulePath) {
    getModulePathDelays(handle, destination);
    return;
  }
  if (timingCheck || primitive) {
    getBankedDelays(handle, destination, primitive);
    return;
  }

  VPINetDelayValue delay{};
  if (!interModPath) {
    uint64_t bitOffset =
        handle->form == VPIObjectForm::Indexed ? handle->selectionBitOffset : 0;
    talos_rt_status status =
        talos_rt_cached_vpi_net_delay(handle->owner->context, handle->cursor,
                                      bitOffset, info.bit_width, &delay);
    if (status != TALOS_RT_OK) {
      setError(state,
               status == TALOS_RT_EOF ? "VPI delay metadata is unavailable"
                                      : "VPI net delay image lookup failed",
               status == TALOS_RT_EOF ? vpiNotice : vpiInternal);
      return;
    }
  }

  int32_t precision = 0;
  int32_t unit = 0;
  long double timeScale = 1.0L;
  if (destination->time_type == vpiScaledRealTime) {
    if (!globalTimeExponent(state, precision))
      return;
    __vpiHandle pathPort;
    __vpiHandle *timeObject = handle;
    if (interModPath) {
      if (handle->interModPathEndpoints.size() < 2) {
        setError(state, "VPI intermodule-path endpoints are invalid",
                 vpiInternal);
        return;
      }
      pathPort.owner = state;
      pathPort.cursor = handle->interModPathEndpoints.back().cursor;
      pathPort.exactVpiType = handle->interModPathEndpoints.back().exactVpiType;
      timeObject = &pathPort;
    }
    auto scope = timeScopeFor(timeObject);
    if (!scope) {
      setError(state, "VPI object timescale metadata is unavailable",
               vpiNotice);
      return;
    }
    unit = scope->timeUnit;
    timeScale = std::pow(10.0L, static_cast<long double>(precision - unit));
  }
  const std::array<int64_t, 3> values{delay.rise, delay.fall, delay.third};
  const size_t mtmCount = destination->mtm_flag ? 3 : 1;
  const size_t pulseCount = destination->pulsere_flag ? 3 : 1;
  for (size_t delayIndex = 0;
       delayIndex != static_cast<size_t>(destination->no_of_delays);
       ++delayIndex) {
    for (size_t pulseIndex = 0; pulseIndex != pulseCount; ++pulseIndex) {
      for (size_t mtmIndex = 0; mtmIndex != mtmCount; ++mtmIndex) {
        const size_t resultIndex = delayIndex * pulseCount * mtmCount +
                                   pulseIndex * mtmCount + mtmIndex;
        s_vpi_time &result = destination->da[resultIndex];
        result = {};
        result.type = destination->time_type;
        int64_t ticks = values[delayIndex];
        switch (destination->time_type) {
        case vpiSimTime: {
          uint64_t encoded = static_cast<uint64_t>(ticks);
          result.high = static_cast<PLI_UINT32>(encoded >> 32);
          result.low = static_cast<PLI_UINT32>(encoded);
          break;
        }
        case vpiScaledRealTime:
          result.real = ticks == -1
                            ? -1.0
                            : static_cast<double>(
                                  static_cast<long double>(ticks) * timeScale);
          break;
        case vpiSuppressTime:
          break;
        }
      }
    }
  }
}
