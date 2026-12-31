//===- MarkCleanStaticNBA.cpp - Mark certified native NBA commits -------===//

#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationNBALowering.h"
#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/LoopLikeInterface.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Twine.h"

#include <limits>
#include <optional>

using namespace mlir;

#include "../../../Conversion/SimulationToSchedule/NativeNBAUtils.h"
namespace talos::detail {
LogicalResult markCleanStaticNBAsInGuardedBodies(
    ModuleOp module, bool enabled,
    const DenseMap<uint64_t, uint32_t> &staticNBASiteRoots,
    ArrayRef<talos_rt_static_nba_root> staticNBARoots,
    const NativeStateLayout &stateLayout) {
  SmallVector<sim::SimFuncOp> functions;
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (::talos::schedule::has<
            schedule::metadata::nativeGuardedSpecializationBody>(function))
      functions.push_back(function);
  });

  // The analysis indexes every net and driver of the design. This pass changes
  // only attributes of functions, so one index serves all functions.
  std::optional<analysis::HandleDataflowAnalysis> handleAnalysis;
  sim::SimDesignOp indexedDesign;
  for (sim::SimFuncOp function : functions) {
    ::talos::schedule::remove<
        schedule::metadata::nativeGuardedSpecializationBody>(function);
    if (!enabled)
      continue;

    Operation *suspension = nullptr;
    bool multipleSuspensions = false;
    function.walk([&](Operation *operation) {
      if (!sim::isSuspensionOp(operation))
        return;
      multipleSuspensions |= suspension != nullptr;
      suspension = operation;
    });
    if (multipleSuspensions || !suspension ||
        suspension->getNumSuccessors() != 1)
      return function.emitOpError(
                 "has invalid guarded-specialization activation structure"),
             failure();

    Block *activationEntry = suspension->getSuccessor(0);
    if (activationEntry == &function.getBody().front() ||
        activationEntry->getParent() != &function.getBody())
      return function.emitOpError(
                 "has invalid guarded-specialization continuation"),
             failure();

    // Runtime dispatch selects native or bytecode execution at this activation
    // boundary. The native body is the clean form; dirty actors never enter it.
    SmallVector<Block *> activationBlocks;
    SmallVector<Block *> pending{activationEntry};
    llvm::SmallPtrSet<Block *, 16> visited;
    Block *suspensionBlock = suspension->getBlock();
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (block == suspensionBlock || !visited.insert(block).second)
        continue;
      if (block->getParent() != &function.getBody())
        return function.emitOpError(
                   "guarded-specialization body leaves its process region"),
               failure();
      if (llvm::any_of(*block, [](Operation &operation) {
            return sim::isSuspensionOp(&operation);
          }))
        return function.emitOpError(
                   "guarded-specialization body contains a suspension"),
               failure();
      activationBlocks.push_back(block);
      for (Block *successor : block->getSuccessors())
        if (successor != suspensionBlock)
          pending.push_back(successor);
    }
    if (activationBlocks.empty())
      return function.emitOpError("has an empty guarded-specialization body"),
             failure();

    SmallVector<sim::SimNBAEnqueueOp> nbas;
    for (Block *block : activationBlocks)
      block->walk([&](sim::SimNBAEnqueueOp nba) { nbas.push_back(nba); });
    if (nbas.empty())
      continue;

    // A generic enqueue claims its root's slow path for the rest of the slot.
    // Elide per-site guards only when every reachable enqueue is statically
    // staged and cannot invalidate that invariant mid-activation.
    auto design = function->getParentOfType<sim::SimDesignOp>();
    if (!handleAnalysis || design != indexedDesign) {
      handleAnalysis.emplace(design);
      indexedDesign = design;
    }
    auto handleFacts = handleAnalysis->analyze(function);
    if (llvm::all_of(nbas, [&](sim::SimNBAEnqueueOp nba) {
          return isNonInvalidatingStaticNBA(nba, staticNBASiteRoots,
                                            staticNBARoots, stateLayout,
                                            handleFacts);
        }))
      for (sim::SimNBAEnqueueOp nba : nbas)
        ::talos::schedule::set<assumeCleanSpecializationAttr>(
            nba, UnitAttr::get(function.getContext()));
  }
  return success();
}

} // namespace talos::detail
