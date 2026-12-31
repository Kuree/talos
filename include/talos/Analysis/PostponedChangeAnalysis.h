//===- PostponedChangeAnalysis.h - Changes $strobe can't make ---*- C++ -*-===//

#ifndef TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
#define TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::analysis {

/// Reports what the functions of `design` that run in the Postponed region, or
/// the subroutines that they call, change in the design (IEEE 1800-2023
/// 4.4.2.9). Does nothing where talos-sim-private-argument-copies did it
/// before: optimizations can remove a write or hide that it is private.
mlir::LogicalResult verifyPostponedChanges(sim::SimDesignOp design);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_POSTPONEDCHANGEANALYSIS_H
