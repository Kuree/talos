//===- VerifyPostponedChanges.h - Guard Postponed region writes -*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_VERIFYPOSTPONEDCHANGES_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_VERIFYPOSTPONEDCHANGES_H

#include "mlir/Support/LogicalResult.h"

namespace talos::sim {
class SimDesignOp;

/// Diagnose unconditional writes to named storage and guard possible changes
/// at the point of effect in the Postponed region (IEEE 1800-2023 4.4.2.9).
/// Does nothing where talos-sim-private-argument-copies did it before:
/// optimizations can remove a write or hide that it is private.
mlir::LogicalResult verifyPostponedChanges(SimDesignOp design);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_VERIFYPOSTPONEDCHANGES_H
