//===- NativeBackendTestPipeline.cpp - Slang input to native LLVM ---------===//
//
// Tests of native scheduling and code generation take SystemVerilog input
// through `talos -emit-slang` and continue here, so their checked-in input
// stays the small source design rather than its lowered simulation IR. The
// pipeline sets the module attributes the native driver sets around lowering
// (scheduler, target layout, optimization level, closed executable) and runs
// the backend passes of an executable build.
//
//===----------------------------------------------------------------------===//

#include "AnalysisTestPasses.h"

#include "talos/Conversion/SimulationToLLVMCoroutine.h"

#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Pass/PassRegistry.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

struct NativeBackendTestPipelineOptions
    : public PassPipelineOptions<NativeBackendTestPipelineOptions> {
  Option<std::string> scheduler{
      *this, "scheduler",
      llvm::cl::desc("native scheduler: auto, generic, aot or eval"),
      llvm::cl::init("eval")};
  Option<unsigned> optLevel{*this, "opt-level",
                            llvm::cl::desc("native optimization level"),
                            llvm::cl::init(3)};
  Option<bool> closedExecutable{
      *this, "closed-executable",
      llvm::cl::desc("lower as a linked executable, which the driver does "
                     "above -O0"),
      llvm::cl::init(true)};
  Option<int> simOptLevel{
      *this, "sim-opt-level",
      llvm::cl::desc("lower as the driver does at this optimization level "
                     "instead of one actor per process (-1)"),
      llvm::cl::init(-1)};
  Option<std::string> clockedKernels{
      *this, "clocked-kernels",
      llvm::cl::desc("clocked kernels: off, immediate, or deferred"),
      llvm::cl::init("deferred")};
  Option<std::string> activeHandoffs{
      *this, "active-handoffs",
      llvm::cl::desc("run Active handoffs in the generated evaluator (eval) "
                     "or in the runtime scheduler (runtime), as the "
                     "driver's --active-handoffs does"),
      llvm::cl::init("eval")};
  Option<bool> timing{
      *this, "timing",
      llvm::cl::desc("print native planning traces, as --mlir-timing does"),
      llvm::cl::init(false)};
  Option<bool> fallbackReport{
      *this, "fallback-report",
      llvm::cl::desc("print one record per tier-1 fallback, as "
                     "--fallback-report does"),
      llvm::cl::init(false)};
  Option<bool> explainScheduler{
      *this, "explain-scheduler",
      llvm::cl::desc("print what keeps generated scheduling off for the whole "
                     "design, as --explain-scheduler does"),
      llvm::cl::init(false)};
  Option<std::string> vpi{
      *this, "vpi",
      llvm::cl::desc("VPI mode the design is lowered and encoded for: off, "
                     "read or full, as the driver's --vpi does"),
      llvm::cl::init("off")};
  Option<std::string> stopAfter{
      *this, "stop-after",
      llvm::cl::desc("stop after 'lowering' (simulation IR with the backend "
                     "attributes), 'graph' (plus the verified compute "
                     "graph that native analyses read) or 'materialize' "
                     "(native lowering through materialize-native-processes, "
                     "before the closed-world checks of LLVM functions)"),
      llvm::cl::init("")};
};

struct SimulationNativeTestPipelineOptions
    : public PassPipelineOptions<SimulationNativeTestPipelineOptions> {
  Option<bool> components{*this, "component-sections", llvm::cl::init(false)};
  Option<unsigned> maxInlineOps{*this, "max-inline-ops", llvm::cl::init(0)};
};

void buildSimulationNativeTestPipeline(
    OpPassManager &manager,
    const SimulationNativeTestPipelineOptions &options) {
  std::string pipeline;
  if (options.maxInlineOps)
    pipeline = "test-talos-set-module-attributes{attrs=\"{"
               "schedule.native.max_inline_ops = " +
               std::to_string(options.maxInlineOps) + " : i64}\"},";
  pipeline += "simulation.design(";
  if (options.components)
    pipeline +=
        "talos-sim-build-compute-graph,"
        "schedule-plan-combinational-statements{component-sections=true},"
        "talos-sim-materialize-compute-fusion,";
  pipeline +=
      "simulation.func(talos-sim-thread-process-cfg),"
      "talos-sim-build-compute-graph,talos-sim-verify-compute-graph,"
      "talos-sim-materialize-graph-regions,talos-sim-materialize-compute-"
      "fusion,"
      "talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),"
      "encode-talos-sim-to-bytecode{vpi=off},"
      "convert-talos-sim-processes-to-llvm-coroutines,"
      "materialize-runtime-byte-globals";
  std::string error;
  llvm::raw_string_ostream errorStream(error);
  if (failed(parsePassPipeline(pipeline, manager, errorStream)))
    llvm::report_fatal_error("test-talos-simulation-to-native: " +
                             Twine(error));
}

