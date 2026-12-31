//===- EliminateDeadBoundaries.h - Simulation boundary pruning -*- C++ -*-===//

#ifndef TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_ELIMINATEDEADBOUNDARIES_H
#define TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_ELIMINATEDEADBOUNDARIES_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/ADT/BitVector.h"

namespace talos {

/// Optional pass-owned counters populated by the shared boundary eliminator.
struct EliminationStatistics {
  mlir::Pass::Statistic *functionsConsidered = nullptr;
  mlir::Pass::Statistic *abiPinnedFunctions = nullptr;
  mlir::Pass::Statistic *functionsPruned = nullptr;
  mlir::Pass::Statistic *argumentsRemoved = nullptr;
  mlir::Pass::Statistic *resultsRemoved = nullptr;
  mlir::Pass::Statistic *callOperandsRemoved = nullptr;
  mlir::Pass::Statistic *spawnOperandsRemoved = nullptr;
  mlir::Pass::Statistic *taskOperandsRemoved = nullptr;
  mlir::Pass::Statistic *returnOperandsRemoved = nullptr;
  mlir::Pass::Statistic *callsRebuilt = nullptr;
  mlir::Pass::Statistic *pureCallsErased = nullptr;
};

/// Run the shared whole-design boundary analysis and serial mutation.
mlir::LogicalResult
eliminateDeadSimulationBoundaries(sim::SimDesignOp design,
                                  bool eliminateResults, bool missedRemarks,
                                  EliminationStatistics statistics);

/// Removes the bindings of the arguments in `erase`, which `function` is about
/// to lose, and renumbers the others.
void eraseArgumentBindings(sim::SimFuncOp function,
                           const llvm::BitVector &erase);

} // namespace talos

#endif // TALOS_LIB_DIALECT_SIMULATION_TRANSFORMS_ELIMINATEDEADBOUNDARIES_H
