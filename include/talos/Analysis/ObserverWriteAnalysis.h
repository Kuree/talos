//===- ObserverWriteAnalysis.h - What wait expressions write ----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_OBSERVERWRITEANALYSIS_H
#define TALOS_ANALYSIS_OBSERVERWRITEANALYSIS_H

#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "llvm/ADT/DenseSet.h"

#include <cstdint>

namespace talos::sim {
class SimDesignOp;
} // namespace talos::sim

namespace talos::analysis {
class HandleDataflowAnalysis;

/// The variables and nets that the expressions of a design's waits may write
/// through the subroutines they call (IEEE 1800-2023 9.4.2, 9.4.2.3, 9.4.3,
/// 13.4). The runtime evaluates such an expression while a process publishes a
/// change that the expression reads. A write, a drive or an event trigger may
/// thus change these variables too before the process goes on, also through a
/// chain of other expressions.
class ObserverWriteAnalysis {
public:
  /// `handles` belongs to `design`.
  ObserverWriteAnalysis(sim::SimDesignOp design,
                        const HandleDataflowAnalysis &handles);
  /// Whether any expression may write.
  bool any() const { return unknown || !roots.empty(); }
  /// Whether an expression may write what the analysis cannot name, as through
  /// a ref argument.
  bool mayWriteUnknown() const { return unknown; }
  bool mayWrite(schedule::ComputeResourceKind kind, uint64_t descriptor) const {
    return unknown || roots.contains({static_cast<unsigned>(kind), descriptor});
  }

private:
  llvm::DenseSet<std::pair<unsigned, uint64_t>> roots;
  bool unknown = false;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_OBSERVERWRITEANALYSIS_H
