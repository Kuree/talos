//===- ExpandManagedSelects.cpp - Branch on selected managed handles -----===//

#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMEXPANDMANAGEDSELECTSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

class TalosSimExpandManagedSelectsPass final
    : public impl::TalosSimExpandManagedSelectsPassBase<
          TalosSimExpandManagedSelectsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    bool changed = false;
    sim::forEachDesignOp(design, [&](sim::SimFuncOp function) {
      // Zero-time functions and observers have no fragments.
      if (function.getEntryKind() != sim::EntryKind::Function &&
          function.getEntryKind() != sim::EntryKind::Observer)
        changed |= sim::expandManagedSelects(function);
    });
    if (changed)
      design.removeComputeGraphAttr();
    else
      markAllAnalysesPreserved();
  }
};

} // namespace
} // namespace talos
