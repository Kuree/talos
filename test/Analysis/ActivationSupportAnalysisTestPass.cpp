//===- ActivationSupportAnalysisTestPass.cpp ------------------------------===//

#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/ActivationSupportAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;

namespace {

static StringRef supportName(talos::analysis::ActivationSupport support) {
  switch (support) {
  case talos::analysis::ActivationSupport::Generated:
    return "generated";
  case talos::analysis::ActivationSupport::DependsOnTarget:
    return "depends";
  case talos::analysis::ActivationSupport::Runtime:
    return "runtime";
  }
  return "unknown";
}

class ActivationSupportAnalysisTestPass
    : public PassWrapper<ActivationSupportAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      ActivationSupportAnalysisTestPass)
  StringRef getArgument() const final {
    return "test-talos-activation-support";
  }
  StringRef getDescription() const final {
    return "print ActivationSupportAnalysis classification for marked ops";
  }
  void runOnOperation() final {
    talos::analysis::ActivationSupportAnalysis support;
    getOperation().walk([&](talos::sim::SimDesignOp design) {
      SymbolTable symbols(design);
      for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
        function.walk([&](Operation *op) {
          if (auto tag = op->getAttrOfType<StringAttr>("test.support"))
            llvm::errs() << function.getSymName() << ": " << tag.getValue()
                         << " = " << supportName(support.classify(op)) << '\n';
        });
        if (function->hasAttr("test.find_runtime")) {
          SmallVector<Block *> blocks;
          for (Block &block : function.getBody())
            blocks.push_back(&block);
          Operation *found = support.findRuntimeOperation(
              blocks, [&](talos::sim::SimCallOp call) {
                return symbols.lookup<talos::sim::SimFuncOp>(call.getCallee());
              });
          llvm::errs() << function.getSymName() << ": find_runtime = "
                       << (found ? found->getName().getStringRef() : "none")
                       << '\n';
        }
      }
    });
  }
};

} // namespace

void talos::registerActivationSupportAnalysisTestPass() {
  PassRegistration<ActivationSupportAnalysisTestPass>();
}
