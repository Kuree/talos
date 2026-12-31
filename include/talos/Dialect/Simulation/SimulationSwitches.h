//===- SimulationSwitches.h - Switch terminal directions ---------*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONSWITCHES_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONSWITCHES_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::sim {

/// A MOS/CMOS run conducts from right to left only (IEEE 1800-2023
/// 28.7, 28.9). A pass switch without this flag conducts both ways (28.8).
inline bool isDirectedSwitch(SimPassSwitchDeclOp pass) {
  auto directed = pass->getAttrOfType<mlir::BoolAttr>("directed");
  return directed && directed.getValue();
}

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONSWITCHES_H
