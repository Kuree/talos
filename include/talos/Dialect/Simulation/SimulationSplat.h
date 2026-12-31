//===- SimulationSplat.h - Storage of repeated array patterns ---------===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONSPLAT_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONSPLAT_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::sim {

/// A splat repeats whole groups, including each element's padding. In a
/// multidimensional array the element itself can be an unpacked array.
struct SplatLayout {
  uint64_t count;
  uint64_t strideBits;
};

inline std::optional<SplatLayout> getSplatLayout(SimAggregateSplatOp op) {
  auto type = op.getResult().getType();
  auto input = op.getInput().getType();
  uint64_t count = getAggregateNumElements(type);
  auto stride = getArrayElementStorageStride(type);
  if (!stride || !count)
    return std::nullopt;
  uint64_t period = input == getAggregateElementType(type, 0)
                        ? 1
                        : getAggregateNumElements(input);
  if (!period || count % period)
    return std::nullopt;
  return SplatLayout{count / period, *stride * period};
}

} // namespace talos::sim

#endif
