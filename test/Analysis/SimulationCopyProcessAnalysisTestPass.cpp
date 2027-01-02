//===- SimulationCopyProcessAnalysisTestPass.cpp - Print copy processes ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/SimulationCopyProcessAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class SimulationCopyProcessAnalysisTestPass final
    : public PassWrapper<SimulationCopyProcessAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      SimulationCopyProcessAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-copy-processes"; }
  StringRef getDescription() const final {
    return "print simple packed capture-copy processes admitted by analysis";
  }

  void runOnOperation() final {
    for (auto function : getOperation().getOps<talos::sim::SimFuncOp>()) {
      llvm::errs() << "@" << function.getSymName();
      if (auto copy = talos::analysis::getCaptureCopyProcess(function))
        llvm::errs() << " copy src=" << copy->source
                     << " dst=" << copy->destination << "\n";
      else
        llvm::errs() << " none\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerSimulationCopyProcessAnalysisTestPass() {
  PassRegistration<SimulationCopyProcessAnalysisTestPass>();
}

} // namespace talos
