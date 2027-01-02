//===- ClassBitstreamPlan.h - Canonical object cast metadata ----*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_CLASSBITSTREAMPLAN_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_CLASSBITSTREAMPLAN_H

#include "mlir/Support/LogicalResult.h"

namespace llvm {
class DataLayout;
} // namespace llvm

namespace talos::sim {
class SimDesignOp;

/// Assign dense cast-site IDs, validate every referenced closed-world class
/// closure, and serialize the pointer-free trusted runtime blob. Re-running
/// this after bytecode encoding incorporates exact function/site bindings
/// retained on the cast operations.
mlir::LogicalResult
materializeClassBitstreamPlan(SimDesignOp design,
                              const llvm::DataLayout &dataLayout);

/// Patch exact bytecode `(function, intrinsic-site)` bindings into an already
/// materialized blob without rebuilding target-dependent class schemas.
mlir::LogicalResult bindClassBitstreamBytecodeSites(SimDesignOp design);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_CLASSBITSTREAMPLAN_H
