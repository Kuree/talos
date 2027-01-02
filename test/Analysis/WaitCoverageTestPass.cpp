//===- WaitCoverageTestPass.cpp - Print change-wait coverage facts --------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/WaitCoverage.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class WaitCoverageTestPass final
    : public PassWrapper<WaitCoverageTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(WaitCoverageTestPass)

  StringRef getArgument() const final { return "test-talos-wait-coverage"; }
  StringRef getDescription() const final {
    return "print repeating change-wait handle ranges and read coverage";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::HandleDataflowAnalysis handleAnalysis(design);
    for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
      if (function.isExternal())
        continue;
      auto wait = talos::analysis::getChangeWait(function);
      llvm::errs() << "@" << function.getSymName();
      if (!wait) {
        llvm::errs() << " none\n";
        continue;
      }
      auto handles = handleAnalysis.analyze(function);
      talos::analysis::Ranges reads;
      function.walk([&](talos::sim::SimRefLoadOp load) {
        if (auto range = talos::analysis::getHandleRange(handles.facts,
                                                         load.getReference()))
          reads.push_back(*range);
      });
      talos::analysis::normalize(reads);
      llvm::errs() << " watched=" << wait->watched.size() << " carries_state="
                   << (talos::analysis::carriesState(*wait) ? "true" : "false")
                   << " covers_reads="
                   << (talos::analysis::coversReads(handles.facts,
                                                    wait->watched, reads)
                           ? "true"
                           : "false")
                   << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerWaitCoverageTestPass() {
  PassRegistration<WaitCoverageTestPass>();
}

} // namespace talos
