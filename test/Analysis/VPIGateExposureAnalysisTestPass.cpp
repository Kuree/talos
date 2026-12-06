//===- VPIGateExposureAnalysisTestPass.cpp - Print gate exposures ---------===//

#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/VPIGateExposureAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;

namespace {
class VPIGateExposureAnalysisTestPass
    : public PassWrapper<VPIGateExposureAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(VPIGateExposureAnalysisTestPass)
  StringRef getArgument() const final { return "test-talos-vpi-gate-exposure"; }
  StringRef getDescription() const final {
    return "print the state each function publishes before a VPI delay site "
           "drive in the same activation";
  }
  void runOnOperation() final {
    bool invalid = false;
    getOperation().walk([&](talos::sim::SimDesignOp design) {
      talos::analysis::VPIGateExposureAnalysis analysis(design);
      for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
        if (!analysis.holdsSiteDrive(function))
          continue;
        auto exposure = analysis.analyze(function);
        if (failed(exposure)) {
          invalid = true;
          continue;
        }
        llvm::errs() << "@" << function.getSymName() << ":";
        if (exposure->empty())
          llvm::errs() << " none";
        for (const auto &range : exposure->ranges)
          llvm::errs() << " "
                       << (range.resource ==
                                   talos::schedule::ComputeResourceKind::Net
                               ? "net"
                               : "storage")
                       << " " << range.descriptor << "[" << range.low << ","
                       << range.low + range.width << ")";
        if (exposure->unknown)
          llvm::errs() << " unknown";
        llvm::errs() << '\n';
      }
    });
    if (invalid)
      signalPassFailure();
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerVPIGateExposureAnalysisTestPass() {
  PassRegistration<VPIGateExposureAnalysisTestPass>();
}