/// The passes of convert-talos-sim-processes-to-llvm-coroutines up to and
/// including the one named `last`, as a textual pipeline.
std::string nativeLoweringThrough(StringRef last) {
  OpPassManager lowering("builtin.module");
  talos::buildSimulationToLLVMCoroutinePipeline(lowering);
  std::string pipeline;
  llvm::raw_string_ostream stream(pipeline);
  for (Pass &pass : lowering.getPasses()) {
    if (!pipeline.empty())
      stream << ',';
    pass.printAsTextualPipeline(stream);
    if (pass.getArgument() == last)
      return pipeline;
  }
  llvm::report_fatal_error("test-talos-native-backend: native lowering has no "
                           "pass '" +
                           Twine(last) + "'");
}

void buildNativeBackendTestPipeline(
    OpPassManager &manager, const NativeBackendTestPipelineOptions &options) {
  std::optional<int> mode =
      llvm::StringSwitch<std::optional<int>>(options.scheduler)
          .Case("auto", 0)
          .Case("generic", 1)
          .Case("aot", 2)
          .Case("eval", 3)
          .Default(std::nullopt);
  if (!mode)
    llvm::report_fatal_error("test-talos-native-backend: unknown scheduler '" +
                             Twine(options.scheduler) + "'");
  if (options.activeHandoffs != "eval" && options.activeHandoffs != "runtime")
    llvm::report_fatal_error(
        "test-talos-native-backend: unknown active-handoffs '" +
        Twine(options.activeHandoffs) + "'");
  // Spelled only when not the default, so existing pipelines are unchanged.
  std::string handoffs =
      options.activeHandoffs == "runtime" ? " eval-handoffs=false" : "";
  if (options.vpi != "off" && options.vpi != "read" && options.vpi != "full")
    llvm::report_fatal_error("test-talos-native-backend: unknown vpi '" +
                             Twine(options.vpi) + "'");
  std::string vpi = "vpi=" + options.vpi;
  StringRef stopAfter = options.stopAfter;
  if (!stopAfter.empty() && stopAfter != "lowering" && stopAfter != "graph" &&
      stopAfter != "materialize")
    llvm::report_fatal_error("test-talos-native-backend: unknown stop-after '" +
                             Twine(stopAfter) + "'");
  if (stopAfter == "materialize" && *mode == 1)
    llvm::report_fatal_error("test-talos-native-backend: stop-after "
                             "'materialize' needs a hybrid scheduler");
  std::string backendAttributes =
      llvm::formatv("schedule.native_scheduler = {0} : i32, "
                    "native.optimization_level = {1} : i32",
                    *mode, options.optLevel)
          .str();
  if (options.closedExecutable)
    backendAttributes += ", native.closed_executable";
  if (options.timing)
    backendAttributes += ", native.debug_timing";
  if (options.fallbackReport)
    backendAttributes += ", native.fallback_report";
  if (options.explainScheduler)
    backendAttributes += ", native.explain_scheduler";
  // By default lowering keeps one actor per process (no fusion or clocked
  // kernels) under the generic scheduler; the backend then clones evaluators
  // itself, so the input stays independent of the simulation optimization
  // pipeline. With sim-opt-level, lowering instead matches a native driver
  // build at that level, which represents Auto as Eval plus auto_requested
  // until the backend resolves it, and requests the static specialization
  // plans at every level for any scheduler but generic.
  std::string loweringAttributes = "schedule.native_scheduler = 1 : i32";
  std::string lowering = "lower-talos-to-sim{opt-level=0 " + vpi +
                         " static-specialization=off clocked-kernels=off "
                         "early-symbol-dce=true" +
                         handoffs + "}";
  if (options.simOptLevel >= 0) {
    loweringAttributes =
        *mode == 0
            ? "schedule.native_scheduler = 3 : i32, "
              "schedule.native_scheduler.auto_requested"
            : llvm::formatv("schedule.native_scheduler = {0} : i32", *mode)
                  .str();
    lowering =
        "lower-talos-to-sim{opt-level=" + std::to_string(options.simOptLevel) +
        " " + vpi +
        " static-specialization=" + std::string(*mode == 1 ? "auto" : "on") +
        " clocked-kernels=" + options.clockedKernels +
        " early-symbol-dce=true" + handoffs + "}";
  }
  std::string pipeline =
      "convert-slang-to-talos,"
      "test-talos-set-module-attributes{attrs=\"{" +
      loweringAttributes +
      ", llvm.data_layout = \\\"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\\\", "
      "llvm.target_triple = \\\"x86_64-unknown-linux-gnu\\\"}\"}," +
      lowering + ",test-talos-set-module-attributes{attrs=\"{" +
      backendAttributes + "}\"}";
  std::string graph = "talos-sim-build-compute-graph{" + vpi + "}";
  if (stopAfter == "graph") {
    pipeline += ",simulation.design(simulation.func("
                "talos-sim-thread-process-cfg)," +
                graph + ",talos-sim-verify-compute-graph)";
  } else if (stopAfter.empty() && *mode == 1) {
    pipeline += ",talos-sim-insert-gc-polls,"
                "convert-talos-sim-processes-to-llvm-coroutines";
  } else if (stopAfter.empty() || stopAfter == "materialize") {
    // Mirrors the driver for a hybrid (non-generic) build: one SSA shape for
    // both tiers, bytecode for fragments that need it, and native-only
    // region rewrites.
    pipeline +=
        ",talos-sim-insert-gc-polls,"
        "simulation.design(simulation.func(talos-sim-thread-process-cfg)," +
        graph +
        ",talos-sim-verify-compute-graph,"
        "talos-sim-materialize-compute-fusion{materialize-eval-bodies=true" +
        std::string(handoffs.empty() ? "" : " handoff-bodies=false") + "}," +
        graph +
        ",talos-sim-materialize-graph-regions,"
        "talos-sim-specialize-static-state-nba,"
        "talos-sim-plan-static-superstep),"
        "encode-talos-sim-to-bytecode{" +
        vpi +
        " prune-native=true},"
        "simulation.design(talos-sim-optimize-native-regions),";
    pipeline += stopAfter.empty()
                    ? std::string("convert-talos-sim-processes-to-llvm-"
                                  "coroutines")
                    : nativeLoweringThrough("materialize-native-processes");
  }
  std::string error;
  llvm::raw_string_ostream errorStream(error);
  if (failed(parsePassPipeline(pipeline, manager, errorStream)))
    llvm::report_fatal_error("test-talos-native-backend: " + Twine(error));
}

