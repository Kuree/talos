//===- FindTimeDependentArguments.cpp - When to evaluate $monitor arguments ==//

#include "EliminateDeadBoundaries.h"

#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"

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
    // The monitors that have an argument with an effect.
    llvm::SmallPtrSet<Operation *, 4> effects;
    llvm::MapVector<sim::SimFuncOp, SmallVector<sim::SimObserverBindOp>> uses;
    for (sim::SimObserverBindOp binding : bindings) {
      auto observer = symbols.lookup<sim::SimFuncOp>(binding.getEvaluator());
      if (!observer || activations.has(observer, Analysis::Writes))
        effects.insert(binding->getParentOfType<sim::SimFuncOp>());
      if (!observer)
        continue;
      uses[observer].push_back(binding);
      if (activations.has(observer, Analysis::FollowsTime))
        sim::set<sim::metadata::ObserverFollowsTime>(
            observer, UnitAttr::get(&getContext()));
      if (activations.has(observer, Analysis::Writes))
        sim::set<sim::metadata::ObserverHasEffects>(
            observer, UnitAttr::get(&getContext()));
    }
    auto hasEffects = [&](sim::SimObserverBindOp binding) {
      return effects.contains(binding->getParentOfType<sim::SimFuncOp>());
    };
    for (sim::SimObserverBindOp binding : bindings)
      if (!hasEffects(binding))
        binding->getParentOfType<sim::SimFuncOp>().walk(
            [](sim::SimMonitorSampledOp sampled) {
              OpBuilder builder(sampled);
              Value never =
                  arith::ConstantIntOp::create(builder, sampled.getLoc(), 0, 1);
              sampled.replaceAllUsesWith(never);
              sampled.erase();
            });
    for (auto &[observer, observerBindings] : uses)
      if (llvm::none_of(observerBindings, hasEffects))
        dropKeptValue(observer, observerBindings);
  }

private:
  /// The displays evaluate the arguments themselves, so `observer`, which
  /// `bindings` bind, need not keep the value for them.
  static void dropKeptValue(sim::SimFuncOp observer,
                            ArrayRef<sim::SimObserverBindOp> bindings) {
    if (!sim::has<sim::metadata::ObserverKeepsValue>(observer))
      return;
    llvm::BitVector erase(observer.getNumArguments());
    for (BlockArgument variable : observer.getArguments()) {
      const unsigned index = variable.getArgNumber();
      if (sim::getCapturedDescriptor(observer, index) || variable.use_empty() ||
          !llvm::all_of(variable.getUses(), [](OpOperand &use) {
            auto store = dyn_cast<sim::SimRefStoreOp>(use.getOwner());
            return store && use.get() == store.getReference();
          }))
        continue;
      for (Operation *store : llvm::make_early_inc_range(variable.getUsers()))
        store->erase();
      erase.set(index);
    }
    eraseArgumentBindings(observer, erase);
    if (failed(observer.eraseArguments(erase)))
      llvm_unreachable("an observer has a body of its own");
    // The captures of a binding are its first operands, without the context.
    const unsigned count = erase.count();
    erase >>= 1;
    for (sim::SimObserverBindOp binding : bindings) {
      llvm::BitVector operands(erase);
      operands.resize(binding->getNumOperands());
      binding->eraseOperands(operands);
      binding.setCaptureCount(binding.getCaptureCount() - count);
    }
  }
};
} // namespace
} // namespace talos
