//===- ManagedCollectionAnalysisTestPass.cpp - Print GC poll facts --------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ManagedCollectionAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

void printSummary(unsigned mask) {
  bool first = true;
  auto emit = [&](StringRef label) {
    if (!first)
      llvm::errs() << ",";
    llvm::errs() << label;
    first = false;
  };
  if (mask & talos::analysis::ManagedCollectionAnalysis::Allocates)
    emit("allocates");
  if (mask & talos::analysis::ManagedCollectionAnalysis::Polls)
    emit("polls");
  if (first)
    llvm::errs() << "none";
}

class ManagedCollectionAnalysisTestPass final
    : public PassWrapper<ManagedCollectionAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      ManagedCollectionAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-managed-collection";
  }
  StringRef getDescription() const final {
    return "print managed heap allocation and poll-site analysis facts";
  }

  void runOnOperation() final {
    ModuleOp module = getOperation();
    talos::analysis::ManagedCollectionAnalysis analysis(module);
    module.walk([&](talos::sim::SimFuncOp function) {
      llvm::errs() << "@" << function.getSymName() << " summary=";
      printSummary(analysis.getSummary(function));
      llvm::errs() << " polls=" << analysis.getPollSites(function).size()
                   << "\n";
      for (Operation *site : analysis.getPollSites(function)) {
        llvm::errs() << "  poll before " << site->getName();
        if (auto tag = site->getAttrOfType<StringAttr>("test.tag"))
          llvm::errs() << " tag=" << tag.getValue();
        llvm::errs() << "\n";
      }
      function.walk([&](Operation *op) {
        if (!talos::analysis::isCompiledCall(op))
          return;
        llvm::errs() << "  call " << op->getName();
        if (auto tag = op->getAttrOfType<StringAttr>("test.tag"))
          llvm::errs() << " tag=" << tag.getValue();
        llvm::errs() << " summary=";
        printSummary(analysis.getCallSummary(op));
        llvm::errs() << "\n";
      });
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerManagedCollectionAnalysisTestPass() {
  PassRegistration<ManagedCollectionAnalysisTestPass>();
}

} // namespace talos
