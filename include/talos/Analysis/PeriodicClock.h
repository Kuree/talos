//===- PeriodicClock.h - Free-running clock sources -----------------------===//

#ifndef TALOS_ANALYSIS_PERIODICCLOCK_H
#define TALOS_ANALYSIS_PERIODICCLOCK_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include <optional>

namespace talos::analysis {

/// A free-running source. Each cycle either inverts a bit after a fixed
/// delay or writes opposite constants on successive equal delays. Only
/// the latter needs normalization before using the native toggle loop.
struct PeriodicClock {
  sim::SimSuspendDelayOp delay;
  sim::SimRefStoreOp store;
  /// The store in the first activation, if one precedes all delays.
  sim::SimRefStoreOp startupStore;
  bool alternating = false;
  llvm::SmallVector<uint64_t> coveragePoints;
};

/// Match the recurrence before or after the scheduler assigns delay sites.
std::optional<PeriodicClock> matchPeriodicClock(sim::SimFuncOp function);

/// The form the generated loop can execute directly.
inline std::optional<PeriodicClock> matchClockToggle(sim::SimFuncOp function) {
  auto clock = matchPeriodicClock(function);
  if (clock && !clock->alternating && clock->delay.getTimingAttr())
    return clock;
  return std::nullopt;
}

} // namespace talos::analysis

#endif