/// The driver's last module rewrite before LLVM translation: expand the
/// scheduler main's lifecycle operations, naming `modules` as the VPI startup
/// libraries.
class LowerStartupLifecycleTestPass
    : public PassWrapper<LowerStartupLifecycleTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LowerStartupLifecycleTestPass)

  LowerStartupLifecycleTestPass() = default;
  LowerStartupLifecycleTestPass(const LowerStartupLifecycleTestPass &other)
      : PassWrapper(other) {}

  StringRef getArgument() const final {
    return "test-talos-lower-startup-lifecycle";
  }
  StringRef getDescription() const final {
    return "lower schedule.lifecycle operations as the native driver does";
  }

  ListOption<std::string> modules{
      *this, "modules",
      llvm::cl::desc("VPI startup library names, in load order")};

  void runOnOperation() final {
    SmallVector<std::string> names(modules.begin(), modules.end());
    if (failed(talos::lowerNativeStartupLifecycle(getOperation(), names)))
      signalPassFailure();
  }
};

} // namespace

namespace talos {
void registerNativeBackendTestPipeline() {
  PassRegistration<LowerStartupLifecycleTestPass>();
  PassPipelineRegistration<NativeBackendTestPipelineOptions>(
      "test-talos-native-backend",
      "Lower Slang dialect input to native LLVM as an executable build does",
      buildNativeBackendTestPipeline);
  PassPipelineRegistration<SimulationNativeTestPipelineOptions>(
      "test-talos-simulation-to-native",
      "Build and lower a simulation-level native runtime fixture",
      buildSimulationNativeTestPipeline);
}
} // namespace talos
