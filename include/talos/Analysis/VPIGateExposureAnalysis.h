//===- VPIGateExposureAnalysis.h - State published before a gate site -*-===//
//
// A VPI-writable gate without delays drives its outputs plainly through its
// delay site drives (VPIDelaySiteAttr) until VPI gives it delays (IEEE
// 1800-2023 38.32); its bytecode checks the gate at each such drive. A value
// change callback runs after the change (38.36.1, lrm-2023.txt:74046); the
// runtime calls it at the publication, while the publishing code still runs.
// If it gives a gate delays, the
// site drives that the same activation runs after that publication must use
// them, so the code must run as bytecode by then.
//
// This analysis finds, per function, the design state the function may
// publish while a site drive may still run before the activation suspends or
// returns: its exposed ranges. The runtime moves a process running the
// function to bytecode when a value change callback is registered on state
// that overlaps one. A backward dense dataflow analysis computes whether a
// site drive may lie ahead; a suspension ends the activation, and a loop
// back edge carries the fact.
//
// It also checks a compiler invariant: no foreign code (a context import or a
// user-defined system task's calltf) runs before a site drive in one
// activation, since a gate whose evaluation can run such code keeps delay
// cells instead (Prepare).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_VPIGATEEXPOSUREANALYSIS_H
#define TALOS_ANALYSIS_VPIGATEEXPOSUREANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>

namespace talos::sim {
class SimDesignOp;
class SimFuncOp;
} // namespace talos::sim

namespace talos::analysis {

struct VPIGateExposure {
  /// Bits [low, low + width) of a net or storage descriptor.
  struct Range {
    schedule::ComputeResourceKind resource;
    uint64_t descriptor;
    uint64_t low, width;
  };
  llvm::SmallVector<Range> ranges;
  /// A publication whose target the analysis cannot name.
  bool unknown = false;
  bool empty() const { return ranges.empty() && !unknown; }
};

class VPIGateExposureAnalysis {
public:
  explicit VPIGateExposureAnalysis(sim::SimDesignOp design);

  /// Whether `function`, or a function it calls, holds a site drive.
  bool holdsSiteDrive(sim::SimFuncOp function) const;

  /// The exposure of `function`. Fails, with an error at the operation, when
  /// foreign code may run before a site drive in one activation.
  mlir::FailureOr<VPIGateExposure> analyze(sim::SimFuncOp function) const;

  /// What a function and the functions it calls may do.
  struct Summary {
    bool siteDrive = false;
    bool foreign = false;
    bool publishes = false;
  };
  /// The summary of the function a simulation.call runs; std::nullopt for a
  /// call it cannot resolve.
  std::optional<Summary> calleeSummary(mlir::Operation *call) const;

private:
  HandleDataflowAnalysis handles;
  llvm::DenseMap<mlir::StringAttr, mlir::Operation *> functions;
  llvm::DenseMap<mlir::Operation *, Summary> summaries;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_VPIGATEEXPOSUREANALYSIS_H
