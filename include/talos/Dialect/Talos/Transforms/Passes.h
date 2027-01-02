//===- Passes.h - Talos dialect passes ----------------------------*- C++ -*-===//

#ifndef TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_H
#define TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_H

#include "mlir/Pass/Pass.h"
#include "mlir/Support/LogicalResult.h"

namespace mlir {
class ModuleOp;
} // namespace mlir

namespace talos {

#define GEN_PASS_DECL
#include "talos/Dialect/Talos/Transforms/Passes.h.inc"

#define GEN_PASS_REGISTRATION
#include "talos/Dialect/Talos/Transforms/Passes.h.inc"

/// Verifies that no `!talos.error` type or invalid semantic sentinel survives
/// in `module` without mutating the IR.
mlir::LogicalResult verifyFinalizedTalosAST(mlir::ModuleOp module);

} // namespace talos

#endif // TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_H
