//===- SimulationEffectAnalysisTestPass.cpp - Print call-graph effects ----===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class SimulationEffectAnalysisTestPass final
    : public PassWrapper<SimulationEffectAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SimulationEffectAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-simulation-effects";
  }
  StringRef getDescription() const final {
    return "print interprocedural simulation effect summaries";
  }

  void runOnOperation() final {
    using Effect = talos::analysis::SimulationEffectAnalysis::Effect;
    ModuleOp module = getOperation();
    talos::analysis::SimulationEffectAnalysis analysis(module);
    module.walk([&](talos::sim::SimFuncOp function) {
      unsigned mask = analysis.get(function);
      llvm::errs() << "@" << function.getSymName() << " effects=";
      bool first = true;
      auto emit = [&](unsigned bit, StringRef name) {
        if (!(mask & bit))
          return;
        if (!first)
          llvm::errs() << ",";
        llvm::errs() << name;
        first = false;
      };
      emit(Effect::Write, "write");
      emit(Effect::Terminate, "terminate");
      emit(Effect::External, "external");
      emit(Effect::Suspend, "suspend");
      emit(Effect::Unknown, "unknown");
      if (first)
        llvm::errs() << "none";
      llvm::errs() << " read_only="
                   << (analysis.isReadOnly(function) ? "true" : "false")
                   << " harmless="
                   << (analysis.isHarmless(function) ? "true" : "false")
                   << "\n";
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerSimulationEffectAnalysisTestPass() {
  PassRegistration<SimulationEffectAnalysisTestPass>();
}

} // namespace talos
