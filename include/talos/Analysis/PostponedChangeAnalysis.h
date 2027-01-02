//===- PostponedChangeAnalysis.h - Changes $strobe can't make ---*- C++ -*-===//

#ifndef TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
#define TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/StringRef.h"

namespace talos::analysis {

/// Read-only classification of a simulation operation's forbidden Postponed
/// region effect (IEEE 1800-2023 4.4.2.9).
struct PostponedEffect {
  mlir::Value reference;
  llvm::StringRef action;
  bool scheduled = false;
};

/// Classify the Postponed-region effect of `operation`. `root` is true when
/// `operation` sits directly in the root monitor/strobe/sample function.
PostponedEffect getPostponedEffect(mlir::Operation *operation, bool root);

/// Each independent evaluation, including synchronous samples triggered
/// by block events in the call graph. Return them in discovery order.
llvm::SmallVector<sim::SimFuncOp> postponedRoots(sim::SimDesignOp design);

/// Whether a call needs a private body for the checks of 4.4.2.9.
bool needsPostponedChecks(sim::SimFuncOp function);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
