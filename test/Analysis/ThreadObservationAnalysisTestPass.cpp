//===- ThreadObservationAnalysisTestPass.cpp - Print thread observation ---===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ThreadObservationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ThreadObservationAnalysisTestPass final
    : public PassWrapper<ThreadObservationAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      ThreadObservationAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-thread-observation";
  }
  StringRef getDescription() const final {
    return "print thread-observation and random-stream analysis facts";
  }

  void runOnOperation() final {
    ModuleOp module = getOperation();
    talos::analysis::ThreadObservationAnalysis analysis(module);
    llvm::errs() << "startup_workers_observed="
                 << (talos::analysis::observesStartupWorkers(module) ? "true"
                                                                     : "false")
                 << "\n";
    module.walk([&](Operation *op) {
      if (auto function = dyn_cast<talos::sim::SimFuncOp>(op)) {
        llvm::errs() << "@" << function.getSymName() << " observes="
                     << (analysis.observes(op) ? "true" : "false")
                     << " random_stream="
                     << (talos::analysis::mayUseRandomStream(function)
                             ? "true"
                             : "false")
                     << "\n";
      } else if (auto function = dyn_cast<LLVM::LLVMFuncOp>(op)) {
        llvm::errs() << "@" << function.getSymName() << " observes="
                     << (analysis.observes(op) ? "true" : "false") << "\n";
      }
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerThreadObservationAnalysisTestPass() {
  PassRegistration<ThreadObservationAnalysisTestPass>();
}

} // namespace talos
