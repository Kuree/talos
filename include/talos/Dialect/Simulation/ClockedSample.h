//===- ClockedSample.h - Types of clocked histories -------------*- C++ -*-===//
#ifndef TALOS_DIALECT_SIMULATION_CLOCKEDSAMPLE_H
#define TALOS_DIALECT_SIMULATION_CLOCKEDSAMPLE_H

#include "talos/Dialect/Simulation/SimulationTypes.h"

namespace talos::sim {

/// These samples need ordinary managed storage so the garbage collector
/// can reach the value at every age.
inline bool isManagedHistoryType(mlir::Type type) {
  return mlir::isa_and_nonnull<StringType, QueueType, DynamicArrayType,
                               AssocArrayType>(type);
}

/// Fixed aggregates have a separate history for each scalar leaf.
inline bool countClockedSampleLeaves(mlir::Type type, unsigned &remaining,
                                     bool *managed = nullptr) {
  // A static source can supply the initial value of a managed leaf.
  bool handle = managed && isManagedHistoryType(type);
  if (handle)
    *managed = true;
  if (handle || getPackedWidth(type) || mlir::isa<mlir::FloatType>(type)) {
    if (remaining == 0)
      return false;
    --remaining;
    return true;
  }
  if (!mlir::isa<UnpackedArrayType, UnpackedStructType>(type))
    return false;
  uint64_t count = getAggregateNumElements(type);
  if (!count || count > remaining)
    return false;
  for (uint64_t ordinal = 0; ordinal != count; ++ordinal)
    if (!countClockedSampleLeaves(getAggregateElementType(type, ordinal),
                                  remaining, managed))
      return false;
  return true;
}

} // namespace talos::sim
#endif
