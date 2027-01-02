//===- ManagedClassLayout.h - Materialize class field offsets ---*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_MANAGEDCLASSLAYOUT_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_MANAGEDCLASSLAYOUT_H

#include "mlir/Support/LogicalResult.h"

namespace talos::analysis {
struct ManagedClassLayoutAnalysis;
} // namespace talos::analysis

namespace talos::sim {

/// Materialize computed managed class field offsets onto `SimClassFieldDeclOp`
/// attributes for downstream lowering passes.
mlir::LogicalResult materializeManagedClassFieldOffsets(
    const analysis::ManagedClassLayoutAnalysis &analysis);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_MANAGEDCLASSLAYOUT_H
