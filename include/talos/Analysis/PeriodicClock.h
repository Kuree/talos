//===- PeriodicClock.h - Free-running clock sources -----------------------===//

#ifndef TALOS_ANALYSIS_PERIODICCLOCK_H
#define TALOS_ANALYSIS_PERIODICCLOCK_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include <optional>

namespace talos::analysis {

/// A free-running source in the one form the generated loop executes: after a
/// fixed prefix, it waits for as long as the current level lasts, inverts the
/// bit, and repeats.
struct PeriodicClock {
  sim::SimSuspendDelayOp delay;
  sim::SimRefStoreOp store;
  /// The first store of the bit in the first activation, if one precedes all
  /// delays. The bit can then change at time zero, also more than once; in each
  /// later time slot it changes at most once.
  sim::SimRefStoreOp startupStore;
  /// How long the bit stays at one and at zero.
  uint64_t highTime = 0;
  uint64_t lowTime = 0;
  llvm::SmallVector<uint64_t> coveragePoints;
};

/// Matches that form before or after the scheduler assigns delay sites.
std::optional<PeriodicClock> matchPeriodicClock(sim::SimFuncOp function);

/// The same, for a source that the scheduler has given its delay site.
inline std::optional<PeriodicClock> matchClockToggle(sim::SimFuncOp function) {
  auto clock = matchPeriodicClock(function);
  if (clock && clock->delay.getTimingAttr())
    return clock;
  return std::nullopt;
}

/// The smallest value of a delay that is a constant or chosen among constants,
/// either all zero or all positive.
std::optional<uint64_t> getConstantDelayBound(mlir::Value delay);

/// One operation that a process executed, and for a branch the successor it
/// took. Both successors can be the same block, with different arguments.
struct ExecutedOperation {
  mlir::Operation *op;
  unsigned successor = 0;

  bool operator==(const ExecutedOperation &other) const {
    return op == other.op && successor == other.successor;
  }
};

/// The one bit that a process, from some assignment on, does nothing but
/// alternate with fixed times, whatever its statements look like.
struct ClockWave {
  mlir::Value reference;
  /// The operations the process executes, in order, from its start up to and
  /// including `entry`, the first assignment of that regime. This does not
  /// depend on the value of the bit when the process starts.
  llvm::SmallVector<ExecutedOperation> prefix;
  sim::SimRefStoreOp entry;
  /// The other variables that the prefix assigns. The derivation assumes that
  /// none of them shares a bit with `reference`.
  llvm::SmallVector<mlir::Value> otherTargets;
  /// The wave depends on the order of the writers at time zero, so it holds
  /// only if no other process writes the bit there either.
  bool dependsOnStartup = false;
  uint64_t highTime = 0;
  uint64_t lowTime = 0;
};

/// Executes the process abstractly until its state repeats. It qualifies if
/// every branch and delay on the way folds to a constant, so nothing outside
/// decides what it does, if the regime has no other effect, and if the bit
/// changes at most once in a time slot. The caller proves that nothing else
/// writes the bit.
std::optional<ClockWave> deriveClockWave(sim::SimFuncOp function);

} // namespace talos::analysis

#endif
