//===- WaiterLoadAnalysis.h - How often a waiting process runs --*- C++ -*-===//

#ifndef TALOS_ANALYSIS_WAITERLOADANALYSIS_H
#define TALOS_ANALYSIS_WAITERLOADANALYSIS_H

#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>

namespace talos::sim {
class SimDesignOp;
} // namespace talos::sim

namespace talos::analysis {

/// The runtime publishes object changes and named events even when generated
/// code initiates them.
bool isRuntimeWakeup(schedule::ComputeEffectAttr watch);

/// Whether a wait watches a fixed range of a variable or net, so that generated
/// writers can publish exactly its changes.
bool isExactWatch(schedule::ComputeEffectAttr watch);

/// Steady-state work charged to one period of the slowest clock.
struct WaiterLoad {
  uint64_t wakeups = 0;
  uint64_t assignments = 0;
  uint64_t queueCost = 0;
  uint64_t netPublications = 0;
  uint64_t variablePublications = 0;

  void add(WaiterLoad other, uint64_t count = 1);
};

/// Charge each clock edge for the longest path to the next event control,
/// including intervening delays and nonblocking assignments. Changes that
/// follow one edge usually end one armed wait (IEEE 1800-2023 9.4.2.1).
/// A process can rearm during settling, so this estimates cost only.
class WaiterLoadAnalysis {
public:
  explicit WaiterLoadAnalysis(sim::SimDesignOp design);

  /// Decline feedback, large writer sets, unproved clocks and work that
  /// cannot be bounded between activations.
  std::optional<WaiterLoad> compute(sim::SimFuncOp function) const;

  /// Whether a clock edge can lead to an activation of `function`. False only
  /// if every wait that it can reach again is for a delay or for signals that
  /// no clock changes, directly or through other processes.
  bool mayFollowClock(sim::SimFuncOp function) const;

private:
  using Edge = std::pair<uint64_t, unsigned>;
  // One publication for each watched net and driver on each source edge.
  using NetPublication = std::pair<Edge, std::pair<uint64_t, uint64_t>>;
  using VariablePublication = std::pair<Edge, mlir::Operation *>;
  struct Wait {
    // Absolute clock bit and direction, shared by copies and data signals.
    llvm::SmallVector<Edge, 2> edges;
    llvm::SmallVector<mlir::Operation *, 2> writers;
    llvm::SmallVector<NetPublication, 2> nets;
    llvm::SmallVector<VariablePublication, 2> variables;
  };
  llvm::DenseMap<mlir::Block *, Wait> clockWaits;
  // Blocks that wait for signals that no clock changes.
  llvm::DenseSet<mlir::Block *> quietWaits;
  llvm::DenseMap<uint64_t, uint64_t> cycles;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_WAITERLOADANALYSIS_H
