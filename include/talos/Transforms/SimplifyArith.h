//===- SimplifyArith.h - Poison-free arith simplification -------*- C++ -*-===//

#ifndef TALOS_TRANSFORMS_SIMPLIFYARITH_H
#define TALOS_TRANSFORMS_SIMPLIFYARITH_H

#include "mlir/IR/PatternMatch.h"

namespace talos {

/// Populates patterns for i1 and bitwise `arith` identities that rely on
/// poison-free total arithmetic (IEEE 1800-2023 operators produce no poison).
/// Kept out of `TalosSimulationDialect::getCanonicalizationPatterns` so loading
/// the simulation dialect does not alter upstream `--canonicalize` on general
/// `arith` IR.
void populatePoisonFreeArithPatterns(mlir::RewritePatternSet &patterns);

} // namespace talos

#endif // TALOS_TRANSFORMS_SIMPLIFYARITH_H
