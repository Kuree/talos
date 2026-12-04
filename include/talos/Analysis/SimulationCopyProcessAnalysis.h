//===- SimulationCopyProcessAnalysis.h - Copy admission ---------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_SIMULATIONCOPYPROCESSANALYSIS_H
#define TALOS_ANALYSIS_SIMULATIONCOPYPROCESSANALYSIS_H

#include <optional>

namespace talos::sim {
class SimDriverDriveOp;
class SimFuncOp;
}

namespace talos::analysis {

struct CaptureCopyProcess {
  unsigned source;
  unsigned destination;
};

/// Admit an Active port/continuous process consisting of an immediate packed
/// storage copy followed by a change wait on that same source. Both references
/// must be entry storage captures; no conversion, driver resolution, dynamic
/// selector, carried value, or other effect is admitted. Call before state
/// threading and packed lowering obscure this source shape.
bool isCaptureCopyProcess(sim::SimFuncOp function);
/// An independently scheduled port initialization assigning one packed
/// constant.
bool isConstantPortInitializer(sim::SimFuncOp function);
std::optional<CaptureCopyProcess>
getCaptureCopyProcess(sim::SimFuncOp function);

/// Find the sole drive in an Active port initializer of a packed constant,
/// or in an Active port/continuous process that reads one packed source,
/// drives its value (allowing packed views and two-to-four-state promotion),
/// and loops on a change of the same source. Fixed context lookups may remain
/// after capture specialization. This proves the drive's execution shape.
/// The caller must prove its exact target, immediate resolution and the
/// absence of other publishers of the resolved net.
sim::SimDriverDriveOp getNetCopyDrive(sim::SimFuncOp function);

} // namespace talos::analysis

#endif
