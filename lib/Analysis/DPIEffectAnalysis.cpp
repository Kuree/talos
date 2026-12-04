//===- DPIEffectAnalysis.cpp - Design state reachable from DPI calls ------===//

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseSet.h"

using namespace mlir;

namespace talos::analysis {

bool mayRunForeignDesignCode(Operation *operation, bool contextOnly) {
  if (auto call = dyn_cast<sim::SimDPICallOp>(operation))
    return !contextOnly || call.getIsContext();
  return isa<sim::SimVPIUserSystemTaskOp>(operation);
}

namespace {

/// Effects a transparent export closure may have: values, its own locals and
/// arguments, output, and state private to the foreign side.
bool isTransparentResource(SideEffects::Resource *resource) {
  return isa<sim::IOResource, sim::ExternalResource, sim::InventoryResource,
             sim::StorageResource, sim::NetResource,
             SideEffects::AutomaticAllocationScopeResource>(resource);
}

/// The compute graph's summary of `function`, including its callees, names
/// every design root it touches; a formal target is one of its own
/// arguments, which a DPI export receives and returns by value.
bool touchesOnlyLocals(sim::SimFuncOp function) {
  ArrayAttr summary = function.getEffectSummaryAttr();
  if (!summary) {
    // Before compute-graph construction, a pure computation on plain value
    // operands/results needs no storage inventory. In particular, constant
    // parameter-query exports cannot let a context import reach design state
    // (1800-2023 35.5.1.3/35.5.3). Handles, loads, effects and unknown ops keep
    // the conservative fallback until complete summaries exist.
    bool pure = true;
    function.walk([&](Operation *op) {
      if (op == function)
        return;
      pure &= op->getNumRegions() == 0 && isMemoryEffectFree(op) &&
              llvm::all_of(op->getOperandTypes(), isPlainValueType) &&
              llvm::all_of(op->getResultTypes(), isPlainValueType);
    });
    return pure;
  }
  return llvm::all_of(summary, [](Attribute attribute) {
    auto effect = dyn_cast<schedule::ComputeEffectAttr>(attribute);
    return effect &&
           (effect.getTarget() == schedule::ComputeTargetKind::Local ||
            effect.getTarget() == schedule::ComputeTargetKind::Formal);
  });
}

bool isTransparentOperation(Operation *operation) {
  // A call is judged by its callee, which the closure walk visits.
  if (isa<sim::SimCallOp>(operation))
    return true;
  if (sim::isSuspensionOp(operation) || mayRunForeignDesignCode(operation) ||
      isa<sim::SimSpawnOp, sim::SimProcessControlOp, sim::SimControlDisableOp,
          sim::SimTaskCallOp, sim::SimClassDirectCallOp,
          sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
          operation))
    return false;
  auto interface = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!interface)
    return operation->getNumRegions() == 0 ||
           operation->hasTrait<OpTrait::IsTerminator>();
  SmallVector<MemoryEffects::EffectInstance> effects;
  interface.getEffects(effects);
  return llvm::all_of(effects, [](const MemoryEffects::EffectInstance &e) {
    return isTransparentResource(e.getResource());
  });
}

/// Whether every export closure of `design` is transparent, judged from the
/// compute graph's effect summaries.
bool exportClosuresAreTransparent(sim::SimDesignOp design) {
  SymbolTable symbols(design);
  SmallVector<sim::SimFuncOp> pending;
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
    if (dpi::has<dpi::Export>(function))
      pending.push_back(function);
  llvm::DenseSet<Operation *> visited;
  bool transparent = true;
  while (transparent && !pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!visited.insert(function).second)
      continue;
    if (function.isExternal() || !touchesOnlyLocals(function)) {
      transparent = false;
      break;
    }
    function.walk([&](Operation *operation) {
      if (!transparent || operation == function.getOperation())
        return;
      if (!isTransparentOperation(operation)) {
        transparent = false;
        return;
      }
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
        if (callee)
          pending.push_back(callee);
        else
          transparent = false;
      }
    });
  }
  return transparent;
}

} // namespace

void DPIEffectAnalysis::record(sim::SimDesignOp design) {
  dpi::set<dpi::TransparentExports>(
      design,
      BoolAttr::get(design.getContext(), exportClosuresAreTransparent(design)));
}

DPIEffectAnalysis::DPIEffectAnalysis(sim::SimDesignOp design) {
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  bool vpiOff = graph && graph.getVpi() == schedule::ComputeVPIMode::Off;
  if (BoolAttr recorded = dpi::get<dpi::TransparentExports>(design))
    transparentExports = recorded.getValue();
  else
    transparentExports = exportClosuresAreTransparent(design);
  transparentContext = vpiOff && transparentExports;
  opaqueCalls = anyNested<Operation *>(
      design, [&](Operation *op) { return mayAccessDesign(op); });
}

bool DPIEffectAnalysis::mayAccessDesign(Operation *operation) const {
  return !transparentContext &&
         mayRunForeignDesignCode(operation, /*contextOnly=*/true);
}

bool DPIEffectAnalysis::mayReachDesignThroughExports(
    sim::SimDPICallOp call) const {
  return call.getIsContext() && !transparentExports;
}

} // namespace talos::analysis
