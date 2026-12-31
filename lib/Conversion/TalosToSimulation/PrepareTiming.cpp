//===- PrepareTiming.cpp - Net topology and specify timing ----------------===//
//
// Materializes the continuous driver map, then prepares specify-block timing:
// the delayed signals of timing checks (IEEE 1800-2023 31.9), module path
// delays with their pulse limits (30.7) and SDF pulse replay, the delayed
// terminals that the negative timing check repair solves (31.9.1), and the
// records behind the sequence method matched (16.13.5).
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareExpressions.h"
#include "PrepareNetTopology.h"
#include "PrepareTopology.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Runtime/TimingPathDelays.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

using SparsePathBank = std::array<std::optional<int64_t>, 12>;

using PathBank = std::array<int64_t, 12>;

struct SDFPulsePercent {
  StringRef digits;
  unsigned fractionalDigits;
};

static std::optional<SDFPulsePercent> parseSDFPulsePercent(StringRef value) {
  auto [digits, exponent] = value.split('e');
  int order = 0;
  if (digits.empty() || digits.size() > 16384 ||
      exponent.getAsInteger(10, order) || order > 2 || order < -16402 ||
      (digits.size() > 1 && (digits.front() == '0' || digits.back() == '0')) ||
      !llvm::all_of(
          digits, [](char digit) { return digit >= '0' && digit <= '9'; }))
    return std::nullopt;
  int magnitude = static_cast<int>(digits.size()) + order;
  if (magnitude > 3 || (magnitude == 3 && digits != "1"))
    return std::nullopt;
  return SDFPulsePercent{digits, static_cast<unsigned>(2 - order)};
}

// Multiply in decimal by the target's integral tick count. Splitting the
// multiplicand by ten keeps the carry in sixty-four bits, even for INT64_MIN
// and long percentages. Retain the first discarded digit for rounding, as
// in the SDF delay parser. No allocation or wide integer division is needed.
static std::optional<int64_t> scaleSDFPulse(int64_t value, uint64_t precision,
                                            SDFPulsePercent percent) {
  uint64_t magnitude =
      value < 0 ? uint64_t{0} - uint64_t(value) : uint64_t(value);
  if (magnitude % precision)
    return std::nullopt;
  if (percent.digits == "0")
    return 0;
  if (percent.digits == "100" && percent.fractionalDigits == 2)
    return value;
  uint64_t ticks = magnitude / precision;
  if (percent.fractionalDigits > percent.digits.size() + 19)
    return 0;
  uint64_t result = 0, place = 1;
  unsigned position = 0, roundingDigit = 0;
  auto retainDigit = [&](unsigned digit) {
    if (position++ < percent.fractionalDigits) {
      roundingDigit = digit;
      return true;
    }
    if (digit && (!place || digit > (UINT64_MAX - result) / place))
      return false;
    result += digit * place;
    place = place <= UINT64_MAX / 10 ? place * 10 : 0;
    return true;
  };
  uint64_t carry = 0;
  for (char ch : llvm::reverse(percent.digits)) {
    unsigned digit = ch - '0';
    uint64_t low = carry % 10 + digit * (ticks % 10);
    carry = carry / 10 + digit * (ticks / 10) + low / 10;
    if (!retainDigit(low % 10))
      return std::nullopt;
  }
  while (carry) {
    if (!retainDigit(carry % 10))
      return std::nullopt;
    carry /= 10;
  }
  uint64_t limit = uint64_t(INT64_MAX) + unsigned(value < 0);
  if (position >= percent.fractionalDigits && roundingDigit >= 5) {
    if (result == UINT64_MAX)
      return std::nullopt;
    ++result;
  }
  if (result > limit / precision)
    return std::nullopt;
  uint64_t scaled = result * precision;
  if (scaled > uint64_t(INT64_MAX))
    return INT64_MIN;
  return value < 0 ? -static_cast<int64_t>(scaled)
                   : static_cast<int64_t>(scaled);
}

static SparsePathBank
expandSparsePathBank(ArrayRef<std::optional<int64_t>> values) {
  auto minimum = [](auto left, auto right) {
    return left && right ? std::min(left, right) : std::optional<int64_t>{};
  };
  auto maximum = [](auto left, auto right) {
    return left && right ? std::max(left, right) : std::optional<int64_t>{};
  };
  return timing::expandPathDelays(values.data(), values.size(), minimum,
                                  maximum);
}

static std::optional<SmallVector<std::optional<int64_t>, 12>>
readSDFPulseFields(ArrayAttr attr, bool increment) {
  if (!attr || !timing::isPathDelayCount(attr.size()))
    return std::nullopt;
  SmallVector<std::optional<int64_t>, 12> fields;
  for (Attribute value : attr) {
    if (isa<UnitAttr>(value)) {
      fields.push_back(std::nullopt);
      continue;
    }
    auto integer = dyn_cast<IntegerAttr>(value);
    if (!integer || !integer.getType().isSignlessInteger(64) ||
        (!increment && integer.getInt() < 0))
      return std::nullopt;
    fields.push_back(integer.getInt());
  }
  return fields;
}

struct ReplayedPathTiming {
  PathBank delays, reject, error;
  uint32_t annotatedLimits = 0;
};

struct AuthoredPulseSeed {
  std::optional<int64_t> reject;
  std::optional<int64_t> error;
};

static std::optional<ReplayedPathTiming>
replaySDFPulsePlan(ArrayAttr plan, uint64_t precision,
                   std::optional<AuthoredPulseSeed> sourcePulse,
                   uint64_t rejectPercent, uint64_t errorPercent) {
  if (!plan || plan.empty() || !precision || rejectPercent > 100 ||
      errorPercent > 100)
    return std::nullopt;
  auto source = readSDFPulseFields(dyn_cast<ArrayAttr>(plan[0]), false);
  if (!source)
    return std::nullopt;
  SparsePathBank delays = expandSparsePathBank(*source);
  SparsePathBank reject, error;
  uint16_t annotatedReject = 0, annotatedError = 0;
  const std::string rejectDigits = std::to_string(rejectPercent);
  const std::string errorDigits = std::to_string(errorPercent);
  SDFPulsePercent rejectRatio{rejectDigits, 2};
  SDFPulsePercent errorRatio{errorDigits, 2};
  auto scale = [&](std::optional<int64_t> delay, SDFPulsePercent ratio,
                   std::optional<int64_t> &limit) {
    if (delay) {
      limit = scaleSDFPulse(*delay, precision, ratio);
      return bool(limit);
    }
    limit = ratio.digits == "0" ? std::optional<int64_t>(0) : std::nullopt;
    return true;
  };
  if (sourcePulse) {
    reject.fill(sourcePulse->reject);
    error.fill(sourcePulse->error);
  } else {
    for (auto [delay, r, e] : llvm::zip_equal(delays, reject, error))
      if (!scale(delay, rejectRatio, r) || !scale(delay, errorRatio, e))
        return std::nullopt;
  }
  auto update = [](SparsePathBank &current,
                   ArrayRef<std::optional<int64_t>> raw, bool increment,
                   uint16_t *annotated = nullptr) {
    SparsePathBank fields = expandSparsePathBank(raw);
    for (unsigned index = 0; index != fields.size(); ++index) {
      auto &prior = current[index], &value = fields[index];
      if (!value)
        continue; // An empty SDF field preserves the current value.
      if (annotated)
        *annotated |= 1u << index;
      if (!increment) {
        prior = value;
      } else if (prior) {
        if (*value > 0 && *prior > INT64_MAX - *value)
          return false;
        if (*value < 0 && *value < -*prior) {
          prior = 0;
        } else {
          prior = *prior + *value;
        }
      }
    }
    return true;
  };
  for (Attribute attr : plan.getValue().drop_front()) {
    auto record = dyn_cast<DictionaryAttr>(attr);
    if (!record)
      return std::nullopt;
    if (auto values = record.getAs<ArrayAttr>("delay")) {
      bool increment = bool(record.getAs<UnitAttr>("increment"));
      auto fields = readSDFPulseFields(values, increment);
      auto explicitMask = record.getAs<IntegerAttr>("explicit");
      if (!fields ||
          record.size() != 1 + unsigned(increment) + (explicitMask ? 3u : 0u))
        return std::nullopt;
      unsigned mask = 0;
      SmallVector<std::optional<int64_t>, 12> r(fields->size()),
          e(fields->size());
      if (explicitMask) {
        auto explicitReject =
            readSDFPulseFields(record.getAs<ArrayAttr>("reject"), increment);
        auto explicitError =
            readSDFPulseFields(record.getAs<ArrayAttr>("error"), increment);
        if (!explicitMask.getType().isSignlessInteger(32) || !explicitReject ||
            !explicitError || explicitReject->size() != fields->size() ||
            explicitError->size() != fields->size() ||
            explicitMask.getUInt() == 0 ||
            explicitMask.getUInt() >= (1u << fields->size()))
          return std::nullopt;
        mask = explicitMask.getUInt();
        r = std::move(*explicitReject);
        e = std::move(*explicitError);
      }
      // Apply flat defaults and explicit overrides before the min/max
      // expansion in Table 32-4. Each declared transition has its own form.
      for (auto [index, field] : llvm::enumerate(*fields)) {
        if (mask & (1u << index))
          continue;
        r[index].reset();
        e[index].reset();
        if (field && (!scale(field, rejectRatio, r[index]) ||
                      !scale(field, errorRatio, e[index])))
          return std::nullopt;
      }
      if (!update(delays, *fields, increment) ||
          !update(reject, r, increment, &annotatedReject) ||
          !update(error, e, increment, &annotatedError))
        return std::nullopt;
    } else if (auto limits = record.getAs<ArrayAttr>("limits")) {
      auto fields = readSDFPulseFields(limits, false);
      if (!fields || fields->size() != 2 || record.size() != 1)
        return std::nullopt;
      // PATHPULSE cannot set a limit above the delay in force at the
      // point of annotation (32.5, 32.7).
      auto set = [&](auto &bank, auto value, uint16_t &annotated) {
        if (!value)
          return;
        for (auto [limit, delay] : llvm::zip_equal(bank, delays))
          limit = delay ? std::min(value, delay) : value;
        annotated = 0xfff;
      };
      set(reject, (*fields)[0], annotatedReject);
      set(error, (*fields)[1], annotatedError);
    } else if (auto limits = record.getAs<ArrayAttr>("percent")) {
      if (limits.size() != 2 || record.size() != 1)
        return std::nullopt;
      const std::array banks{&reject, &error};
      std::array flags{&annotatedReject, &annotatedError};
      for (auto [field, bank, annotated] :
           llvm::zip_equal(limits, banks, flags)) {
        if (isa<UnitAttr>(field))
          continue;
        auto string = dyn_cast<StringAttr>(field);
        auto ratio =
            string ? parseSDFPulsePercent(string.getValue()) : std::nullopt;
        if (!ratio)
          return std::nullopt;
        // PATHPULSEPERCENT is relative to the delay when it is applied.
        for (auto [delay, limit] : llvm::zip_equal(delays, *bank))
          if (!scale(delay, *ratio, limit))
            return std::nullopt;
        *annotated = 0xfff;
      }
    } else if (auto label = record.getAs<DenseI64ArrayAttr>("label")) {
      ArrayRef<int64_t> fields = label.asArrayRef();
      if (record.size() != 1 || fields.empty() || fields.front() <= 0 ||
          fields.front() >= (1 << 14))
        return std::nullopt;
      auto mask = static_cast<unsigned>(fields.front());
      size_t next = 1;
      for (unsigned index = 0; index != 14; ++index) {
        if (!(mask & (1u << index)))
          continue;
        if (next == fields.size() || fields[next] < -1)
          return std::nullopt;
        int64_t value = fields[next++];
        std::optional<int64_t> frozen =
            value < 0 ? std::nullopt : std::optional(value);
        if (index < delays.size()) {
          delays[index] = frozen;
          // A source default follows the reevaluated delay. Earlier
          // numeric SDF pulse annotations retain their values.
          if (!sourcePulse && ((!(annotatedReject & (1u << index)) &&
                                !scale(frozen, rejectRatio, reject[index])) ||
                               (!(annotatedError & (1u << index)) &&
                                !scale(frozen, errorRatio, error[index]))))
            return std::nullopt;
          continue;
        }
        if (!sourcePulse)
          return std::nullopt;
        auto &limits = index == delays.size() ? reject : error;
        uint16_t annotated =
            index == delays.size() ? annotatedReject : annotatedError;
        for (unsigned transition = 0; transition != limits.size(); ++transition)
          if (!(annotated & (1u << transition)))
            limits[transition] = frozen;
      }
      if (next != fields.size())
        return std::nullopt;
    } else {
      return std::nullopt;
    }
  }
  ReplayedPathTiming result;
  result.annotatedLimits = annotatedReject | uint32_t(annotatedError) << 12;
  for (unsigned index = 0; index != delays.size(); ++index) {
    if (!delays[index] || !reject[index] || !error[index] ||
        *reject[index] < 0 || *error[index] < *reject[index])
      return std::nullopt;
    result.delays[index] = *delays[index];
    result.reject[index] = *reject[index];
    result.error[index] = *error[index];
  }
  return result;
}

