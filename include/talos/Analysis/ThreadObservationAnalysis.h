#ifndef TALOS_ANALYSIS_THREADOBSERVATIONANALYSIS_H
#define TALOS_ANALYSIS_THREADOBSERVATIONANALYSIS_H

#include "mlir/IR/Operation.h"
#include "mlir/Pass/AnalysisManager.h"
#include "llvm/ADT/DenseMap.h"

namespace talos::sim {
class SimFuncOp;
} // namespace talos::sim

namespace talos::analysis {

/// Whether a function's complete executable closure can observe the process
/// that executes it as a thread: its identity and per-process state
/// (process::self and the process class, IEEE 1800-2023 9.7; the process RNG,
/// 18.14.1), named blocks that a disable can target (9.6.2), processes it forks
/// (9.3.2), and context DPI imports, which can reach any exported subroutine
/// (35.5.3). Simulation and lowered LLVM functions are both nodes of the call
/// graph; recursive SCCs and unresolved or dynamic callees are conservative.
class ThreadObservationAnalysis {
public:
  explicit ThreadObservationAnalysis(mlir::Operation *root);
  bool isInvalidated(const mlir::AnalysisManager::PreservedAnalyses &pa) const {
    return !pa.isPreserved<ThreadObservationAnalysis>();
  }
  /// Whether `function` (a simulation or LLVM function under the root) may
  /// observe its executing thread. Functions outside the root are assumed to.
  bool observes(mlir::Operation *function) const;

private:
  llvm::DenseMap<mlir::Operation *, bool> observing;
};

/// Can changing the number of private startup workers be observed through
/// source thread handles, VPI waiting-process/frame queries, or a context DPI
/// entry?
bool observesStartupWorkers(mlir::Operation *root);

/// Whether one operation, ignoring its callees, observes the executing thread.
bool observesExecutingThread(mlir::Operation *operation);

/// Whether a process may draw from its random stream, expose its own handle or
/// seed another activation (IEEE 1800-2023 18.14.2). Every call, including an
/// observer callback, may do so.
bool mayUseRandomStream(sim::SimFuncOp process);

} // namespace talos::analysis
#endif
