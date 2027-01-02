//===- SimulationVPIAnalysis.cpp - VPI capability policy ----------------===//

#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/Support/ErrorHandling.h"

namespace talos::analysis {

SimulationVPIAnalysis SimulationVPIAnalysis::compute(sim::SimDesignOp design) {
  SimulationVPIAnalysis result;
  schedule::ComputeGraphAttr graph =
      design ? schedule::getComputeGraph(design) : schedule::ComputeGraphAttr{};
  if (graph) {
    result.mode = graph.getVpi();
    result.computeGraph = true;
    if (result.mode == schedule::ComputeVPIMode::Read)
      if (auto module = design->getParentOfType<mlir::ModuleOp>())
        result.subscriberGuards =
            native::has<native::ReadableEvalState>(module);
  }
  return result;
}

bool needsContinuousContributionHistory(sim::SimDesignOp design) {
  auto vpi = SimulationVPIAnalysis::compute(design);
  if (!vpi.requiresPublicationGuards() || vpi.allowsWrite() ||
      !native::has<native::ClosedExecutable>(
          design->getParentOfType<mlir::ModuleOp>()))
    return true;
  return design
      .walk([](mlir::Operation *op) {
        return mlir::isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                         sim::SimReleaseOverrideOp>(op)
                   ? mlir::WalkResult::interrupt()
                   : mlir::WalkResult::advance();
      })
      .wasInterrupted();
}

SimulationVPIAnalysis
SimulationVPIAnalysis::forMode(schedule::ComputeVPIMode mode) {
  SimulationVPIAnalysis result;
  result.mode = mode;
  return result;
}

schedule::ComputeObservabilityKind
SimulationVPIAnalysis::getObservability() const {
  switch (mode) {
  case schedule::ComputeVPIMode::Off:
    return schedule::ComputeObservabilityKind::Invisible;
  case schedule::ComputeVPIMode::Read:
    return schedule::ComputeObservabilityKind::SafePoint;
  case schedule::ComputeVPIMode::Full:
    return schedule::ComputeObservabilityKind::ExternallyWritable;
  }
  llvm_unreachable("unknown VPI mode");
}

bool SimulationVPIAnalysis::allowsRead() const {
  return mode != schedule::ComputeVPIMode::Off;
}

bool SimulationVPIAnalysis::allowsWrite() const {
  return mode == schedule::ComputeVPIMode::Full;
}

} // namespace talos::analysis
