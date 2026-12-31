//===- ProceduralPathWriterAnalysisTestPass.cpp - Specify path writers ----===//

#include "AnalysisTestPasses.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/ProceduralPathWriterAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

using namespace mlir;

namespace {
class ProceduralPathWriterAnalysisTestPass
    : public PassWrapper<ProceduralPathWriterAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      ProceduralPathWriterAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-procedural-path-writers";
  }
  StringRef getDescription() const final {
    return "print which functions may write a procedural specify path output";
  }
  void runOnOperation() final {
    auto &writers =
        getAnalysis<talos::analysis::ProceduralPathWriterAnalysis>();
    for (auto fn : getOperation().getOps<talos::sim::SimFuncOp>())
      llvm::errs() << "@" << fn.getSymName()
                   << (writers.mayWrite(fn) ? " may-write\n" : " no-write\n");
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerProceduralPathWriterAnalysisTestPass() {
  PassRegistration<ProceduralPathWriterAnalysisTestPass>();
}
