//===- ActivationSupportAnalysis.h - What an activation needs --*- C++ -*-===//
#ifndef TALOS_ANALYSIS_ACTIVATIONSUPPORTANALYSIS_H
#define TALOS_ANALYSIS_ACTIVATIONSUPPORTANALYSIS_H

#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <memory>

namespace talos::analysis {

/// Whether the generated clock loop can run an operation itself.
enum class ActivationSupport {
  /// It can.
  Generated,
  /// It can for some variables, nets or callees. The storage layout and the
  /// callee decide.
  DependsOnTarget,
  /// Never: the whole activation, or the path to the operation, has to run in
  /// the runtime.
  Runtime,
};

/// The part of the admission of a process to the clock loop that needs only the
/// operations of the process. The planner of the clock loop and the passes that
/// merge processes before it use the same answers.
class ActivationSupportAnalysis {
public:
  ActivationSupport classify(mlir::Operation *operation);
  /// The first operation in `blocks`, or in a function that they call, that
  /// only the runtime can run.
  mlir::Operation *findRuntimeOperation(
      mlir::ArrayRef<mlir::Block *> blocks,
      llvm::function_ref<sim::SimFuncOp(sim::SimCallOp)> lookup);
  /// Whether values of `type` contain handles that the collector has to find.
  bool holdsManaged(mlir::Type type);
  /// Forget what was found in functions that have changed since.
  void clear() { hotPaths.clear(); }

private:
  bool canExecute(mlir::Operation *operation);

  llvm::DenseMap<mlir::Operation *, std::unique_ptr<NativeHotPathReachability>>
      hotPaths;
  llvm::DenseMap<mlir::Type, bool> managedTypes;
};

} // namespace talos::analysis

#endif
