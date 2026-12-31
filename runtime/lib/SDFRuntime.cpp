//===- SDFRuntime.cpp - SDF annotation during simulation -----------------===//
//
// Applies the $sdf_annotate calls that run after the start of the simulation
// (IEEE 1800-2023 clause 32). SDFAnnotator.h does the annotation; this file
// connects it with the module paths of the context.
//
//===----------------------------------------------------------------------===//

#include "DesignBytecodeExecution.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "SDFState.h"
#include "talos/Runtime/SDFSyntax.h"

#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

SDFState::SDFState(talos::sdf::Table decoded)
    : SDFCorner(std::move(decoded)), loads(table) {
  for (uint32_t row = 0; row != table.gates.size(); ++row)
    if (table.gates[row].vpiObject != UINT64_MAX)
      gateByObject.emplace(table.gates[row].vpiObject, row);
  for (auto &corner : table.corners) {
    talos::sdf::Table other;
    other.instances = table.instances;
    other.paths = table.paths;
    other.gates = table.gates;
    for (auto &gate : other.gates)
      if (!gate.corners.empty()) {
        const uint64_t *bank = gate.corners.data() + 3 * corner.phase;
        gate.rise = bank[0];
        gate.fall = bank[1];
        gate.off = bank[2];
      }
    other.specparams = std::move(corner.specparams);
    other.calls = std::move(corner.calls);
    other.rejectPercent = table.rejectPercent;
    other.errorPercent = table.errorPercent;
    for (size_t i = 0; i != other.paths.size(); ++i) {
      other.paths[i].delays = std::move(corner.paths[i].delays);
      other.paths[i].pulse = std::move(corner.paths[i].pulse);
    }
    alternatives[corner.phase] = std::make_unique<SDFCorner>(std::move(other));
  }
}

namespace {
using namespace talos::sdf;

constexpr uint64_t maxInputBytes = 64 * 1024 * 1024;

void printWarning(const std::string &message) {
  std::fprintf(stderr, "%s\n", message.c_str());
}

class Annotation final : public Annotator::Host {
public:
  Annotation(talos_rt_context *context, std::string filename)
      : context(context), filename(std::move(filename)) {}

  talos_rt_status run(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 logPath,
                      std::string_view text, uint32_t call) {
    ContextTransaction transaction(context);
    if (!context->proceduralSpecifyPaths)
      context->proceduralSpecifyPaths =
          std::make_unique<ProceduralSpecifyPathState>();
    paths = context->proceduralSpecifyPaths.get();
    auto &state = paths->sdf;
    if (!state) {
      auto decoded = Table::decode(text);
      if (!decoded || !decoded->precisionFs || !isKnownTable(*decoded))
        return invalidTable();
      state = std::make_shared<SDFState>(std::move(*decoded));
    }
    table = &state->table;
    if (call >= table->calls.size())
      return invalidTable();

    std::string contents;
    if (!readFile(contents))
      return finish();
    // Always reopen and compare the bytes. Reuse at most one parsed file.
    if (!state->file || state->contents != contents) {
      state->file.reset();
      state->contents = std::move(contents);
      auto complain = [&](Position at, std::string_view message) {
        report(AnnotationSeverity::Error, at, std::string(message));
      };
      syntax::SDFParser parser(
          state->contents, maxInputBytes,
          [&](unsigned line, unsigned column, std::string_view message) {
            complain({line, column}, message);
          });
      auto root = parser.parse();
      if (!root)
        return finish();
      state->file = RecordReader(complain).read(*root);
      if (!state->file)
        return finish();
    }

    AnnotationState next;
    std::string log;
    Annotator annotator(state->index, next, *this, {});
    Annotator::Options options;
    options.site = &table->calls[call];
    options.previous = &state->committed;
    options.file = filename;
    options.late = true;
    if (logPath)
      options.log = &log;
    if (!annotator.annotate(*state->file, options))
      return finish();
    auto partDelayed = [&](uint32_t row) {
      auto change = next.ports.find(row);
      if (change == next.ports.end())
        return table->ports[row].delayed;
      const auto &delays = change->second.delays;
      return std::any_of(delays.begin(), delays.end(),
                         [](int64_t delay) { return delay != 0; });
    };
    auto delayed = [&](uint32_t row) {
      auto all = state->index.ranges.find({row, {}});
      if (all == state->index.ranges.end())
        return partDelayed(row);
      for (uint32_t part = all->second->first; part <= all->second->last;
           ++part)
        if (partDelayed(part))
          return true;
      return false;
    };
    checkLoads(*table, state->loads, next.loads, delayed,
               [&](AnnotationSeverity severity, const std::string &position,
                   const std::string &message) {
                 if (severity == AnnotationSeverity::Warning)
                   printWarning(position + ": warning: " + message);
                 else
                   fail(position + ": error: " + message);
               });
    if (!failure.empty())
      return finish();
    if (logPath) {
      talos_rt_string_v1 entries = 0;
      talos_rt_status status =
          talos_rt_v1_string_create(lane, log.data(), log.size(), &entries);
      if (status == TALOS_RT_OK)
        status = talos_rt_v1_sdf_annotation_log(context, logPath, entries);
      if (status != TALOS_RT_OK)
        return status;
    }
    // Live deliveries keep their dates. Only subsequent selections see the new
    // delays and pulse limits (32.5, 32.7).
    ContextMutexLock lock(context);
    for (const auto &[row, timing] : next.paths) {
      setTiming(table->paths[row], timing);
      if (!table->corners.empty())
        state->committed.paths[row] = timing;
    }
    for (const auto &[row, timing] : next.ports) {
      table->ports[row].delayed = delayed(row);
      setTiming(table->ports[row], timing);
    }
    for (const auto &load : next.loads)
      table->ports[load.port].delayed = delayed(load.port);
    for (auto &[row, times] : next.gates) {
      auto &gate = table->gates[row];
      gate.rise = times[0];
      gate.fall = times[1];
      gate.off = times[2];
      state->gates[gate.codeUnit] = {gate.rise / table->precisionFs,
                                     gate.fall / table->precisionFs,
                                     gate.off / table->precisionFs};
    }
    for (auto &[row, value] : next.specparams)
      state->committed.specparams[row] = std::move(value);
    for (const Table::Corner &corner : table->corners)
      annotateCorner(*state->alternatives[corner.phase], corner, call,
                     *state->file);
    return TALOS_RT_OK;
  }

