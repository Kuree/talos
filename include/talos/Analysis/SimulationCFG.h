//===- SimulationCFG.h - Simulation CFG structural queries ------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_SIMULATIONCFG_H
#define TALOS_ANALYSIS_SIMULATIONCFG_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseSet.h"

namespace mlir {
class Block;
} // namespace mlir

namespace talos::analysis {

/// Blocks that control can return to later in the process lifetime, including
/// across suspension boundaries. Computed once per function in linear time.
using ReexecutingBlockSet = llvm::DenseSet<mlir::Block *>;
ReexecutingBlockSet getReexecutingBlocks(sim::SimFuncOp function);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_SIMULATIONCFG_H
