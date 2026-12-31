//===- PostponedChangeAnalysis.h - Changes $strobe can't make ---*- C++ -*-===//

#ifndef TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
#define TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::analysis {

/// Each independent evaluation, including synchronous samples triggered
/// by block events in the call graph. Return them in discovery order.
llvm::SmallVector<sim::SimFuncOp> postponedRoots(sim::SimDesignOp design);

/// Whether a call needs a private body for the checks of 4.4.2.9.
bool needsPostponedChecks(sim::SimFuncOp function);

/// Diagnose unconditional writes to named storage and guard possible changes
/// at the point of effect in the Postponed region (IEEE 1800-2023 4.4.2.9).
/// Does nothing where talos-sim-private-argument-copies did it
/// before: optimizations can remove a write or hide that it is private.
mlir::LogicalResult verifyPostponedChanges(sim::SimDesignOp design);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