static bool fitsPathArity(const PathBank &bank, size_t arity) {
  return arity == bank.size() ||
         timing::expandPathDelays(bank.data(), arity) == bank;
}

static bool fitsPathArity(const ReplayedPathTiming &bank, size_t arity) {
  return fitsPathArity(bank.delays, arity) &&
         fitsPathArity(bank.reject, arity) && fitsPathArity(bank.error, arity);
}

constexpr std::array<size_t, 5> pathArities{1, 2, 3, 6, 12};

} // namespace

void DesignPreparation::prepareInterconnectDelays() {
  if (!hasTimingPaths)
    return;
  auto percent = [&](IntegerAttr attr) { return attr ? attr.getUInt() : 100; };
  const uint64_t rejectPercent =
      percent(sim::get<sim::metadata::PulseRejectPercent>(module));
  const uint64_t errorPercent =
      percent(sim::get<sim::metadata::PulseErrorPercent>(module));
  semanticRoot->walk([&](semantic::SVPortConnectionOp connection) {
    auto plan = connection->getAttrOfType<ArrayAttr>("sdf_interconnect");
    auto output = connection.getInternalPath();
    if (!plan || !output)
      return;
    auto descriptor = descriptors.find(*output);
    auto width = descriptor == descriptors.end()
                     ? std::nullopt
                     : sim::getPackedWidth(descriptor->second.type);
    auto timing = replaySDFPulsePlan(plan, designPrecisionFs, std::nullopt,
                                     rejectPercent, errorPercent);
    if (!width || !timing) {
      emitError(getSemanticLocation(connection))
          << "cannot apply the SDF interconnect delay of this port";
      invalid = true;
      return;
    }
    SimpleTimingPath path{connection, {}, {output->str(), *width, 0, *width, 0}};
    path.delays.assign(timing->delays.begin(), timing->delays.end());
    path.pulseRejectLimits.assign(timing->reject.begin(), timing->reject.end());
    path.pulseErrorLimits.assign(timing->error.begin(), timing->error.end());
    path.annotatedLimits = timing->annotatedLimits;
    if (auto global = sim::get<sim::metadata::PulseOnDetect>(module))
      path.pulseOnDetect = global.getValue();
    if (auto global = sim::get<sim::metadata::PulseShowCancelled>(module))
      path.pulseShowCancelled = global.getValue();
    simpleTimingPaths[*output].push_back(std::move(path));
  });
}

