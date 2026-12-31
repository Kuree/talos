#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace {

/// Prints the purity summary of each `talos.sv.symbol.subroutine` in the
/// module: `impure`, `pure`, or `reads <var>...`.
class SourcePurityAnalysisTestPass
    : public PassWrapper<SourcePurityAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SourcePurityAnalysisTestPass)
  StringRef getArgument() const final { return "test-talos-source-purity"; }
  StringRef getDescription() const final {
    return "print purity and external reads of talos.sv subroutines";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<talos::sim::TalosSimulationDialect>();
  }

  void runOnOperation() final {
    namespace ir = talos::ir;
    llvm::StringMap<Operation *> symbols;
    getOperation().walk([&](SymbolOpInterface sym) {
      symbols[sym.getName()] = sym.getOperation();
    });
    talos::analysis::SourcePurityAnalysis analysis(
        [&](SymbolRefAttr ref) -> Operation * {
          return ref ? symbols.lookup(ref.getLeafReference().getValue())
                     : nullptr;
        },
        talos::simlowering::readsRetainedStorage);
    getOperation().walk([&](ir::SVSubroutineSymbolOp function) {
      const auto &summary = analysis.analyzeFunction(function);
      llvm::errs() << function.getName().value_or("") << ": ";
      if (!summary.readOnly) {
        llvm::errs() << "impure\n";
        return;
      }
      if (summary.externalReads.empty()) {
        llvm::errs() << "pure\n";
        return;
      }
      llvm::errs() << "reads";
      for (auto read : summary.externalReads) {
        if (auto sym = dyn_cast<SymbolOpInterface>(read.declaration))
          llvm::errs() << ' ' << sym.getName();
      }
      llvm::errs() << '\n';
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

void talos::registerSourcePurityAnalysisTestPass() {
  PassRegistration<SourcePurityAnalysisTestPass>();
}
