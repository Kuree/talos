//===- TaskActivationAnalysisTestPass.cpp - Print task activation facts ---===//

#include "AnalysisTestPasses.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;

namespace {
class TaskActivationAnalysisTestPass
    : public PassWrapper<TaskActivationAnalysisTestPass,
                         OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(TaskActivationAnalysisTestPass)
  StringRef getArgument() const final { return "test-talos-task-activation"; }
  StringRef getDescription() const final {
    return "print what running each subroutine may do to its caller";
  }
  void runOnOperation() final {
    using Analysis = talos::analysis::TaskActivationAnalysis;
    getOperation().walk([](talos::sim::SimDesignOp design) {
      talos::analysis::DPIEffectAnalysis effects(design);
      Analysis analysis(design, [&](talos::sim::SimDPICallOp call) {
        return effects.mayReachDesignThroughExports(call);
      });
      for (auto function : design.getOps<talos::sim::SimFuncOp>()) {
        if (function.isExternal())
          continue;
        llvm::errs() << "@" << function.getSymName() << ":";
        for (auto [fact, name] :
             {std::pair{Analysis::Suspends, "suspends"},
              {Analysis::EnablesTask, "enables-task"},
              {Analysis::KeepsActivation, "keeps-activation"},
              {Analysis::LatchesTermination, "latches-termination"},
              {Analysis::KillsCaller, "kills-caller"},
              {Analysis::ControlsProcesses, "controls-processes"},
              {Analysis::ExitsCaller, "exits-caller"},
              {Analysis::FollowsTime, "follows-time"}})
          if (analysis.has(function, fact))
            llvm::errs() << ' ' << name;
        if (function.getEntryKind() == talos::sim::EntryKind::Task)
          llvm::errs() << (analysis.isNonSuspending(function)
                               ? " nonsuspending"
                               : "")
                       << (analysis.isNonSuspending(function,
                                                    /*taskEnables=*/false)
                               ? " leaf"
                               : "");
        llvm::errs() << '\n';
      }
    });
    markAllAnalysesPreserved();
  }
};
} // namespace

void talos::registerTaskActivationAnalysisTestPass() {
  PassRegistration<TaskActivationAnalysisTestPass>();
}