void DesignPreparation::prepareNetTopologyAndTiming() {
  // IEEE 1800-2023 31.9.4: without negative timing checks, and for a check with
  // no negative limit, the delayed reference and data signals are copies of the
  // originals. Those of a negative check already have drivers (31.9.1).
  SmallVector<semantic::SVSystemTimingCheckSymbolOp> delayedSignalCopies;
  negativeChecksEnabled =
      !sim::has<sim::metadata::NoNegativeTimingChecks>(module);
  if (hasTimingChecks)
    semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
      bool negative = check->hasAttr("talos.negative_timing_check");
      if (negative && !negativeChecksEnabled) {
        // The checks are off: a negative limit then bounds nothing (31.9.4).
        if (auto times = check->getAttrOfType<DenseI64ArrayAttr>(
                "timing_check_arg_time_fs")) {
          SmallVector<int64_t> clamped(times.asArrayRef());
          for (int64_t &time : clamped)
            time = std::max<int64_t>(time, 0);
          check->setAttr("timing_check_arg_time_fs",
                         builder.getDenseI64ArrayAttr(clamped));
        }
        check->removeAttr("talos.negative_timing_check");
        negative = false;
      }
      if (check->hasAttr("talos.delayed_signal_args"))
        delayedSignalCopies.push_back(check);
    });
  if (invalid)
    return abort();

  HighZMasks highZMasks(semanticRoot, semanticSymbols, descriptors,
                        enableVPITimingWrites);
  llvm::DenseSet<uint64_t> timingPathOutputNets;
  if (hasTimingPaths && highZMasks.hasTwoStates()) {
    auto recordOutput = [&](DictionaryAttr terminal) {
      auto path = terminal ? terminal.getAs<StringAttr>("path") : StringAttr{};
      if (!path)
        return;
      if (auto it = descriptors.find(path.getValue());
          it != descriptors.end() &&
          it->second.kind == DescriptorInfo::Kind::Net)
        timingPathOutputNets.insert(it->second.id);
    };
    semanticRoot->walk([&](semantic::SVTimingPathSymbolOp path) {
      if (!path->hasAttr("talos.simple_timing_path"))
        return;
      if (auto pairs = path->getAttrOfType<ArrayAttr>("timing_port_pairs")) {
        for (Attribute pair : pairs)
          if (auto dict = dyn_cast<DictionaryAttr>(pair))
            recordOutput(dict.getAs<DictionaryAttr>("output"));
      } else {
        recordOutput(
            path->getAttrOfType<DictionaryAttr>("timing_output_terminal"));
      }
    });
  }
  FailureOr<ContinuousDriverMap> preparedNetTopology = materializeNetTopology(
      sourceUnits, portAliases, delayedSignalCopies, semanticSymbols,
      descriptors, scopes, highZMasks, builder,
      hasTimingPaths ? &netNames : nullptr,
      timingPathOutputNets.empty() ? nullptr : &timingPathOutputNets);
  if (failed(preparedNetTopology))
    return abort();
  continuousDrivers = std::move(*preparedNetTopology);

  // Source terminal occurrences survive net collapsing and paired-bank driver
  // planning. Bind only a complete scalar contribution; no ordinal or display
  // path is used to infer which physical driver belongs to an output.
  llvm::DenseMap<Operation *, SmallVector<const DriverInfo *>> terminalDrivers;
  for (const auto &entry : continuousDrivers)
    for (const DriverInfo &driver : entry.second)
      if (driver.primitiveTerminalSource)
        terminalDrivers[driver.primitiveTerminalSource].push_back(&driver);
  SmallVector<std::pair<Operation *, FlatSymbolRefAttr>> terminalOrder(
      primitiveTerminals.begin(), primitiveTerminals.end());
  llvm::sort(terminalOrder, [](const auto &left, const auto &right) {
    return left.second.getValue() < right.second.getValue();
  });
  for (const auto &terminal : terminalOrder) {
    auto found = terminalDrivers.find(terminal.first);
    if (found == terminalDrivers.end())
      continue;
    auto &drivers = found->second;
    if (drivers.empty() || drivers.size() > 2 ||
        drivers.front()->drivenWidth != 1 ||
        drivers.front()->drivenLow > UINT32_MAX)
      continue;
    const DriverInfo *low = drivers.front(), *high = nullptr;
    if (drivers.size() == 2) {
      if (low->strengthBank == 1)
        std::swap(drivers[0], drivers[1]);
      low = drivers[0];
      high = drivers[1];
      if (low->strengthBank != 0 || high->strengthBank != 1 ||
          high->drivenLow != low->drivenLow || high->drivenWidth != 1)
        continue;
    } else if (low->strengthBank)
      continue;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimVPITerminalDriverBindingOp::create(
        builder, getSemanticLocation(terminal.first), terminal.second,
        builder.getI64IntegerAttr(low->descriptor.id),
        high ? builder.getI64IntegerAttr(high->descriptor.id) : IntegerAttr{},
        builder.getI64IntegerAttr(low->drivenLow));
  }

  // IEEE 1800-2017 Clause 30 module paths delay changes produced by a path's
  // source before publishing them at its destination. Unconditional paths
  // with one effective tuple are exactly an inertial delay on the already
  // isolated continuous driver. Conditional and overlapping paths instead
  // freeze a small rule set that lowering expands into straight-line selects;
  // the scheduler never interprets or scans a path table.
  struct PulseStyleRange {
    uint64_t low;
    uint64_t width;
    int32_t kind;
  };
  llvm::DenseMap<Operation *, llvm::StringMap<SmallVector<PulseStyleRange, 2>>>
      pulseStyles;
  semanticRoot->walk([&](semantic::SVPulseStyleSymbolOp style) {
    auto kind = style->getAttrOfType<IntegerAttr>("pulse_style_kind");
    auto terminals = style->getAttrOfType<ArrayAttr>("pulse_style_terminals");
    if (!kind || kind.getInt() < 0 || kind.getInt() > 3 || !terminals) {
      emitError(getSemanticLocation(style))
          << "specify pulse control has malformed frozen terminal data";
      invalid = true;
      return;
    }
    for (Attribute attr : terminals) {
      auto terminal = dyn_cast<DictionaryAttr>(attr);
      auto path = terminal ? terminal.getAs<StringAttr>("path") : StringAttr{};
      auto low = terminal ? terminal.getAs<IntegerAttr>("low") : IntegerAttr{};
      auto width =
          terminal ? terminal.getAs<IntegerAttr>("width") : IntegerAttr{};
      if (!path || !low || low.getInt() < 0 || !width || width.getInt() <= 0) {
        emitError(getSemanticLocation(style))
            << "specify pulse control has malformed frozen terminal data";
        invalid = true;
        return;
      }
      pulseStyles[style->getParentOp()][path.getValue()].push_back(
          {static_cast<uint64_t>(low.getInt()),
           static_cast<uint64_t>(width.getInt()),
           static_cast<int32_t>(kind.getInt())});
    }
  });

  // IEEE 1800-2017 30.7.1: a path-specific PATHPULSE$ overrides the
  // module-wide value; either overrides the default limits inherited from the
  // path delay. SDF gets the final precedence later under 30.7.3 and 32.5.
  struct PathPulseLimit {
    StringRef source;
    StringRef destination;
    int64_t reject;
    int64_t error;
    DenseI64ArrayAttr corners;
    bool invariant;
    bool exactTerminals;

    AuthoredPulseSeed atCorner(unsigned corner) const {
      if (invariant)
        return {reject, error};
      if (!corners)
        return {};
      auto known = [](int64_t value) -> std::optional<int64_t> {
        return value < 0 ? std::nullopt : std::optional(value);
      };
      auto values = corners.asArrayRef();
      return {known(values[corner * 2]), known(values[corner * 2 + 1])};
    }
  };
  auto pulseOwner = [](Operation *operation) -> Operation * {
    if (auto instance =
            operation->getParentOfType<semantic::SVInstanceBodySymbolOp>())
      return instance.getOperation();
    return operation->getParentOp();
  };
  llvm::DenseMap<Operation *, SmallVector<PathPulseLimit, 2>> pathPulseLimits;
  semanticRoot->walk([&](semantic::SVSpecparamSymbolOp specparam) {
    auto name = specparam->getAttrOfType<StringAttr>("path_pulse_name");
    auto reject = specparam->getAttrOfType<IntegerAttr>("path_pulse_reject_fs");
    auto error = specparam->getAttrOfType<IntegerAttr>("path_pulse_error_fs");
    if (!name ||
        isa<semantic::SVInstanceBodySymbolOp>(specparam->getParentOp()))
      return;
    if (!reject || reject.getInt() < 0 || !error || error.getInt() < 0 ||
        error.getInt() < reject.getInt()) {
      emitError(getSemanticLocation(specparam))
          << "PATHPULSE$ reject and error limits must be static, nonnegative, "
             "and ordered";
      invalid = true;
      return;
    }
    StringRef suffix = name.getValue();
    if (!suffix.consume_front("PATHPULSE$")) {
      specparam.emitError("malformed PATHPULSE$ declaration");
      invalid = true;
      return;
    }
    auto corners =
        specparam->getAttrOfType<DenseI64ArrayAttr>("path_pulse_corners_fs");
    bool invariant = specparam->hasAttr("path_pulse_invariant");
    if (corners && (invariant || corners.size() != 6 ||
                    llvm::any_of(corners.asArrayRef(),
                                 [](int64_t value) { return value < -1; }))) {
      specparam.emitError("invalid PATHPULSE$ corner limits");
      invalid = true;
      return;
    }
    auto input = specparam->getAttrOfType<StringAttr>("path_pulse_input");
    auto output = specparam->getAttrOfType<StringAttr>("path_pulse_output");
    if (bool(input) != bool(output) ||
        (input && (suffix.empty() || input.getValue().empty() ||
                   output.getValue().empty()))) {
      specparam.emitError("invalid PATHPULSE$ terminal metadata");
      invalid = true;
      return;
    }
    StringRef source;
    StringRef destination;
    if (input) {
      source = input.getValue();
      destination = output.getValue();
    } else if (!suffix.empty()) {
      auto split = suffix.split('$');
      if (split.first.empty() || split.second.empty()) {
        emitError(getSemanticLocation(specparam))
            << "PATHPULSE$ path name is malformed";
        invalid = true;
        return;
      }
      source = split.first;
      destination = split.second;
    }
    pathPulseLimits[pulseOwner(specparam)].push_back(
        {source, destination, reject.getInt(), error.getInt(), corners,
         invariant, bool(input)});
  });

  auto preparePath = [&](semantic::SVTimingPathSymbolOp path,
                         DictionaryAttr pair, bool reflect) {
    if (!path->hasAttr("talos.simple_timing_path"))
      return;
    auto inputs = path->getAttrOfType<ArrayAttr>("timing_input_terminals");
    auto output = path->getAttrOfType<DictionaryAttr>("timing_output_terminal");
    auto timing = pair ? pair : path->getAttrDictionary();
    auto firstInput = inputs;
    auto firstOutput = output;
    if (pair) {
      inputs = builder.getArrayAttr({pair.get("input")});
      output = pair.getAs<DictionaryAttr>("output");
    }
    auto polarity = path->getAttrOfType<IntegerAttr>("timing_polarity");
    auto edgeIdentifier =
        path->getAttrOfType<IntegerAttr>("timing_edge_identifier");
    auto edgePolarity =
        path->getAttrOfType<IntegerAttr>("timing_edge_polarity");
    bool edgeSensitive = path->hasAttr("timing_edge_sensitive");
    int64_t edgeIdentifierValue = edgeIdentifier ? edgeIdentifier.getInt() : 0;
    int64_t edgePolarityValue = edgePolarity ? edgePolarity.getInt() : 0;
    auto delays = timing.getAs<DenseI64ArrayAttr>("timing_delay_fs");
    if (!inputs || inputs.empty() || !output || !polarity ||
        polarity.getInt() < 0 || polarity.getInt() > 2 ||
        edgeIdentifierValue < 0 || edgeIdentifierValue > 3 ||
        edgePolarityValue < 0 || edgePolarityValue > 2 ||
        (!edgeSensitive &&
         (edgeIdentifierValue != 0 || edgePolarityValue != 0)) ||
        !delays ||
        (delays.size() != 1 && delays.size() != 2 && delays.size() != 3 &&
         delays.size() != 6 && delays.size() != 12)) {
      emitError(getSemanticLocation(path))
          << "simple specify path is missing frozen terminal or delay data";
      invalid = true;
      return;
    }
    auto parseTerminal = [&](Attribute attr) -> std::optional<TimingTerminal> {
      auto terminal = dyn_cast<DictionaryAttr>(attr);
      auto terminalPath =
          terminal ? terminal.getAs<StringAttr>("path") : StringAttr{};
      auto rootWidth =
          terminal ? terminal.getAs<IntegerAttr>("root_width") : IntegerAttr{};
      auto low = terminal ? terminal.getAs<IntegerAttr>("low") : IntegerAttr{};
      auto width =
          terminal ? terminal.getAs<IntegerAttr>("width") : IntegerAttr{};
      auto lsb = terminal ? terminal.getAs<IntegerAttr>("lsb") : IntegerAttr{};
      if (!terminalPath || !rootWidth || rootWidth.getInt() <= 0 || !low ||
          low.getInt() < 0 || !width || width.getInt() <= 0 ||
          (edgeSensitive && (!lsb || lsb.getInt() < 0)) ||
          static_cast<uint64_t>(low.getInt()) >=
              static_cast<uint64_t>(rootWidth.getInt()) ||
          static_cast<uint64_t>(width.getInt()) >
              static_cast<uint64_t>(rootWidth.getInt()) -
                  static_cast<uint64_t>(low.getInt()))
        return std::nullopt;
      uint64_t lsbValue = lsb ? static_cast<uint64_t>(lsb.getInt())
                              : static_cast<uint64_t>(low.getInt());
      if (lsbValue < static_cast<uint64_t>(low.getInt()) ||
          lsbValue >= static_cast<uint64_t>(low.getInt()) +
                          static_cast<uint64_t>(width.getInt()))
        return std::nullopt;
      return TimingTerminal{terminalPath.getValue().str(),
                            static_cast<uint64_t>(rootWidth.getInt()),
                            static_cast<uint64_t>(low.getInt()),
                            static_cast<uint64_t>(width.getInt()), lsbValue};
    };
    SmallVector<TimingTerminal, 2> inputPaths;
    for (Attribute attr : inputs) {
      std::optional<TimingTerminal> input = parseTerminal(attr);
      if (!input) {
        emitError(getSemanticLocation(path))
            << "simple specify path has malformed terminal data";
        invalid = true;
        return;
      }
      inputPaths.push_back(std::move(*input));
    }
    std::optional<TimingTerminal> outputTerminal = parseTerminal(output);
    if (!outputTerminal) {
      emitError(getSemanticLocation(path))
          << "simple specify path has malformed output terminal data";
      invalid = true;
      return;
    }
    auto pathOperands = getSpecifyPathOperands(path);
    bool ifnone = path->hasAttr("timing_ifnone");
    if (!pathOperands) {
      emitError(getSemanticLocation(path))
          << "simple conditional specify path has malformed condition data";
      invalid = true;
      return;
    }
    auto connectionFull =
        path->getAttrOfType<BoolAttr>("timing_connection_full");
    if (!connectionFull) {
      emitError(getSemanticLocation(path))
          << "simple specify path has no frozen connection kind";
      invalid = true;
      return;
    }
    bool full = connectionFull.getValue();
    SmallVector<int64_t, 12> normalizedDelays(delays.asArrayRef());
    auto globalReject = sim::get<sim::metadata::PulseRejectPercent>(module);
    auto globalError = sim::get<sim::metadata::PulseErrorPercent>(module);
    uint64_t pulsePrecision = designPrecisionFs;
    if (auto instance =
            path->getParentOfType<semantic::SVInstanceBodySymbolOp>())
      if (auto scale =
              instance->getAttrOfType<IntegerAttr>("time_precision_fs"))
        pulsePrecision = getUnsigned64(scale).value_or(0);
    uint64_t rejectPercent = globalReject ? globalReject.getUInt() : 100;
    uint64_t errorPercent = globalError ? globalError.getUInt() : 100;
    if (!pulsePrecision || rejectPercent > errorPercent || errorPercent > 100) {
      path.emitError("invalid specify path pulse precision or percentages");
      invalid = true;
      return;
    }
    // IEEE 1800-2023 3.14.1, 30.7.2 and 32.7. A path's time precision
    // applies both to its original default limits and to SDF updates.
    auto percentLimits = [&](ArrayRef<int64_t> delays, uint64_t numerator,
                             unsigned fractionalDigits = 2) {
      const std::string digits = std::to_string(numerator);
      SmallVector<int64_t, 12> result;
      result.reserve(delays.size());
      for (int64_t delay : delays)
        result.push_back(
            scaleSDFPulse(delay, pulsePrecision, {digits, fractionalDigits})
                .value_or(-1));
      return result;
    };
    SmallVector<int64_t, 12> rejectLimits, errorLimits;
    auto leafName = [](StringRef value) { return value.rsplit('.').second; };
    const PathPulseLimit *selectedPulse = nullptr;
    auto ownerPulses = pathPulseLimits.find(pulseOwner(path));
    if (ownerPulses != pathPulseLimits.end())
      for (const PathPulseLimit &pulse : ownerPulses->second) {
        StringRef source = cast<DictionaryAttr>(firstInput[0])
                               .getAs<StringAttr>("path")
                               .getValue(),
                  destination =
                      firstOutput.getAs<StringAttr>("path").getValue();
        if (!pulse.exactTerminals) {
          source = leafName(source);
          destination = leafName(destination);
        }
        bool matches =
            pulse.source.empty() ||
            (source == pulse.source && destination == pulse.destination);
        if (matches && (!selectedPulse || !pulse.source.empty()))
          selectedPulse = &pulse;
      }
    auto sdfPlan = timing.getAs<ArrayAttr>("sdf_pulse_plan");
    // Legacy semantic IR can already contain selected scalar SDF limits.
    auto sdfReject = timing.getAs<IntegerAttr>("sdf_pulse_reject_fs");
    auto sdfError = timing.getAs<IntegerAttr>("sdf_pulse_error_fs");
    auto sdfRejectPercent =
        timing.getAs<IntegerAttr>("sdf_pulse_reject_millipercent");
    auto sdfErrorPercent =
        timing.getAs<IntegerAttr>("sdf_pulse_error_millipercent");
    std::optional<ReplayedPathTiming> sdfTiming;
    if (sdfPlan) {
      std::optional<AuthoredPulseSeed> sourcePulse;
      if (selectedPulse)
        sourcePulse =
            AuthoredPulseSeed{selectedPulse->reject, selectedPulse->error};
      sdfTiming = replaySDFPulsePlan(sdfPlan, pulsePrecision, sourcePulse,
                                     rejectPercent, errorPercent);
      if (!sdfTiming || sdfTiming->delays !=
                            timing::expandPathDelays(normalizedDelays.data(),
                                                     normalizedDelays.size())) {
        path.emitError("cannot replay SDF module-path delays and pulse limits");
        invalid = true;
        return;
      }
      size_t count = *llvm::find_if(pathArities, [&](size_t arity) {
        return fitsPathArity(*sdfTiming, arity);
      });
      normalizedDelays.assign(sdfTiming->delays.begin(),
                              sdfTiming->delays.begin() + count);
      rejectLimits.assign(sdfTiming->reject.begin(),
                          sdfTiming->reject.begin() + count);
      errorLimits.assign(sdfTiming->error.begin(),
                         sdfTiming->error.begin() + count);
    } else {
      auto selectLimits = [&](IntegerAttr absolute, IntegerAttr percentage,
                              int64_t authored, uint64_t defaultPercent,
                              SmallVectorImpl<int64_t> &limits) {
        if (percentage) {
          uint64_t value = percentage.getUInt();
          if (value > 100000)
            return false;
          limits = percentLimits(normalizedDelays, value, 5);
        } else if (absolute || selectedPulse) {
          limits.assign(normalizedDelays.size(),
                        absolute ? absolute.getInt() : authored);
        } else {
          limits = percentLimits(normalizedDelays, defaultPercent);
        }
        return true;
      };
      if (!selectLimits(sdfReject, sdfRejectPercent,
                        selectedPulse ? selectedPulse->reject : 0,
                        rejectPercent, rejectLimits) ||
          !selectLimits(sdfError, sdfErrorPercent,
                        selectedPulse ? selectedPulse->error : 0, errorPercent,
                        errorLimits)) {
        path.emitError("invalid SDF path pulse percentages");
        invalid = true;
        return;
      }
      for (auto [reject, error] : llvm::zip_equal(rejectLimits, errorLimits))
        if (reject < 0 || error < reject) {
          path.emitError(
              "path reject and error limits must be nonnegative and ordered");
          invalid = true;
          return;
        }
    }
    if (reflect && preserveVPIMethodBindings &&
        path->hasAttr("timing_source_terminals")) {
      // Freeze the effective banks on the authored path before splitting the
      // executable rules by pulse style, output bit range, or driver.
      auto ticks = [&](ArrayRef<int64_t> femtoseconds) -> DenseI64ArrayAttr {
        SmallVector<int64_t, 12> values;
        for (int64_t value : femtoseconds) {
          if (value < 0 || uint64_t(value) % designPrecisionFs)
            return {};
          values.push_back(uint64_t(value) / designPrecisionFs);
        }
        return builder.getDenseI64ArrayAttr(values);
      };
      auto corners =
          path->getAttrOfType<DenseI64ArrayAttr>("timing_delay_corners_fs");
      const int64_t compactCornerCount = 3 * delays.size();
      if (corners && corners.size() != compactCornerCount &&
          corners.size() != 36) {
        path.emitError("module-path timing corner arity does not match");
        invalid = true;
        return;
      }
      bool delayInvariant = path->hasAttr("timing_delay_invariant");
      bool legacyPulseOverrides = sdfReject || sdfError || sdfRejectPercent ||
                                  sdfErrorPercent ||
                                  path->hasAttr("sdf_unselected_pulse_limits");
      std::optional<std::array<ReplayedPathTiming, 3>> pathTimingCorners;
      auto delaysAt = [&](unsigned corner) -> ArrayRef<int64_t> {
        if (!corners)
          return normalizedDelays;
        size_t arity = corners.size() / 3;
        return corners.asArrayRef().slice(corner * arity, arity);
      };
      auto plans = timing.getAs<ArrayAttr>("sdf_pulse_corner_plans");
      if (sdfTiming && plans && (corners || delayInvariant)) {
        auto selected =
            plans.size() == 4 ? dyn_cast<IntegerAttr>(plans[0]) : IntegerAttr{};
        if (!selected || !selected.getType().isSignlessInteger(32) ||
            selected.getUInt() >= 3 ||
            !isa<UnitAttr>(plans[1 + selected.getUInt()])) {
          path.emitError("invalid SDF pulse corner plans");
          invalid = true;
          return;
        }
        auto &replayed = pathTimingCorners.emplace();
        for (unsigned index = 0; index != replayed.size(); ++index) {
          Attribute candidate = plans[index + 1];
          auto plan = isa<UnitAttr>(candidate) ? sdfPlan
                                               : dyn_cast<ArrayAttr>(candidate);
          std::optional<AuthoredPulseSeed> seed;
          if (selectedPulse)
            seed = selectedPulse->atCorner(index);
          auto result = index == selected.getUInt()
                            ? sdfTiming
                            : replaySDFPulsePlan(plan, pulsePrecision, seed,
                                                 rejectPercent, errorPercent);
          auto expected = delaysAt(index);
          if (!result ||
              result->delays !=
                  timing::expandPathDelays(expected.data(), expected.size())) {
            pathTimingCorners.reset();
            break;
          }
          replayed[index] = *result;
        }
      } else if (!sdfPlan && selectedPulse && !legacyPulseOverrides &&
                 (corners || delayInvariant)) {
        auto &retained = pathTimingCorners.emplace();
        for (unsigned index = 0; index != retained.size(); ++index) {
          auto pulse = selectedPulse->atCorner(index);
          if (!pulse.reject || !pulse.error || *pulse.reject > *pulse.error) {
            pathTimingCorners.reset();
            break;
          }
          auto values = delaysAt(index);
          retained[index].delays =
              timing::expandPathDelays(values.data(), values.size());
          retained[index].reject.fill(*pulse.reject);
          retained[index].error.fill(*pulse.error);
        }
      }
      // Alternate corners can require explicit transitions even when the
      // active executable rule retains its compact representation.
      size_t count = normalizedDelays.size();
      size_t reflectionArity =
          corners && size_t(corners.size()) != 3 * count ? 12 : count;
      if (sdfTiming || pathTimingCorners) {
        const size_t delayArity = corners ? corners.size() / 3 : count;
        ReplayedPathTiming active{
            timing::expandPathDelays(normalizedDelays.data(), count),
            timing::expandPathDelays(rejectLimits.data(), count),
            timing::expandPathDelays(errorLimits.data(), count)};
        reflectionArity = *llvm::find_if(pathArities, [&](size_t arity) {
          if (!fitsPathArity(active, arity))
            return false;
          if (pathTimingCorners)
            return llvm::all_of(*pathTimingCorners, [&](const auto &corner) {
              return fitsPathArity(corner, arity);
            });
          // Delay-only alternatives can remain available when a pulse
          // corner depends on an unavailable authored limit.
          if (corners)
            for (unsigned index = 0; index != 3; ++index)
              if (!fitsPathArity(
                      timing::expandPathDelays(corners.asArrayRef().data() +
                                                   index * delayArity,
                                               delayArity),
                      arity))
                return false;
          return true;
        });
      }
      auto reflected = [&](ArrayRef<int64_t> bank) -> DenseI64ArrayAttr {
        if (bank.size() == reflectionArity)
          return ticks(bank);
        auto expanded = timing::expandPathDelays(bank.data(), bank.size());
        return ticks(ArrayRef(expanded).take_front(reflectionArity));
      };
      auto active = reflected(normalizedDelays);
      auto reject = reflected(rejectLimits);
      auto error = reflected(errorLimits);
      if (!active || !reject || !error) {
        path.emitError("module-path timing is not in design precision ticks");
        invalid = true;
        return;
      }
      bool defaultPulse = !selectedPulse && !sdfPlan && !legacyPulseOverrides;
      bool pulseInvariant = delayInvariant && defaultPulse;
      DenseI64ArrayAttr delayCorners, rejectCorners, errorCorners;
      if (corners) {
        SmallVector<int64_t, 36> values;
        size_t arity = corners.size() / 3;
        for (unsigned index = 0; index != 3; ++index) {
          auto valuesAtCorner =
              corners.asArrayRef().slice(index * arity, arity);
          if (arity == reflectionArity) {
            llvm::append_range(values, valuesAtCorner);
          } else {
            auto expanded =
                timing::expandPathDelays(valuesAtCorner.data(), arity);
            llvm::append_range(values,
                               ArrayRef(expanded).take_front(reflectionArity));
          }
        }
        delayCorners = ticks(values);
        if (!delayCorners) {
          path.emitError(
              "module-path timing corner is not in design precision ticks");
          invalid = true;
          return;
        }
        if (defaultPulse) {
          rejectCorners = ticks(percentLimits(values, rejectPercent));
          errorCorners = ticks(percentLimits(values, errorPercent));
        }
      }
      if (pathTimingCorners) {
        PathBank activeReject =
            timing::expandPathDelays(rejectLimits.data(), count);
        PathBank activeError =
            timing::expandPathDelays(errorLimits.data(), count);
        pulseInvariant =
            (delayInvariant || (reject != active && error != active)) &&
            llvm::all_of(*pathTimingCorners, [&](const auto &corner) {
              return corner.reject == activeReject &&
                     corner.error == activeError;
            });
        if (!pulseInvariant) {
          SmallVector<int64_t, 36> rejects, errors;
          for (const auto &corner : *pathTimingCorners) {
            llvm::append_range(
                rejects, ArrayRef(corner.reject).take_front(reflectionArity));
            llvm::append_range(
                errors, ArrayRef(corner.error).take_front(reflectionArity));
          }
          rejectCorners = ticks(rejects);
          errorCorners = ticks(errors);
          if (!rejectCorners || !errorCorners) {
            path.emitError("pulse corner is not in design precision ticks");
            invalid = true;
            return;
          }
        }
      }
      auto timing = sim::VPIPathTimingAttr::getChecked(
          [&] { return path.emitError(); }, builder.getContext(), active,
          reject == active ? DenseI64ArrayAttr{} : reject,
          error == active ? DenseI64ArrayAttr{} : error, delayInvariant,
          pulseInvariant, delayCorners, rejectCorners, errorCorners);
      if (!timing) {
        invalid = true;
        return;
      }
      path->setAttr("vpi_path_timing", timing);
    }
    SmallVector<uint64_t, 6> pulseBoundaries{
        outputTerminal->low, outputTerminal->low + outputTerminal->width};
    ArrayRef<PulseStyleRange> outputStyles;
    if (auto styles = pulseStyles.find(path->getParentOp());
        styles != pulseStyles.end()) {
      auto found = styles->second.find(outputTerminal->path);
      if (found != styles->second.end()) {
        outputStyles = found->second;
        for (const PulseStyleRange &style : outputStyles) {
          uint64_t pathEnd = outputTerminal->low + outputTerminal->width;
          uint64_t styleEnd = style.low + style.width;
          if (style.low >= pathEnd || outputTerminal->low >= styleEnd)
            continue;
          pulseBoundaries.push_back(std::max(style.low, outputTerminal->low));
          pulseBoundaries.push_back(std::min(styleEnd, pathEnd));
        }
      }
    }
    llvm::sort(pulseBoundaries);
    pulseBoundaries.erase(
        std::unique(pulseBoundaries.begin(), pulseBoundaries.end()),
        pulseBoundaries.end());
    for (auto [segmentLow, segmentEnd] :
         llvm::zip(ArrayRef<uint64_t>(pulseBoundaries).drop_back(),
                   ArrayRef<uint64_t>(pulseBoundaries).drop_front())) {
      if (segmentLow == segmentEnd)
        continue;
      bool pulseOnDetect = false;
      bool pulseShowCancelled = false;
      for (const PulseStyleRange &style : outputStyles) {
        if (style.low > segmentLow || style.low + style.width < segmentEnd)
          continue;
        if (style.kind == 0)
          pulseOnDetect = false;
        else if (style.kind == 1)
          pulseOnDetect = true;
        else if (style.kind == 2)
          pulseShowCancelled = true;
        else
          pulseShowCancelled = false;
      }
      // IEEE 1800-2017 30.7.4.1-.2 gives invocation controls precedence over
      // specify-block declarations. Preserve that precedence after range
      // splitting so it cannot vary accidentally across packed output bits.
      if (auto global = sim::get<sim::metadata::PulseOnDetect>(module))
        pulseOnDetect = global.getValue();
      if (auto global = sim::get<sim::metadata::PulseShowCancelled>(module))
        pulseShowCancelled = global.getValue();
      TimingTerminal segment = *outputTerminal;
      segment.low = segmentLow;
      segment.width = segmentEnd - segmentLow;
      SmallVector<TimingTerminal, 2> segmentInputs = inputPaths;
      // IEEE 1800-2017 30.7.4 attaches style to each declared path output.
      // Split only at static style boundaries so packed execution remains a
      // few ordinary rules.  For a parallel path, Clause 30.3 maps source and
      // destination bits positionally; a full or edge-sensitive path retains
      // its complete source terminal for every destination segment.
      if (!full && !edgeSensitive) {
        uint64_t delta = segmentLow - outputTerminal->low;
        for (TimingTerminal &input : segmentInputs) {
          input.low += delta;
          input.width = segment.width;
          input.lsb = input.low;
        }
      }
      simpleTimingPaths[outputTerminal->path].push_back(
          {path, segmentInputs, segment, full,
           static_cast<int32_t>(polarity.getInt()), edgeSensitive,
           static_cast<int32_t>(edgeIdentifierValue),
           static_cast<int32_t>(edgePolarityValue), normalizedDelays,
           rejectLimits, errorLimits, pulseOnDetect, pulseShowCancelled,
           pathOperands->condition, ifnone,
           sdfTiming ? sdfTiming->annotatedLimits
                     : (sdfReject || sdfRejectPercent ? 0xfffu : 0u) |
                           (sdfError || sdfErrorPercent ? 0xfff000u : 0u)});
    }
  };
  semanticRoot->walk([&](semantic::SVTimingPathSymbolOp path) {
    if (auto pairs = path->getAttrOfType<ArrayAttr>("timing_port_pairs")) {
      for (auto [index, pair] : llvm::enumerate(pairs))
        preparePath(path, cast<DictionaryAttr>(pair), index == 0);
    } else {
      preparePath(path, {}, true);
    }
  });
  prepareInterconnectDelays();

  // Negative combined timing checks need one delayed copy per original
  // terminal across the complete design instance.  Solve that inventory here,
  // before isolated timing actors are formed; no runtime timing-check table or
  // name lookup is needed after these descriptor IDs are frozen.
  struct NegativeTimingCheckPlan {
    semantic::SVSystemTimingCheckSymbolOp check;
    int32_t kind = 0;
    unsigned reference = 0;
    unsigned data = 0;
    int64_t limit0 = 0;
    int64_t limit1 = 0;
  };
  SmallVector<NegativeTimingCheckPlan> negativeChecks;
  using NegativeTerminalKey = std::pair<unsigned, uint64_t>;
  llvm::DenseMap<NegativeTerminalKey, unsigned> negativeTerminalIndices;
  constexpr size_t maxNegativeTimingChecks = 65536;
  constexpr size_t maxNegativeTimingTerminals = 65536;
  constexpr uint64_t maxNegativeTimingRelaxations = 16 * 1024 * 1024;

  auto timingEvent = [](semantic::SVSystemTimingCheckSymbolOp check,
                        unsigned argument) -> Operation * {
    auto children = check->getAttrOfType<DenseI64ArrayAttr>(
        "timing_check_arg_expression_children");
    SmallVector<Operation *> roots = getChildren(check);
    if (!children || argument >= children.size())
      return nullptr;
    int64_t child = children[argument];
    if (child < 0 || static_cast<size_t>(child) >= roots.size())
      return nullptr;
    return roots[child];
  };
  auto timingEventPath = [&](semantic::SVSystemTimingCheckSymbolOp check,
                             unsigned argument) -> std::optional<StringRef> {
    Operation *expression = timingEvent(check, argument);
    if (!expression)
      return std::nullopt;
    while (isa<semantic::SVConversionExpressionOp>(expression)) {
      SmallVector<Operation *> nested = getChildren(expression);
      if (nested.size() != 1)
        return std::nullopt;
      expression = nested.front();
    }
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
      return named.getReferencedPath();
    if (auto hierarchical =
            dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression))
      return hierarchical.getReferencedPath();
    return std::nullopt;
  };
  auto terminalKey = [&](StringRef path) -> std::optional<NegativeTerminalKey> {
    auto descriptor = descriptors.find(path);
    if (descriptor == descriptors.end())
      return std::nullopt;
    return NegativeTerminalKey{static_cast<unsigned>(descriptor->second.kind),
                               descriptor->second.id};
  };
  auto isWholeTimingTerminal = [&](StringRef path) {
    auto descriptor = descriptors.find(path);
    return descriptor != descriptors.end() &&
           (descriptor->second.kind == DescriptorInfo::Kind::Storage ||
            descriptor->second.kind == DescriptorInfo::Kind::Net) &&
           descriptor->second.viewIndices.empty() &&
           descriptor->second.viewOffset == 0 &&
           descriptor->second.packedViewOffset == 0 &&
           (!descriptor->second.rootType ||
            descriptor->second.rootType == descriptor->second.type);
  };
  // Slang's semantic timing-check kind order is shared with actor lowering.
  auto timingKind = [](semantic::SVSystemTimingCheckSymbolOp check) {
    auto kind = check->getAttrOfType<IntegerAttr>("timing_check_kind");
    return kind && kind.getType().isSignlessInteger(32)
               ? static_cast<int32_t>(kind.getInt())
               : 0;
  };
  auto isSkewCheck = [&](semantic::SVSystemTimingCheckSymbolOp check) {
    int32_t kind = timingKind(check);
    return kind >= 7 && kind <= 9;
  };
  auto terminalIndex = [&](StringRef path,
                           Location location) -> std::optional<unsigned> {
    auto descriptor = descriptors.find(path);
    if (!isWholeTimingTerminal(path)) {
      emitError(location)
          << "negative timing-check event must name one whole direct packed "
             "storage or net terminal";
      invalid = true;
      return std::nullopt;
    }
    NegativeTerminalKey key{static_cast<unsigned>(descriptor->second.kind),
                            descriptor->second.id};
    auto existing = negativeTerminalIndices.find(key);
    if (existing != negativeTerminalIndices.end())
      return existing->second;
    if (negativeTimingTerminals.size() == maxNegativeTimingTerminals) {
      emitError(location)
          << "negative timing-check delayed-terminal inventory exceeds "
             "the static planning limit";
      invalid = true;
      return std::nullopt;
    }
    std::optional<unsigned> width =
        sim::getPackedWidth(descriptor->second.type);
    if (!width || *width == 0) {
      emitError(location)
          << "negative timing-check event terminal is not packed";
      invalid = true;
      return std::nullopt;
    }
    unsigned index = negativeTimingTerminals.size();
    negativeTerminalIndices[key] = index;
    NegativeTimingDelayedTerminalPlan plan;
    plan.sourcePath = path.str();
    plan.source = descriptor->second;
    negativeTimingTerminals.push_back(std::move(plan));
    return index;
  };
  auto affectedTerminal = [&](StringRef path) {
    auto key = terminalKey(path);
    return key && negativeTerminalIndices.contains(*key);
  };

  semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
    if (!check->hasAttr("talos.negative_timing_check") ||
        check->hasAttr("talos.invalid_negative_timing_window"))
      return;
    if (!sim::has<sim::metadata::BasicTimingCheck>(check))
      return; // PrepareValidation owns the optional-argument diagnostic.
    if (negativeChecks.size() == maxNegativeTimingChecks) {
      emitError(getSemanticLocation(check))
          << "negative timing-check inventory exceeds the static planning "
             "limit";
      invalid = true;
      return;
    }
    int32_t kind = timingKind(check);
    auto times =
        check->getAttrOfType<DenseI64ArrayAttr>("timing_check_arg_time_fs");
    std::optional<StringRef> referencePath = timingEventPath(check, 0);
    std::optional<StringRef> dataPath = timingEventPath(check, 1);
    if ((kind != 3 && kind != 6) || !times || times.size() <= 3 ||
        !referencePath || !dataPath ||
        designPrecisionFs > static_cast<uint64_t>(INT64_MAX) ||
        times[2] % static_cast<int64_t>(designPrecisionFs) != 0 ||
        times[3] % static_cast<int64_t>(designPrecisionFs) != 0) {
      emitError(getSemanticLocation(check))
          << "negative timing check has no exact static direct design-"
             "precision ABI";
      invalid = true;
      return;
    }
    std::optional<unsigned> reference =
        terminalIndex(*referencePath, getSemanticLocation(check));
    std::optional<unsigned> data =
        terminalIndex(*dataPath, getSemanticLocation(check));
    if (!reference || !data)
      return;
    negativeChecks.push_back(
        {check, kind, *reference, *data,
         times[2] / static_cast<int64_t>(designPrecisionFs),
         times[3] / static_cast<int64_t>(designPrecisionFs)});
  });

  if (!negativeChecks.empty() && !invalid) {
    llvm::DenseSet<Operation *> negativeDeclarations;
    for (const NegativeTimingCheckPlan &check : negativeChecks)
      negativeDeclarations.insert(check.check);
    // IEEE 1800-2017 31.9.1 requires every non-skew timing check sharing a
    // delayed terminal to be rebound and adjusted.  This first tranche rejects
    // such a component rather than running the existing actor on an undelayed
    // approximation.
    semanticRoot->walk([&](semantic::SVSystemTimingCheckSymbolOp check) {
      if (negativeDeclarations.contains(check) || isSkewCheck(check))
        return;
      for (unsigned argument : {0u, 1u}) {
        std::optional<StringRef> path = timingEventPath(check, argument);
        if (path && affectedTerminal(*path)) {
          emitError(getSemanticLocation(check))
              << "IEEE 1800-2017 31.9.1 delayed terminal '" << *path
              << "' also participates in another timing-check kind; that "
                 "cross-kind component is not executable yet";
          invalid = true;
          return;
        }
      }
    });
    for (auto &entry : simpleTimingPaths)
      for (const SimpleTimingPath &path : entry.second)
        for (const TimingTerminal &input : path.inputs)
          if (affectedTerminal(input.path)) {
            emitError(getSemanticLocation(path.declaration))
                << "IEEE 1800-2017 31.9.1 delayed terminal '" << input.path
                << "' also sources a Clause 30 propagation path; path-delay "
                   "flooring for that component is not executable yet";
            invalid = true;
          }
  }

  // Run the same 31.9.1 repair for execution and for cold VPI corner data.
  auto solveNegativeWindows =
      [&](MutableArrayRef<NegativeTimingCheckPlan> checks,
          MutableArrayRef<int64_t> delays, uint64_t &relaxationWork,
          bool report) -> LogicalResult {
    auto diagnose = [&](Location location, const Twine &message) {
      if (report)
        emitError(location) << message;
    };
    struct ConstraintEdge {
      unsigned from;
      unsigned to;
      int64_t weight;
    };
    SmallVector<SmallVector<unsigned>> incidentChecks(delays.size());
    for (auto [checkIndex, check] : llvm::enumerate(checks)) {
      incidentChecks[check.reference].push_back(checkIndex);
      if (check.data != check.reference)
        incidentChecks[check.data].push_back(checkIndex);
    }
    while (true) {
      SmallVector<ConstraintEdge> constraints;
      constraints.reserve(checks.size() * 2);
      bool arithmeticInvalid = false;
      auto checkedI64 = [&](const __int128 value, Location location,
                            StringRef purpose) -> std::optional<int64_t> {
        if (value < INT64_MIN || value > INT64_MAX) {
          diagnose(location, Twine("negative timing-check ") + purpose +
                                 " exceeds the signed tick range");
          arithmeticInvalid = true;
          return std::nullopt;
        }
        return static_cast<int64_t>(value);
      };
      for (const NegativeTimingCheckPlan &check : checks) {
        if (check.limit0 >= 0 && check.limit1 >= 0)
          continue;
        // IEEE 1800-2017 31.9.1 makes both original window endpoints open.
        // On the integer precision lattice the delayed copies therefore need
        // a strict one-tick interior:
        // setuphold: -setup+1 <= dR-dD <= hold-1;
        // recrem:     1-removal <= dR-dD <= recovery-1.
        // This is the 0.01 margin that produces the exact 31.9.2 example
        // delays 10.01, 20.02, and 2.02.
        __int128 lower = check.kind == 3
                             ? -static_cast<__int128>(check.limit0) + 1
                             : 1 - static_cast<__int128>(check.limit1);
        __int128 upper = check.kind == 3
                             ? static_cast<__int128>(check.limit1) - 1
                             : static_cast<__int128>(check.limit0) - 1;
        std::optional<int64_t> lowerTick = checkedI64(
            lower, getSemanticLocation(check.check), "lower delay bound");
        std::optional<int64_t> reverseTick = checkedI64(
            -upper, getSemanticLocation(check.check), "upper delay bound");
        if (!lowerTick || !reverseTick)
          continue;
        constraints.push_back({check.data, check.reference, *lowerTick});
        constraints.push_back({check.reference, check.data, *reverseTick});
      }
      if (arithmeticInvalid)
        return failure();
      llvm::fill(delays, int64_t{0});
      std::optional<unsigned> infeasibleTerminal;
      for (size_t iteration = 0; iteration < delays.size(); ++iteration) {
        bool changed = false;
        for (const ConstraintEdge &edge : constraints) {
          if (++relaxationWork > maxNegativeTimingRelaxations) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check constraint solving exceeds the "
                     "static planning work limit");
            return failure();
          }
          __int128 candidate =
              static_cast<__int128>(delays[edge.from]) + edge.weight;
          if (candidate > INT64_MAX) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check delayed signal exceeds the "
                     "supported simulation-time range");
            return failure();
          }
          if (candidate > delays[edge.to]) {
            delays[edge.to] = static_cast<int64_t>(candidate);
            changed = true;
            if (iteration + 1 == delays.size() && !infeasibleTerminal)
              infeasibleTerminal = edge.to;
          }
        }
        if (!changed)
          break;
      }
      if (!infeasibleTerminal)
        return success();

      llvm::SmallDenseSet<unsigned> inconsistentTerminals;
      inconsistentTerminals.insert(*infeasibleTerminal);
      SmallVector<unsigned> pending{*infeasibleTerminal};
      while (!pending.empty()) {
        unsigned terminal = pending.pop_back_val();
        for (unsigned checkIndex : incidentChecks[terminal]) {
          // Component discovery is part of the same statically bounded solve,
          // not an uncharged all-edge rescan for every newly reached terminal.
          if (++relaxationWork > maxNegativeTimingRelaxations) {
            diagnose(getSemanticLocation(checks.front().check),
                     "negative timing-check constraint solving exceeds the "
                     "static planning work limit");
            return failure();
          }
          const NegativeTimingCheckPlan &check = checks[checkIndex];
          if (check.limit0 >= 0 && check.limit1 >= 0)
            continue;
          if (inconsistentTerminals.insert(check.reference).second)
            pending.push_back(check.reference);
          if (inconsistentTerminals.insert(check.data).second)
            pending.push_back(check.data);
        }
      }
      NegativeTimingCheckPlan *repair = nullptr;
      bool repairFirst = false;
      int64_t smallest = 0;
      for (NegativeTimingCheckPlan &check : checks) {
        if (!inconsistentTerminals.contains(check.reference) &&
            !inconsistentTerminals.contains(check.data))
          continue;
        for (bool first : {true, false}) {
          int64_t value = first ? check.limit0 : check.limit1;
          if (value < 0 && (!repair || value < smallest)) {
            repair = &check;
            repairFirst = first;
            smallest = value;
          }
        }
      }
      if (!repair) {
        diagnose(getSemanticLocation(checks.front().check),
                 "negative timing-check constraints are inconsistent after "
                 "all negative limits were repaired");
        return failure();
      }
      if (report)
        emitWarning(getSemanticLocation(repair->check))
            << "IEEE 1800-2017 31.9.1 mutually inconsistent delayed-signal "
               "constraints; changing smallest negative limit "
            << smallest << " ticks to 0 and recalculating";
      (repairFirst ? repair->limit0 : repair->limit1) = 0;
    }
  };

  auto adjustedNegativeLimits = [](const NegativeTimingCheckPlan &check,
                                   ArrayRef<int64_t> delays) {
    __int128 shift =
        static_cast<__int128>(delays[check.reference]) - delays[check.data];
    if (check.kind != 3)
      shift = -shift;
    return std::array<__int128, 2>{check.limit0 + shift, check.limit1 - shift};
  };
  if (!negativeChecks.empty() && !invalid) {
    SmallVector<int64_t> delays(negativeTimingTerminals.size());
    uint64_t work = 0;
    invalid = failed(solveNegativeWindows(negativeChecks, delays, work, true));
    if (!invalid) {
      for (auto [index, delay] : llvm::enumerate(delays))
        negativeTimingTerminals[index].delayTicks = delay;
      for (NegativeTimingCheckPlan &check : negativeChecks) {
        auto [adjusted0, adjusted1] = adjustedNegativeLimits(check, delays);
        if (adjusted0 > INT64_MAX || adjusted1 > INT64_MAX) {
          emitError(getSemanticLocation(check.check))
              << "negative timing-check adjusted limit exceeds the signed "
                 "tick range";
          invalid = true;
          continue;
        }
        if (adjusted0 <= 0 || adjusted1 <= 0) {
          emitWarning(getSemanticLocation(check.check))
              << "IEEE 1800-2017 31.9.1 adjusted timing-check limit is "
                 "nonpositive; clamping it to 0";
          adjusted0 = std::max<__int128>(adjusted0, 0);
          adjusted1 = std::max<__int128>(adjusted1, 0);
        }
        if (check.check->hasAttr("vpi_timing_check_conditions")) {
          auto original = check.check->getAttrOfType<DenseI64ArrayAttr>(
              "timing_check_arg_time_fs");
          SmallVector<int64_t> effective(original.asArrayRef());
          effective[2] = check.limit0 * static_cast<int64_t>(designPrecisionFs);
          effective[3] = check.limit1 * static_cast<int64_t>(designPrecisionFs);
          check.check->setAttr("timing_check_arg_time_fs",
                               builder.getDenseI64ArrayAttr(effective));
          if (auto corners = check.check->getAttrOfType<DenseI64ArrayAttr>(
                  "vpi_timing_check_limit_corners_fs");
              corners && corners.size() == 7 && corners[0] >= 0 &&
              corners[0] < 3) {
            SmallVector<int64_t, 7> banks(corners.asArrayRef());
            auto active = MutableArrayRef(banks).slice(1 + banks[0] * 2, 2);
            llvm::copy(ArrayRef(effective).slice(2, 2), active.begin());
            check.check->setAttr("vpi_timing_check_limit_corners_fs",
                                 builder.getDenseI64ArrayAttr(banks));
          }
        }
        sim::set<sim::metadata::TimingAdjustedTicks>(
            check.check,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(adjusted0),
                                          static_cast<int64_t>(adjusted1)}));
        sim::mark<sim::metadata::NegativeTimingAdjusted>(check.check);
        sim::set<sim::metadata::TimingDelayedTerminalIndices>(
            check.check,
            builder.getDenseI64ArrayAttr({static_cast<int64_t>(check.reference),
                                          static_cast<int64_t>(check.data)}));
      }
    }
  }

  if (!invalid && hasTimingChecks && negativeChecksEnabled &&
      preserveVPIMethodBindings) {
    using Check = semantic::SVSystemTimingCheckSymbolOp;
    auto visitEventPaths = [&](Check check,
                               llvm::function_ref<void(StringRef)> visit) {
      int32_t kind = timingKind(check);
      unsigned count = (kind == 10 || kind == 11) ? 1 : 2;
      for (unsigned slot = 0; slot != count; ++slot)
        if (Operation *event = timingEvent(check, slot))
          event->walk([&](Operation *expression) {
            if (auto named =
                    dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
              visit(named.getReferencedPath());
            else if (auto hierarchical =
                         dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                             expression))
              visit(hierarchical.getReferencedPath());
          });
    };
    auto blockEventPaths = [&](Check check,
                               llvm::DenseSet<NegativeTerminalKey> &terminals) {
      visitEventPaths(check, [&](StringRef path) {
        if (auto key = terminalKey(path))
          terminals.insert(*key);
      });
    };
    llvm::DenseSet<NegativeTerminalKey> unknownTerminals;
    SmallVector<Check> inventory;
    bool hasSignedCorners = false;
    semanticRoot->walk([&](Check check) {
      if (isSkewCheck(check))
        return; // Clause 31.9.1 uses the original signals for skew checks.
      inventory.push_back(check);
      int32_t kind = timingKind(check);
      auto banks = check->getAttrOfType<DenseI64ArrayAttr>(
          "vpi_timing_check_limit_corners_fs");
      if (kind != 3 && kind != 6)
        return;
      if (banks && banks.size() == 7) {
        hasSignedCorners |=
            llvm::any_of(banks.asArrayRef().drop_front(),
                         [](int64_t limit) { return limit < 0; });
      } else {
        // An unproven combined window may require delayed signals in an
        // inactive corner, even when its selected limits are positive.
        blockEventPaths(check, unknownTerminals);
      }
    });
    if (hasSignedCorners || !unknownTerminals.empty()) {
      llvm::DenseSet<Operation *> unavailable;
      llvm::DenseMap<Operation *, unsigned> solved;
      const auto quantum = static_cast<int64_t>(designPrecisionFs);
      for (unsigned corner = 0; corner != 3; ++corner) {
        auto uncertain = unknownTerminals;
        llvm::DenseMap<NegativeTerminalKey, unsigned> vertices;
        llvm::EquivalenceClasses<unsigned> components;
        SmallVector<NegativeTimingCheckPlan> pending;
        llvm::DenseSet<Operation *> candidates;
        auto vertex = [&](NegativeTerminalKey key) {
          return vertices.try_emplace(key, vertices.size()).first->second;
        };
        for (Check check : inventory) {
          int32_t kind = timingKind(check);
          auto banks = check->getAttrOfType<DenseI64ArrayAttr>(
              "vpi_timing_check_limit_corners_fs");
          if ((kind != 3 && kind != 6) || !banks || banks.size() != 7 ||
              banks[0] == corner)
            continue;
          auto limits = banks.asArrayRef().slice(1 + 2 * corner, 2);
          if (limits[0] >= 0 && limits[1] >= 0)
            continue;
          auto precision = getUnsigned64(
              check->getAttrOfType<IntegerAttr>("time_precision_fs"));
          auto reference = timingEventPath(check, 0);
          auto data = timingEventPath(check, 1);
          if (!sim::has<sim::metadata::BasicTimingCheck>(check) || !precision ||
              *precision == 0 ||
              static_cast<__int128>(limits[0]) + limits[1] <= *precision ||
              limits[0] % quantum || limits[1] % quantum || !reference ||
              !data || !isWholeTimingTerminal(*reference) ||
              !isWholeTimingTerminal(*data)) {
            unavailable.insert(check);
            blockEventPaths(check, uncertain);
            continue;
          }
          if (pending.size() == maxNegativeTimingChecks ||
              vertices.size() > maxNegativeTimingTerminals - 2) {
            for (const auto &entry : pending)
              unavailable.insert(entry.check);
            unavailable.insert(check);
            pending.clear();
            break;
          }
          const unsigned refIndex = vertex(*terminalKey(*reference));
          const unsigned dataIndex = vertex(*terminalKey(*data));
          components.unionSets(refIndex, dataIndex);
          pending.push_back({check, kind, refIndex, dataIndex,
                             limits[0] / quantum, limits[1] / quantum});
          candidates.insert(check);
        }
        if (pending.empty() && uncertain.empty())
          continue;

        // Older/exotic declarations can lack an exact alternate window,
        // and other non-skew checks and paths would need rebinding. Leave
        // only the affected components unavailable, including their neighbors.
        llvm::DenseSet<unsigned> blocked;
        auto block = [&](StringRef path) {
          auto key = terminalKey(path);
          if (!key)
            return false;
          auto found = vertices.find(*key);
          if (found != vertices.end()) {
            blocked.insert(components.getLeaderValue(found->second));
            return true;
          }
          return uncertain.contains(*key);
        };
        for (Check check : inventory)
          if (!candidates.contains(check))
            visitEventPaths(check, [&](StringRef path) {
              if (block(path))
                unavailable.insert(check);
            });
        for (const auto &entry : simpleTimingPaths)
          for (const auto &path : entry.second)
            for (const auto &input : path.inputs)
              block(input.path);

        llvm::DenseMap<unsigned, SmallVector<NegativeTimingCheckPlan>> groups;
        for (const auto &check : pending) {
          unsigned leader = components.getLeaderValue(check.reference);
          if (blocked.contains(leader))
            unavailable.insert(check.check);
          else
            groups[leader].push_back(check);
        }
        uint64_t work = 0;
        for (auto &entry : groups) {
          auto &group = entry.second;
          llvm::DenseMap<unsigned, unsigned> local;
          for (auto &check : group) {
            check.reference =
                local.try_emplace(check.reference, local.size()).first->second;
            check.data =
                local.try_emplace(check.data, local.size()).first->second;
          }
          SmallVector<int64_t> delays(local.size());
          bool exact =
              succeeded(solveNegativeWindows(group, delays, work, false));
          if (exact)
            exact = llvm::all_of(group, [&](const auto &check) {
              auto [first, second] = adjustedNegativeLimits(check, delays);
              return first <= INT64_MAX && second <= INT64_MAX;
            });
          for (const auto &check : group) {
            if (!exact) {
              unavailable.insert(check.check);
              continue;
            }
            solved[check.check] |= 1u << corner;
            auto banks = check.check->getAttrOfType<DenseI64ArrayAttr>(
                "vpi_timing_check_limit_corners_fs");
            int64_t first = check.limit0 * quantum;
            int64_t second = check.limit1 * quantum;
            if (banks[1 + 2 * corner] != first ||
                banks[2 + 2 * corner] != second) {
              SmallVector<int64_t, 7> repaired(banks.asArrayRef());
              repaired[1 + 2 * corner] = first;
              repaired[2 + 2 * corner] = second;
              check.check->setAttr("vpi_timing_check_limit_corners_fs",
                                   builder.getDenseI64ArrayAttr(repaired));
            }
          }
        }
      }
      for (Check check : inventory) {
        if (unavailable.contains(check)) {
          check->removeAttr("vpi_timing_check_limit_corners_fs");
          continue;
        }
        auto attr = check->getAttrOfType<DenseI64ArrayAttr>(
            "vpi_timing_check_limit_corners_fs");
        int32_t kind = timingKind(check);
        if (!attr || attr.size() != 7 || (kind != 3 && kind != 6))
          continue;
        unsigned proof = solved.lookup(check);
        if (sim::has<sim::metadata::NegativeTimingAdjusted>(check))
          if (attr[0] >= 0 && attr[0] < 3)
            proof |= 1u << attr[0];
        bool exact = true;
        for (unsigned corner = 0; corner != 3; ++corner)
          if ((attr[1 + 2 * corner] < 0 || attr[2 + 2 * corner] < 0) &&
              !(proof & (1u << corner)))
            exact = false;
        if (exact && proof)
          solvedNegativeCorners.insert(check);
      }
    }
  }

  // IEEE 1800-2023 16.13.5: the records behind each use of the sequence method
  // matched. Four words of time plus one, zero meaning none: the latest two end
  // points of the source, and the latest two ticks of the destination clock.
  if (matchedTrackers != 0) {
    uint64_t firstMatchedStorage = nextStorageId;
    Type wordType = builder.getI64Type();
    for (unsigned word = 0; word != 4 * matchedTrackers; ++word) {
      uint64_t id = nextStorageId++;
      sim::SimStorageDeclOp::create(
          builder, module.getLoc(), id, 0, wordType, sim::Lifetime::Design,
          builder.getStringAttr(
              (Twine("__talos_matched_record_") + Twine(id)).str()),
          builder.getStringAttr("sequence method matched record"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      if (auto index = sim::get<sim::metadata::MatchedTracker>(call))
        call->setAttr("talos.matched_storage",
                      builder.getI64IntegerAttr(firstMatchedStorage +
                                                4 * index.getInt()));
    });
  }

  if (!negativeChecks.empty() && !invalid) {
    for (auto &terminal : negativeTimingTerminals) {
      // IEEE 1800-2017 31.9.1 introduces a delayed terminal only when the
      // solved delay is positive. A zero solution is the original terminal;
      // mirroring it through another Active publication would create a false
      // scheduler dependency and an extra delta-cycle occurrence.
      if (terminal.delayTicks == 0)
        continue;
      if (nextStorageId == UINT64_MAX) {
        emitError(module.getLoc())
            << "negative timing-check delayed signals exceed the storage "
               "descriptor space";
        invalid = true;
        break;
      }
      terminal.delayedStorage = nextStorageId++;
      std::string path = (Twine("__talos_negative_timing_delay_") +
                          Twine(terminal.delayedStorage))
                             .str();
      DescriptorInfo delayed{DescriptorInfo::Kind::Storage,
                             terminal.delayedStorage, terminal.source.scopeId,
                             terminal.source.type,
                             sim::NetResolutionKind::Wire};
      delayed.rootType = terminal.source.type;
      descriptors[path] = delayed;
      sim::SimStorageDeclOp::create(
          builder, module.getLoc(), terminal.delayedStorage,
          terminal.source.scopeId, terminal.source.type, sim::Lifetime::Design,
          builder.getStringAttr(path),
          builder.getStringAttr(
              "implicit negative timing-check delayed signal"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    // IEEE 1800-2023 31.9.1: an explicit delayed signal carries the one delayed
    // copy of its source, which a zero solved delay leaves as the source
    // itself.
    for (const auto &terminal : negativeTimingTerminals) {
      if (!explicitDelayedSources.contains(terminal.sourcePath))
        continue;
      auto copy =
          terminal.delayTicks == 0
              ? descriptors.end()
              : descriptors.find((Twine("__talos_negative_timing_delay_") +
                                  Twine(terminal.delayedStorage))
                                     .str());
      descriptors[getExplicitDelayedSignalPath(terminal.sourcePath)] =
          copy == descriptors.end() ? terminal.source : copy->second;
    }
    for (NegativeTimingCheckPlan &check : negativeChecks) {
      auto indices =
          sim::get<sim::metadata::TimingDelayedTerminalIndices>(check.check);
      if (!indices || indices.size() != 2)
        continue;
      sim::set<sim::metadata::TimingDelayedStorageIds>(
          check.check,
          builder.getDenseI64ArrayAttr(
              {static_cast<int64_t>(
                   negativeTimingTerminals[indices[0]].delayedStorage),
               static_cast<int64_t>(
                   negativeTimingTerminals[indices[1]].delayedStorage)}));
      sim::set<sim::metadata::TimingDelayedSourceDelays>(
          check.check, builder.getDenseI64ArrayAttr(
                           {negativeTimingTerminals[indices[0]].delayTicks,
                            negativeTimingTerminals[indices[1]].delayTicks}));
      sim::remove<sim::metadata::TimingDelayedTerminalIndices>(check.check);
    }
  }
  if (invalid)
    return abort();
}

} // namespace talos::simlowering
