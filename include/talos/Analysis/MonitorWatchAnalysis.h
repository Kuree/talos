//===- MonitorWatchAnalysis.h - Monitors without subscriptions --*- C++ -*-===//

#ifndef TALOS_ANALYSIS_MONITORWATCHANALYSIS_H
#define TALOS_ANALYSIS_MONITORWATCHANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/ADT/DenseSet.h"

namespace talos::analysis {

/// The $monitor and $fmonitor processes whose arguments read nothing but fixed
/// ranges of static storage and nets (IEEE 1800-2023 21.2.3, 21.3.2). The end
/// of each time slot compares that state with what it was, in the generated
/// clock loop or in the runtime (MonitorWaits.cpp), and calls such a monitor
/// for a difference. It subscribes to nothing, so no write has to publish its
/// transition for it, and it is no part of the work of a time slot in which its
/// arguments keep their values.
class MonitorWatchAnalysis {
public:
  MonitorWatchAnalysis() = default;
  explicit MonitorWatchAnalysis(llvm::ArrayRef<sim::SimFuncOp> functions);
  static MonitorWatchAnalysis compute(sim::SimDesignOp design);

  /// Whether `function` is such a monitor.
  bool isWatched(sim::SimFuncOp function) const {
    return monitors.contains(function);
  }
  /// Whether `function` is the observer of such monitors and of nothing else.
  /// The monitors evaluate their arguments themselves, so nothing calls it.
  bool isArgument(sim::SimFuncOp function) const {
    return arguments.contains(function);
  }

private:
  llvm::DenseSet<mlir::Operation *> monitors;
  llvm::DenseSet<mlir::Operation *> arguments;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_MONITORWATCHANALYSIS_H