  void report(AnnotationSeverity severity, Position at,
              const std::string &message) override {
    std::string position = filename + ':' + std::to_string(at.line) + ':' +
                           std::to_string(at.column) + ": ";
    // A record without an effect needs a warning (32.3).
    if (severity == AnnotationSeverity::Error)
      fail(position + "error: " + message);
    else
      printWarning(position + "warning: " + message);
  }
  AnnotatedTiming pathTiming(uint32_t row) override {
    return getTiming(table->paths[row]);
  }
  AnnotatedTiming portTiming(uint32_t row) override {
    return getTiming(table->ports[row]);
  }
  std::optional<AnnotatedTiming::Bank> gateTiming(uint32_t row) override {
    const auto &gate = table->gates[row];
    if (gate.codeUnit == UINT64_MAX)
      return std::nullopt;
    return AnnotatedTiming::Bank{int64_t(gate.rise), int64_t(gate.fall),
                                 int64_t(gate.off)};
  }

  // Annotation during simulation changes no timing checks.
  AnnotatedCheck checkTimes(uint32_t) override { return {}; }

private:
  // For VPI, apply the same records in order, with the controls and
  // authored expressions of this corner. An unavailable alternative never
  // changes the running simulation or emits a second diagnostic.
  void annotateCorner(SDFCorner &other, const Table::Corner &corner,
                      uint32_t call, const RecordFile &file) {
    struct CornerHost final : Annotator::Host {
      const Table::Corner &corner;
      const Table &table;
      CornerHost(const Table::Corner &corner, const Table &table)
          : corner(corner), table(table) {}
      std::optional<AnnotatedTiming::Bank> gateTiming(uint32_t row) override {
        const auto &gate = table.gates[row];
        if (gate.codeUnit == UINT64_MAX)
          return std::nullopt;
        return AnnotatedTiming::Bank{int64_t(gate.rise), int64_t(gate.fall),
                                     int64_t(gate.off)};
      }
      void report(AnnotationSeverity, Position, const std::string &) override {}
      AnnotatedTiming pathTiming(uint32_t row) override {
        const auto &banks = corner.paths[row].banks;
        size_t count = banks.size() / 3;
        AnnotatedTiming timing;
        size_t offset = 0;
        for (auto *bank : {&timing.delays, &timing.reject, &timing.error}) {
          std::array<int64_t, 12> values;
          std::copy_n(banks.begin() + offset, count, values.begin());
          *bank = talos::timing::expandPathDelays(values.data(), count);
          offset += count;
        }
        return timing;
      }
      AnnotatedTiming portTiming(uint32_t) override { return {}; }
      AnnotatedCheck checkTimes(uint32_t) override { return {}; }
    } host(corner, other.table);
    Annotator annotator(other.index, other.committed, host, {});
    Annotator::Options options;
    options.site = &other.table.calls[call];
    options.partial = options.late = true;
    annotator.annotate(file, options);
  }

  talos_rt_status invalidTable() {
    setLastError(context,
                 filename + ": the SDF data of this program is damaged");
    return TALOS_RT_INVALID_ARGUMENT;
  }

  /// The simulation ends with the first error.
  void fail(const std::string &message) {
    if (failure.empty())
      failure = message;
  }

