//===- WaitCoverage.h - What a repeating wait may leave out ----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_WAITCOVERAGE_H
#define TALOS_ANALYSIS_WAITCOVERAGE_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/SmallVector.h"
#include <optional>

namespace talos::analysis {

/// The only wait of a process, for any change of some objects.
struct ChangeWait {
  mlir::Operation *op;
  llvm::SmallVector<mlir::Value> watched;
};

/// None if the process has another wait, or waits for an edge, a condition or
/// another event region.
std::optional<ChangeWait> getChangeWait(sim::SimFuncOp function);

/// The bits that a handle can refer to. A selection by an index can be any
/// element of its parent. None if they are not known. Roots are those of
/// ActivationMemoryAnalysis::getRoot().
std::optional<Range> getHandleRange(const HandleFacts &facts,
                                    mlir::Value handle);

/// Whether a wait for `watched` wakes for each change of one of `reads`. Only
/// then may a pass replace the wait by one for what the process reads.
/// Otherwise the process sees a change of the other reads when it runs for
/// another reason: `assign q = a + f(c)` runs when c changes, and then uses
/// the new value of a variable that only the body of f names (IEEE 1800-2023
/// 10.3.2). A wait for less than `watched` could lose that run.
bool coversReads(const HandleFacts &facts, mlir::ValueRange watched,
                 Ranges reads);

/// Whether the wait hands values to the next run. Such a process can count its
/// runs, so a run that reads the same values again can still make a difference.
bool carriesState(const ChangeWait &wait);

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_WAITCOVERAGE_H
