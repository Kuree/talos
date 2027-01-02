//===- PromoteLocalViews.h - Local aggregate view promotion ----*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_PROMOTELOCALVIEWS_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_PROMOTELOCALVIEWS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace mlir {
class DominanceInfo;
}

namespace talos {

/// Rewrite slice/subelement views of promotable local `simulation.ref.alloc`
/// slots in `function` into whole-value read-modify-write sequences so
/// subsequent `mem2reg` can promote the allocation to SSA. Returns true if any
/// rewrite occurred.
bool promoteLocalViews(sim::SimFuncOp function,
                       mlir::DominanceInfo *dominance = nullptr);

} // namespace talos

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_PROMOTELOCALVIEWS_H
