//===- FindReadOnlyConditions.cpp - Wait conditions that only read --------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFINDREADONLYCONDITIONSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
class TalosSimFindReadOnlyConditionsPass final
    : public impl::TalosSimFindReadOnlyConditionsPassBase<
          TalosSimFindReadOnlyConditionsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SymbolTable symbols(design);
    llvm::SetVector<sim::SimFuncOp> observers;
    design.walk([&](sim::SimSuspendObserveOp wait) {
      if (!schedule::has<schedule::Field::ConditionWait>(wait))
        return;
      for (Value condition : wait.getPrimaries())
        if (auto binding = condition.getDefiningOp<sim::SimObserverBindOp>())
          if (auto observer =
                  symbols.lookup<sim::SimFuncOp>(binding.getEvaluator()))
            observers.insert(observer);
    });
    if (observers.empty()) {
      markAllAnalysesPreserved();
      return;
    }
    using Analysis = analysis::TaskActivationAnalysis;
    Analysis activations(
        design, [](sim::SimDPICallOp call) { return !call.getIsPure(); });
    for (sim::SimFuncOp observer : observers)
      if (!activations.has(observer, Analysis::Writes) &&
          !activations.has(observer, Analysis::ControlsProcesses))
        sim::set<sim::metadata::ObserverReadsOnly>(
            observer, UnitAttr::get(&getContext()));
    markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }
};
} // namespace
} // namespace talos
