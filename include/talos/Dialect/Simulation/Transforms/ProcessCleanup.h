//===- ProcessCleanup.h - Effect-free simulation cleanup --------*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_PROCESSCLEANUP_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_PROCESSCLEANUP_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::sim {

/// Erase processes that only read state and wait for changes (IEEE 1800-2023
/// 4.3: no user-visible effect) together with their result-less spawns, and
/// return how many. The caller guarantees the VPI-off contract and rebuilds
/// the compute graph when the result is nonzero; the design's own attributes
/// are not consulted.
unsigned removeEffectFreeProcesses(SimDesignOp design);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_PROCESSCLEANUP_H
