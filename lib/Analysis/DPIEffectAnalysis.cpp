//===- DPIEffectAnalysis.cpp - Design state reachable from DPI calls ------===//

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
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
bool hasAllowedTargets(sim::SimFuncOp function, bool allowReads) {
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
  return llvm::all_of(summary, [allowReads](Attribute attribute) {
    auto effect = dyn_cast<schedule::ComputeEffectAttr>(attribute);
    return effect &&
           (effect.getTarget() == schedule::ComputeTargetKind::Local ||
            effect.getTarget() == schedule::ComputeTargetKind::Formal ||
            (allowReads &&
             effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
             effect.getEffect() == schedule::ComputeEffectKind::Read));
  });
}

bool isTransparentOperation(Operation *operation) {
  // A call is judged by its callee, which the closure walk visits.
  if (isa<sim::SimCallOp>(operation))
    return true;
  if (sim::isSuspensionOp(operation) || mayRunForeignDesignCode(operation) ||
      isa<sim::SimSpawnOp, sim::SimProcessControlOp, sim::SimControlDisableOp,
          sim::SimControlDisableSelectedOp, sim::SimTaskCallOp,
          sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
          sim::SimClassVirtualTaskCallOp>(operation))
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

SmallVector<sim::SimFuncOp, 0> getExports(sim::SimDesignOp design) {
  SmallVector<sim::SimFuncOp, 0> exports;
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
    if (dpi::has<dpi::Export>(function))
      exports.push_back(function);
  return exports;
}

/// Check every export closure. Only the writer check permits design reads.
bool checkExportClosures(sim::SimDesignOp design, bool allowReads = false) {
  SymbolTable symbols(design);
  auto pending = getExports(design);
  llvm::DenseSet<Operation *> visited;
  bool transparent = true;
  while (transparent && !pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!visited.insert(function).second)
      continue;
    if (function.isExternal() || !hasAllowedTargets(function, allowReads)) {
      transparent = false;
      break;
    }
    function.walk([&](Operation *operation) {
      if (!transparent || operation == function.getOperation())
        return;
      // A call continuation tests for termination even when the callee
      // only reads. That test cannot publish a value change (38.36.1).
      if (allowReads && isa<sim::SimTerminationRequestedOp>(operation))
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

bool DPIEffectAnalysis::exportsAreUnreachable(ModuleOp module,
                                              runtime::ExecutionFlags flags) {
  using Flags = runtime::ExecutionFlags;
  // A host can register and invoke an import through the runtime API. Only
  // the generated main owns its context exclusively. Other interfaces, in
  // particular VPI callbacks, have simulator-defined access (35.5.3).
  // Keep the VPI contract even when the driver elided a read link's
  // reflection tables after finding no application.
  if (!native::has<native::ClosedExecutable>(module) ||
      module.lookupSymbol("main") || native::has<native::StartupVpi>(module) ||
      native::has<native::NoVPIApplication>(module) ||
      native::has<native::ReadableEvalState>(module) ||
      runtime::bitEnumContainsAny(flags, Flags::VPIRead | Flags::VPIWrite))
    return false;
  auto designs = module.getOps<sim::SimDesignOp>();
  if (!llvm::hasSingleElement(designs))
    return false;
  auto graph = (*designs.begin()).getComputeGraphAttr();
  if (!graph || graph.getVpi() != schedule::ComputeVPIMode::Off)
    return false;

  // Only a context import call installs the active scope required by
  // export_call. A declaration installs no scope. svSetScope can select
  // any instance, so check every call site (IEEE 1800-2023 35.5.3, 35.8).
  return !anyNested<Operation *>(module, [](Operation *op) {
    return mayRunForeignDesignCode(op, /*contextOnly=*/true);
  });
}

SmallVector<sim::SimFuncOp, 0>
DPIEffectAnalysis::getReachableExports(sim::SimDesignOp design) {
  auto exports = getExports(design);
  if (exports.empty() ||
      !anyNested<sim::SimDPICallOp>(
          design, [](sim::SimDPICallOp call) { return call.getIsContext(); }))
    return {};
  // C can select any instantiated export scope with svGetScopeFromName and
  // svSetScope (IEEE 1800-2023 35.5.3, lines 64220-64226).
  return exports;
}

ArrayAttr
DPIEffectAnalysis::getExportWrites(sim::SimDesignOp design,
                                   ArrayRef<sim::SimFuncOp> reachableExports) {
  // The transparency certificate survives rewrites that discard summaries.
  if (auto recorded = dpi::get<dpi::TransparentExports>(design);
      recorded && recorded.getValue())
    return ArrayAttr::get(design.getContext(), {});
  SmallVector<Attribute> writes;
  for (sim::SimFuncOp function : reachableExports) {
    ArrayAttr summary = function.getEffectSummaryAttr();
    if (!summary)
      return {};
    for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
      using Kind = schedule::ComputeEffectKind;
      using Target = schedule::ComputeTargetKind;
      if (effect.getEffect() != Kind::Write &&
          effect.getEffect() != Kind::Drive && effect.getEffect() != Kind::NBA)
        continue;
      if (effect.getTarget() == Target::Unknown)
        return {};
      // The export's formals live in its DPI argument frame. An import's
      // copy-outs to design storage are already ordinary HDL writes.
      if (effect.getTarget() == Target::Descriptor)
        writes.push_back(effect);
    }
  }
  return ArrayAttr::get(design.getContext(), writes);
}

bool DPIEffectAnalysis::exportsAreReadOnly(sim::SimDesignOp design) {
  if (auto recorded = dpi::get<dpi::TransparentExports>(design);
      recorded && recorded.getValue())
    return true;
  return checkExportClosures(design, /*allowReads=*/true);
}

void DPIEffectAnalysis::record(sim::SimDesignOp design) {
  dpi::set<dpi::TransparentExports>(
      design,
      BoolAttr::get(design.getContext(), checkExportClosures(design)));
}

DPIEffectAnalysis::DPIEffectAnalysis(sim::SimDesignOp design) {
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  bool vpiOff = graph && graph.getVpi() == schedule::ComputeVPIMode::Off;
  if (BoolAttr recorded = dpi::get<dpi::TransparentExports>(design))
    transparentExports = recorded.getValue();
  else
    transparentExports = checkExportClosures(design);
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
