//===- FindTimeDependentArguments.cpp - When to evaluate $monitor arguments ==//

#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFINDTIMEDEPENDENTARGUMENTSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
class TalosSimFindTimeDependentArgumentsPass final
    : public impl::TalosSimFindTimeDependentArgumentsPassBase<
          TalosSimFindTimeDependentArgumentsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SmallVector<sim::SimObserverBindOp> bindings;
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
      if (sim::has<sim::metadata::PersistentMonitor>(function))
        function.walk([&](sim::SimObserverBindOp binding) {
          bindings.push_back(binding);
        });
    if (bindings.empty())
      return;
    using Analysis = analysis::TaskActivationAnalysis;
    // What a DPI call reads outside the design is not known. Such an argument
    // is compared when the design state that it depends on changes.
    Analysis activations(design, [](sim::SimDPICallOp) { return false; });
    SymbolTable symbols(design);
    for (sim::SimObserverBindOp binding : bindings) {
      auto observer = symbols.lookup<sim::SimFuncOp>(binding.getEvaluator());
      if (!observer)
        continue;
      if (activations.has(observer, Analysis::FollowsTime))
        sim::set<sim::metadata::ObserverFollowsTime>(
            observer, UnitAttr::get(&getContext()));
      if (activations.has(observer, Analysis::Writes))
        sim::set<sim::metadata::ObserverHasEffects>(
            observer, UnitAttr::get(&getContext()));
    }
  }
};
} // namespace
} // namespace talos
