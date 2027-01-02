//===- PostponedChangeAnalysisTestPass.cpp - Print Postponed effects ------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class PostponedChangeAnalysisTestPass final
    : public PassWrapper<PostponedChangeAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PostponedChangeAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-postponed-changes"; }
  StringRef getDescription() const final {
    return "print Postponed region roots and forbidden effect classifications";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    auto roots = talos::analysis::postponedRoots(design);
    llvm::errs() << "design @" << design.getSymName() << " roots=[";
    for (auto [index, root] : llvm::enumerate(roots)) {
      if (index)
        llvm::errs() << ",";
      llvm::errs() << root.getSymName();
    }
    llvm::errs() << "]\n";
    for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
      bool isRoot = llvm::is_contained(roots, function);
      llvm::errs() << "  @" << function.getSymName() << " needs_checks="
                   << (talos::analysis::needsPostponedChecks(function)
                           ? "true"
                           : "false")
                   << "\n";
      function.walk([&](Operation *op) {
        if (op == function)
          return;
        auto effect = talos::analysis::getPostponedEffect(op, isRoot);
        if (!effect.reference && effect.action.empty() && !effect.scheduled)
          return;
        llvm::errs() << "    " << op->getName();
        if (effect.reference)
          llvm::errs() << " ref";
        if (!effect.action.empty())
          llvm::errs() << " action=\"" << effect.action << "\"";
        if (effect.scheduled)
          llvm::errs() << " scheduled";
        llvm::errs() << "\n";
      });
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerPostponedChangeAnalysisTestPass() {
  PassRegistration<PostponedChangeAnalysisTestPass>();
}

} // namespace talos
