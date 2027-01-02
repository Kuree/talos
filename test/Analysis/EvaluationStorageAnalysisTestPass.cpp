//===- EvaluationStorageAnalysisTestPass.cpp - Print evaluation ownership -===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class EvaluationStorageAnalysisTestPass final
    : public PassWrapper<EvaluationStorageAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      EvaluationStorageAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-evaluation-storage";
  }
  StringRef getDescription() const final {
    return "print evaluation call reachability and private object facts";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::DesignOrigins origins(design);
    for (talos::sim::SimFuncOp function :
         design.getOps<talos::sim::SimFuncOp>()) {
      if (!function->hasAttr("test.eval_root"))
        continue;
      talos::analysis::EvaluationStorageAnalysis analysis(function, origins);
      llvm::errs() << "root @" << function.getSymName() << " reachable=[";
      bool first = true;
      for (const auto &[op, calls] : analysis.getCallers()) {
        if (!first)
          llvm::errs() << ",";
        llvm::errs() << cast<talos::sim::SimFuncOp>(op).getSymName();
        first = false;
      }
      llvm::errs() << "]\n";
      function.walk([&](Operation *op) {
        auto tag = op->getAttrOfType<StringAttr>("test.tag");
        if (!tag || op->getNumResults() != 1)
          return;
        Value result = op->getResult(0);
        if (isa<talos::sim::ClassHandleType>(result.getType()))
          llvm::errs() << "  object tag=" << tag.getValue() << " private="
                       << (analysis.isPrivateObject(result) ? "true" : "false")
                       << "\n";
      });
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerEvaluationStorageAnalysisTestPass() {
  PassRegistration<EvaluationStorageAnalysisTestPass>();
}

} // namespace talos