  talos_rt_status finish() {
    if (failure.empty())
      return TALOS_RT_OK;
    setLastDiagnostic(context, failure);
    return TALOS_RT_INVALID_DESIGN;
  }

  bool isKnownTable(const Table &decoded) const {
    auto known = [&](const auto &rows) {
      for (const auto &row : rows)
        for (uint32_t registration : row.registrations)
          if (!paths || registration >= paths->registrations.size())
            return false;
      return true;
    };
    return known(decoded.paths) && known(decoded.ports);
  }

  ProceduralSpecifyPathRule &rule(uint32_t registration) const {
    auto [dest, index] = paths->registrations[registration];
    return paths->dests[dest].rules[index];
  }

  /// The rules of a row have the same delays. A row has no rule if the compiler
  /// left the path out.
  template <typename Row> AnnotatedTiming getTiming(const Row &row) const {
    AnnotatedTiming result;
    result.limits = row.limits;
    if (row.registrations.empty())
      return result;
    const ProceduralSpecifyPathRule &source = rule(row.registrations.front());
    for (size_t i = 0; i != result.delays.size(); ++i) {
      result.delays[i] = toFemtoseconds(source.delays[i]);
      result.reject[i] = toFemtoseconds(source.pulseReject[i]);
      result.error[i] = toFemtoseconds(source.pulseError[i]);
    }
    return result;
  }

  template <typename Row>
  void setTiming(Row &row, const AnnotatedTiming &timing) const {
    row.limits = timing.limits;
    for (uint32_t registration : row.registrations) {
      ProceduralSpecifyPathRule &target = rule(registration);
      for (size_t i = 0; i != timing.delays.size(); ++i) {
        target.delays[i] = uint64_t(timing.delays[i]) / table->precisionFs;
        target.pulseReject[i] = uint64_t(timing.reject[i]) / table->precisionFs;
        target.pulseError[i] = uint64_t(timing.error[i]) / table->precisionFs;
      }
    }
  }

  int64_t toFemtoseconds(uint64_t ticks) const {
    return ticks > uint64_t(INT64_MAX) / table->precisionFs
               ? AnnotatedTiming::unknown
               : int64_t(ticks * table->precisionFs);
  }

  /// False if there is nothing to annotate. A file that does not exist gives a
  /// warning (32.3).
  bool readFile(std::string &contents) {
    std::unique_ptr<FILE, decltype(&std::fclose)> stream(
        std::fopen(filename.c_str(), "rb"), &std::fclose);
    if (!stream) {
      report(AnnotationSeverity::Warning, {},
             "could not open SDF annotation input");
      return false;
    }
    talos_rt_close_on_exec(stream.get());
    std::array<char, 8192> chunk;
    while (size_t count =
               std::fread(chunk.data(), 1, chunk.size(), stream.get())) {
      if (count > maxInputBytes - contents.size()) {
        report(AnnotationSeverity::Error, {},
               "SDF file exceeds the 64 MiB limit");
        return false;
      }
      contents.append(chunk.data(), count);
    }
    if (std::ferror(stream.get())) {
      report(AnnotationSeverity::Error, {},
             "could not read SDF annotation input");
      return false;
    }
    return true;
  }

  talos_rt_context *context;
  std::string filename;
  /// The error that stops the simulation, or empty.
  std::string failure;
  ProceduralSpecifyPathState *paths = nullptr;
  Table *table = nullptr;
};
} // namespace

extern "C" TALOS_RT_FEATURE_TEXT talos_rt_status talos_rt_v1_sdf_annotate(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
    talos_rt_string_v1 path, talos_rt_string_v1 logPath, const char *table,
    uint64_t tableBytes, uint32_t call) {
  if (!context || !lane || !table || tableBytes > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    char scratch[8]{};
    const char *bytes = nullptr;
    uint64_t size = 0;
    talos_rt_status status =
        talos_rt_v1_string_view(path, scratch, &bytes, &size);
    if (status != TALOS_RT_OK)
      return status;
    std::string filename(bytes, size);
    if (filename.empty() || filename.find('\0') != std::string::npos) {
      printWarning("warning: invalid SDF annotation input path");
      return TALOS_RT_OK;
    }
    return Annotation(context, std::move(filename))
        .run(lane, logPath, {table, size_t(tableBytes)}, call);
  });
}

// The bytecode dispatcher references this object weakly. Only an image
// containing an annotation needs its parser and matching code.
extern "C" void talos_rt_v1_sdf_link_anchor() {}

namespace talos::designbytecode {
TALOS_RT_FEATURE_TEXT talos_rt_status
invokeSDFAnnotation(talos_rt_context *context, talos_rt_string_v1 path,
                    talos_rt_string_v1 logPath, const char *table,
                    uint64_t size, uint32_t call) {
  return talos_rt_v1_sdf_annotate(context, talos_rt_v1_gc_current_lane(context),
                                  path, logPath, table, size, call);
}
} // namespace talos::designbytecode
