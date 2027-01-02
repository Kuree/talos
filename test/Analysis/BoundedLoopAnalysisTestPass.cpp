//===- BoundedLoopAnalysisTestPass.cpp - Print bounded loop proofs --------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class BoundedLoopAnalysisTestPass final
    : public PassWrapper<BoundedLoopAnalysisTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(BoundedLoopAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-bounded-loops"; }
  StringRef getDescription() const final {
    return "print bounded loop induction proofs and finite control-flow facts";
  }

  void runOnOperation() final {
    getOperation().walk([&](talos::sim::SimFuncOp function) {
      if (function.isExternal())
        return;
      auto loops = talos::analysis::analyzeBoundedLoops(function.getBody());
      auto activationLoops =
          talos::analysis::analyzeActivationBoundedLoops(function.getBody());
      bool finite =
          talos::analysis::hasFiniteControlFlow(function.getBody(), loops);
      llvm::errs() << "@" << function.getSymName()
                   << " finite=" << (finite ? "true" : "false")
                   << " loops=" << loops.size()
                   << " activation_loops=" << activationLoops.size() << "\n";
      for (auto [index, loop] : llvm::enumerate(loops)) {
        llvm::errs() << "  loop " << index << " init=" << loop.init
                     << " limit=" << loop.limit << " stride=" << loop.stride
                     << " add=" << (loop.isAdd ? "true" : "false")
                     << " signed=" << (loop.signedCompare ? "true" : "false");
        if (auto body = talos::analysis::getInductionRange(loop, false))
          llvm::errs() << " body=[" << body->smin() << "," << body->smax()
                       << "]";
        if (auto exit = talos::analysis::getInductionRange(loop, true))
          llvm::errs() << " exit=[" << exit->smin() << "," << exit->smax()
                       << "]";
        llvm::errs() << "\n";
      }
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerBoundedLoopAnalysisTestPass() {
  PassRegistration<BoundedLoopAnalysisTestPass>();
}

} // namespace talos
