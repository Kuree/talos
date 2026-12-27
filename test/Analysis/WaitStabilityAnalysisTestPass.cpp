//===- WaitStabilityAnalysisTestPass.cpp - Print stable receivers ---------===//

#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;

namespace {
class WaitStabilityTestPass
    : public PassWrapper<WaitStabilityTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(WaitStabilityTestPass)
  StringRef getArgument() const final { return "test-talos-wait-stability"; }
  StringRef getDescription() const final {
    return "print stable wait receivers";
  }
  void runOnOperation() final {
    getOperation().walk([](talos::sim::SimDesignOp design) {
      talos::analysis::WaitStabilityAnalysis analysis(design);
      design.walk([&](talos::sim::SimVirtualInterfaceScopeOp scope) {
        auto fn = scope->getParentOfType<talos::sim::SimFuncOp>();
        llvm::errs() << "@" << fn.getSymName()
                     << (analysis.isStable(scope.getInput()) ? " stable\n"
                                                             : " unknown\n");
      });
    });
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerWaitStabilityAnalysisTestPass() {
  PassRegistration<WaitStabilityTestPass>();
}
