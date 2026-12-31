//===- OutputFormat.h - Formatted output strength-read walk ----*- C++ -*-===//
#ifndef TALOS_DIALECT_SIMULATION_OUTPUTFORMAT_H
#define TALOS_DIALECT_SIMULATION_OUTPUTFORMAT_H

#include "mlir/IR/ValueRange.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <utility>

namespace talos::sim {

/// Net strength reads performed by a `simulation.display` or
/// `simulation.string.output_format` argument list (IEEE 1800-2023 21.2.1.4,
/// 21.3.3).
struct OutputStrengthReads {
  /// Each net item formatted by a static `%v` (or an unknown literal format),
  /// paired with its index in `itemFlags` in increasing order.
  llvm::SmallVector<std::pair<unsigned, mlir::Value>, 4> staticNets;
  /// True when a runtime format string (or malformed flag list) may format a
  /// net item with `%v`.
  bool dynamicStrength = false;

  bool mayReadStrength() const {
    return dynamicStrength || !staticNets.empty();
  }
};

/// Walks `items` together with `itemFlags` once to collect every net item whose
/// strength may be read by `%v`. A bytes literal consumed as the argument of an
/// active conversion is formatted as data, never as a new format string.
OutputStrengthReads
collectOutputStrengthReads(mlir::ValueRange items,
                           llvm::ArrayRef<int32_t> itemFlags);

} // namespace talos::sim

#endif
