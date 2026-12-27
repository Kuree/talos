//===- WaitStabilityAnalysis.h - Stable wait receivers ----------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_WAITSTABILITYANALYSIS_H
#define TALOS_ANALYSIS_WAITSTABILITYANALYSIS_H

#include "mlir/IR/Value.h"
#include "llvm/ADT/DenseSet.h"

namespace talos::sim {
class SimDesignOp;
}
namespace talos::analysis {

/// Fork arguments that always reference automatic class handle cells (6.21).
/// The cell can be reassigned while the fork is waiting.
class AutomaticCaptureAnalysis {
public:
  explicit AutomaticCaptureAnalysis(sim::SimDesignOp design);
  bool isAutomatic(mlir::Value cell) const { return cells.contains(cell); }

private:
  llvm::DenseSet<mlir::Value> cells;
};

/// Whether the same receiver expression, evaluated again in this activation,
/// must select the same interface throughout a suspension (IEEE 1800-2023
/// 9.4.2, 25.9). Assumes a closed design with no external writes.
class WaitStabilityAnalysis {
public:
  explicit WaitStabilityAnalysis(sim::SimDesignOp design);
  bool isStable(mlir::Value receiver) const {
    return stable.contains(receiver);
  }

private:
  llvm::DenseSet<mlir::Value> stable;
};

} // namespace talos::analysis
#endif
