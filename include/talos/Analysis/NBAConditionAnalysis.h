//===- NBAConditionAnalysis.h - Conditions over NBA targets -----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_NBACONDITIONANALYSIS_H
#define TALOS_ANALYSIS_NBACONDITIONANALYSIS_H

#include "mlir/Support/LLVM.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include <cstdint>

namespace talos::sim {
class SimDesignOp;
} // namespace talos::sim

namespace talos::analysis {

/// Finds the waits whose condition can see the order of two nonblocking
/// assignments. An `iff` condition is tested when the event occurs, and a
/// `disable iff` or another computed event expression when an operand changes
/// (IEEE 1800-2023 9.4.2, 9.4.2.3, 16.12). The updates of an NBA region take
/// place one after the other in the order of the assignments (4.6(b), 10.4.2).
/// So a condition that depends on the targets of two of them, its event among
/// them, has the value that this order gives it. A process that reads the
/// variables when it runs does so after the last update and cannot tell.
///
/// The analysis reads the compute graph, in which the effects of a wait include
/// those of the functions that its condition calls and are resolved through
/// connected nets. A port or a continuous assignment with one source counts as
/// that source. Without a graph, or where an effect does not name its variable,
/// the answer is that the order may be seen.
class NBAConditionAnalysis {
public:
  explicit NBAConditionAnalysis(sim::SimDesignOp design);

  bool maySeeOrder() const { return !graphKnown || !conditions.empty(); }

  struct Condition {
    mlir::StringRef process;
    uint32_t block;
  };
  /// The waits with such a condition, in the order of the graph.
  mlir::ArrayRef<Condition> getConditions() const { return conditions; }

private:
  bool graphKnown = false;
  mlir::SmallVector<Condition> conditions;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_NBACONDITIONANALYSIS_H
