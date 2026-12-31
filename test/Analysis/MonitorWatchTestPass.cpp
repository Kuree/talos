//===- MonitorWatchTestPass.cpp - Print monitors without subscriptions ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/MonitorWatchAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class MonitorWatchTestPass
    : public PassWrapper<MonitorWatchTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MonitorWatchTestPass)

  StringRef getArgument() const final { return "test-talos-monitor-watch"; }
  StringRef getDescription() const final {
    return "print which $monitor processes subscribe to nothing";
  }

  void runOnOperation() final {
    auto monitors =
        talos::analysis::MonitorWatchAnalysis::compute(getOperation());
    for (auto function : getOperation().getOps<talos::sim::SimFuncOp>()) {
      if (talos::sim::has<talos::sim::metadata::PersistentMonitor>(function))
        llvm::errs() << "@" << function.getSymName() << ": "
                     << (monitors.isWatched(function) ? "watched"
                                                      : "subscribed")
                     << "\n";
      else if (function.getEntryKind() == talos::sim::EntryKind::Observer)
        llvm::errs() << "@" << function.getSymName() << ": "
                     << (monitors.isArgument(function) ? "argument"
                                                       : "observer")
                     << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerMonitorWatchTestPass() {
  PassRegistration<MonitorWatchTestPass>();
}

} // namespace talos
