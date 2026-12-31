//===- SimulationEnums.h - Simulation enum declarations -------*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONENUMS_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONENUMS_H

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/DenseMapInfo.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <optional>
#include <string>

#include "talos/Dialect/Simulation/SimulationEnums.h.inc"

namespace talos::sim {
/// In suspend.any the edge word of a change wait can request a two-state
/// comparison of the whole range (6.11.2, 7.3.1). It is not a directed edge.
inline constexpr int32_t changeToBits = 4;
inline constexpr bool isChangeWait(int32_t edge) {
  return edge == static_cast<int32_t>(EdgeKind::Change) || edge == changeToBits;
}
} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONENUMS_H
