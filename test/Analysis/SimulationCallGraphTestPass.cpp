//===- SimulationCallGraphTestPass.cpp - Test SimulationCallGraph ---------===//

#include "AnalysisTestPasses.h"
#include "talos/Analysis/SimulationCallGraph.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class SimulationCallGraphTestPass final
    : public PassWrapper<SimulationCallGraphTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SimulationCallGraphTestPass)

  StringRef getArgument() const override { return "test-talos-call-graph"; }
  StringRef getDescription() const override {
    return "Print SimulationCallGraph edges, callers, and recursion facts";
  }

  void runOnOperation() override {
    talos::analysis::SimulationCallGraph graph(getOperation());
    ArrayRef<talos::sim::SimFuncOp> functions = graph.getFunctions();
    for (unsigned index = 0; index != functions.size(); ++index) {
      talos::sim::SimFuncOp function = functions[index];
      bool recursive = graph.isRecursive(function);
      auto callers = graph.getCallers(function);
      llvm::errs() << "@" << function.getSymName()
                   << " recursive=" << (recursive ? "true" : "false")
                   << " callers=" << callers.size() << " calls=[";
      bool first = true;
      for (const auto &site : graph.getCallSites(index)) {
        if (!first)
          llvm::errs() << ", ";
        first = false;
        llvm::errs() << site.operation->getName().getStringRef() << "->";
        if (site.unresolved) {
          llvm::errs() << "?";
          continue;
        }
        llvm::errs() << "{";
        for (unsigned i = 0; i != site.callees.size(); ++i) {
          if (i)
            llvm::errs() << ",";
          talos::sim::SimFuncOp callee = functions[site.callees[i]];
          llvm::errs() << "@" << callee.getSymName();
        }
        llvm::errs() << "}";
      }
      llvm::errs() << "]\n";
    }
  }
};

} // namespace

namespace talos {
void registerSimulationCallGraphTestPass() {
  PassRegistration<SimulationCallGraphTestPass>();
}
} // namespace talos
