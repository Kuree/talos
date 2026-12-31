//===- ObserverWriteAnalysis.cpp - What wait expressions write ------------===//

#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos::analysis {
namespace {

/// Whether `reference` selects from storage that this activation allocated.
/// Another expression sees that storage only through a reference argument,
/// whose own writes name nothing.
bool isOwnStorage(Value reference) {
  while (Operation *definition = reference.getDefiningOp()) {
    if (isa<sim::SimRefAllocOp>(definition))
      return true;
    if (!isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
             sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(definition))
      return false;
    reference = definition->getOperand(0);
  }
  return false;
}

/// The subroutine that `operation` calls, by name.
StringRef getStaticCallee(Operation *operation) {
  if (auto call = dyn_cast<sim::SimCallOp>(operation))
    return call.getCallee();
  if (auto call = dyn_cast<sim::SimClassDirectCallOp>(operation))
    return call.getCallee();
  return {};
}

} // namespace

ObserverWriteAnalysis::ObserverWriteAnalysis(
    sim::SimDesignOp design, const HandleDataflowAnalysis &handles) {
  if (design.getBody().empty())
    return;
  llvm::SetVector<StringRef> names;
  design.walk([&](Operation *op) {
    if (auto binding = dyn_cast<sim::SimObserverBindOp>(op))
      names.insert(binding.getEvaluator());
    else if (auto delay = dyn_cast<sim::SimNetAttachDelayEvaluatorOp>(op))
      names.insert(delay.getEvaluator());
  });
  if (names.empty())
    return;
  SymbolTable symbols(design);
  // The evaluators that may write and all that they call.
  llvm::SetVector<Operation *> functions;
  for (StringRef name : names) {
    auto evaluator = symbols.lookup<sim::SimFuncOp>(name);
    if (!evaluator || evaluator.isExternal())
      unknown = true;
    else if (!sim::has<sim::metadata::ObserverReadsOnly>(evaluator))
      functions.insert(evaluator);
  }
  for (size_t index = 0; !unknown && index != functions.size(); ++index) {
    auto function = cast<sim::SimFuncOp>(functions[index]);
    HandleDataflowResult result = handles.analyze(function);
    // The design state that a reference names.
    auto write = [&](Value reference) {
      if (reference && isOwnStorage(reference))
        return;
      auto fact = reference ? result.facts.find(reference) : result.facts.end();
      if (fact == result.facts.end() || !fact->second.descriptor ||
          (fact->second.resource != schedule::ComputeResourceKind::Storage &&
           fact->second.resource != schedule::ComputeResourceKind::Net))
        unknown = true;
      else
        roots.insert({static_cast<unsigned>(fact->second.resource),
                      *fact->second.descriptor});
    };
    function.getBody().walk([&](Operation *operation) {
      if (isMemoryEffectFree(operation) ||
          operation->hasTrait<OpTrait::HasRecursiveMemoryEffects>() ||
          operation->hasTrait<OpTrait::IsTerminator>())
        return;
      if (StringRef callee = getStaticCallee(operation); !callee.empty()) {
        auto called = symbols.lookup<sim::SimFuncOp>(callee);
        if (!called || called.isExternal())
          unknown = true;
        else
          functions.insert(called);
        return;
      }
      auto interface = dyn_cast<MemoryEffectOpInterface>(operation);
      // Dynamic dispatch and foreign code may run anything.
      if (!interface || isa<sim::SimClassVirtualCallOp, sim::SimDPICallOp>(
                            operation)) {
        unknown = true;
        return;
      }
      SmallVector<MemoryEffects::EffectInstance> effects;
      interface.getEffects(effects);
      for (const MemoryEffects::EffectInstance &effect : effects) {
        if (!isa<MemoryEffects::Write>(effect.getEffect()))
          continue;
        SideEffects::Resource *resource = effect.getResource();
        if (resource == sim::StorageResource::get() ||
            resource == sim::NetResource::get())
          write(effect.getValue());
        else if (resource == sim::ExternalResource::get() ||
                 resource == SideEffects::DefaultResource::get())
          unknown = true;
      }
    });
  }
}

} // namespace talos::analysis
