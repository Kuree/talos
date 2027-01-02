//===- ObserverWriteAnalysisTestPass.cpp - Print wait-expression writes ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ObserverWriteAnalysisTestPass final
    : public PassWrapper<ObserverWriteAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ObserverWriteAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-observer-writes"; }
  StringRef getDescription() const final {
    return "print storage and net roots that wait expressions may write";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::HandleDataflowAnalysis handles(design);
    talos::analysis::ObserverWriteAnalysis analysis(design, handles);
    llvm::errs() << "design @" << design.getSymName()
                 << " any=" << (analysis.any() ? "true" : "false")
                 << " unknown="
                 << (analysis.mayWriteUnknown() ? "true" : "false") << "\n";
    for (auto storage : design.getOps<talos::sim::SimStorageDeclOp>()) {
      bool writes = analysis.mayWrite(
          talos::schedule::ComputeResourceKind::Storage, storage.getId());
      llvm::errs() << "  storage " << storage.getId()
                   << " may_write=" << (writes ? "true" : "false") << "\n";
    }
    for (auto net : design.getOps<talos::sim::SimNetDeclOp>()) {
      bool writes = analysis.mayWrite(talos::schedule::ComputeResourceKind::Net,
                                      net.getId());
      llvm::errs() << "  net " << net.getId()
                   << " may_write=" << (writes ? "true" : "false") << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerObserverWriteAnalysisTestPass() {
  PassRegistration<ObserverWriteAnalysisTestPass>();
}

} // namespace talos
