//===- SDFRuntime.cpp - SDF annotation during simulation -----------------===//
//
// Applies the $sdf_annotate calls that run after the start of the simulation
// (IEEE 1800-2023 clause 32). SDFAnnotator.h does the annotation; this file
// connects it with the module paths of the context.
//
//===----------------------------------------------------------------------===//

#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/SDFAnnotator.h"
#include "talos/Runtime/SDFSyntax.h"

#include <array>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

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
    paths = context->proceduralSpecifyPaths.get();
    // Calls keep the state in the table: the labels and limits so far, and the
    // ports with a delay.
    std::shared_ptr<SDFState> state = paths ? paths->sdf : nullptr;
    if (!state) {
      auto decoded = Table::decode(text);
      if (!decoded)
        return invalidTable();
      state = std::make_shared<SDFState>();
      state->table = std::move(*decoded);
      if (paths)
        paths->sdf = state;
    }
    table = &state->table;
    if (call >= table->calls.size() || !table->precisionFs || !isKnownTable())
      return invalidTable();

    std::string contents;
    if (!readFile(contents))
      return finish();
    // A wrong file would leave wrong delays in the design, so it ends the
    // simulation, as it ends the compilation for a call at the start.
    auto complain = [&](Position at, std::string_view message) {
      report(AnnotationSeverity::Error, at, std::string(message));
    };
    syntax::SDFParser parser(
        contents, maxInputBytes,
        [&](unsigned line, unsigned column, std::string_view message) {
          complain({line, column}, message);
        });
    auto root = parser.parse();
    if (!root)
      return finish();
    auto file = RecordReader(complain).read(*root);
    if (!file)
      return finish();

    ContextTransaction transaction(context);
    AnnotationState next;
    next.specparams = state->specparams;
    std::string log;
    Annotator annotator(*table, next, *this, {});
    Annotator::Options options;
    options.call = table->calls[call];
    options.file = filename;
    options.late = true;
    if (logPath)
      options.log = &log;
    if (!annotator.annotate(*file, options))
      return finish();
    for (const auto &[row, timing] : next.ports) {
      table->ports[row].delayed = false;
      for (int64_t delay : timing.delays)
        table->ports[row].delayed |= delay != 0;
    }
    checkLoads(*table, next.loads,
               [&](AnnotationSeverity severity, const std::string &position,
                   const std::string &message) {
                 if (severity == AnnotationSeverity::Warning)
                   printWarning(position + ": warning: " + message);
                 else
                   fail(position + ": " + message);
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
    for (const auto &[row, timing] : next.paths)
      setTiming(table->paths[row], timing);
    for (const auto &[row, timing] : next.ports)
      setTiming(table->ports[row], timing);
    state->specparams = std::move(next.specparams);
    return TALOS_RT_OK;
  }

  void report(AnnotationSeverity severity, Position at,
              const std::string &message) override {
    std::string position = filename + ':' + std::to_string(at.line) + ':' +
                           std::to_string(at.column) + ": ";
    // A record without an effect needs a warning (32.3).
    if (severity == AnnotationSeverity::Error)
      fail(position + message);
    else
      printWarning(position + "warning: " + message);
  }
  AnnotatedTiming pathTiming(uint32_t row) override {
    return getTiming(table->paths[row]);
  }
  AnnotatedTiming portTiming(uint32_t row) override {
    return getTiming(table->ports[row]);
  }
  // Annotation during simulation changes no timing checks.
  AnnotatedCheck checkTimes(uint32_t) override { return {}; }

private:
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
    setLastError(context, failure);
    return TALOS_RT_INVALID_DESIGN;
  }

  bool isKnownTable() const {
    auto known = [&](const auto &rows) {
      for (const auto &row : rows)
        for (uint32_t registration : row.registrations)
          if (!paths || registration >= paths->registrations.size())
            return false;
      return true;
    };
    return known(table->paths) && known(table->ports);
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
      printWarning(filename + ": warning: could not open SDF annotation input");
      return false;
    }
    talos_rt_close_on_exec(stream.get());
    std::array<char, 8192> chunk;
    while (size_t count =
               std::fread(chunk.data(), 1, chunk.size(), stream.get())) {
      if (count > maxInputBytes - contents.size()) {
        fail(filename + ": SDF file exceeds the 64 MiB limit");
        return false;
      }
      contents.append(chunk.data(), count);
    }
    if (std::ferror(stream.get())) {
      fail(filename + ": could not read SDF annotation input");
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
