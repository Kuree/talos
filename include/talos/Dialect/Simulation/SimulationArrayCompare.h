//===- SimulationArrayCompare.h - Array comparison layout -------*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONARRAYCOMPARE_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONARRAYCOMPARE_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>

namespace talos::sim {

/// Copy the containers in a value for assignment. A leaf equal to its
/// counterpart in current retains its handle but outdates element references
/// (7.10.3, 9.4.2). An owned value can be moved if comparison is unnecessary.
mlir::Value copyAssignedValue(mlir::OpBuilder &builder, mlir::Location location,
                              mlir::Value value, mlir::Value current,
                              bool owned);

/// Flat storage geometry of a fixed unpacked array (possibly nested) whose
/// leaf elements are plain packed integral values (IEEE 1800-2023 7.4.6,
/// 11.4.5). Elements are stored in declaration order, so two arrays with
/// different index bounds compare identically when their flat geometry agrees.
struct ArrayCompareLayout {
  uint64_t elementCount;
  unsigned elementBits;
  uint64_t strideBits;
  uint64_t totalBits;
  bool fourState;
};

inline std::optional<ArrayCompareLayout>
getArrayCompareLayout(mlir::Type type) {
  if (!mlir::isa<UnpackedArrayType>(type))
    return std::nullopt;
  llvm::SmallVector<std::pair<uint64_t, uint64_t>, 4> dims;
  mlir::Type current = type;
  while (auto array = mlir::dyn_cast<UnpackedArrayType>(current)) {
    uint64_t count = getAggregateNumElements(array);
    auto stride = getArrayElementStorageStride(array);
    if (!count || !stride || !*stride)
      return std::nullopt;
    dims.emplace_back(count, *stride);
    current = array.getElementType();
  }
  mlir::Type scalar = getPackedScalarType(current);
  auto elemBits = scalar ? getPackedWidth(scalar) : std::nullopt;
  auto leafSpan = getProvenanceSpan(current);
  if (!scalar || !elemBits || *elemBits == 0 || !leafSpan ||
      *leafSpan != *elemBits)
    return std::nullopt;
  uint64_t leafStride = dims.back().second;
  if (leafStride < *elemBits)
    return std::nullopt;
  uint64_t totalElements = 1;
  for (auto it = dims.rbegin(); it != dims.rend(); ++it) {
    auto [dimCount, dimStride] = *it;
    if (totalElements > std::numeric_limits<uint64_t>::max() / leafStride ||
        dimStride != totalElements * leafStride)
      return std::nullopt;
    if (dimCount > std::numeric_limits<uint64_t>::max() / totalElements)
      return std::nullopt;
    totalElements *= dimCount;
  }
  if (totalElements > std::numeric_limits<uint64_t>::max() / leafStride)
    return std::nullopt;
  uint64_t totalBits = totalElements * leafStride;
  auto totalSpan = getProvenanceSpan(type);
  if (!totalSpan || *totalSpan != totalBits ||
      totalBits > std::numeric_limits<unsigned>::max())
    return std::nullopt;
  // When padding is present, native lowering masks lanes per 64-bit word
  // period (up to 8 words) or per byte-aligned element. Reject bit-strided
  // padded layouts whose word period exceeds that bound.
  if (*elemBits < leafStride && leafStride % 8 != 0) {
    uint64_t periodWords = leafStride / std::gcd<uint64_t>(leafStride, 64);
    if (periodWords > 8)
      return std::nullopt;
  }
  return ArrayCompareLayout{totalElements, *elemBits, leafStride, totalBits,
                            mlir::isa<LogicType>(scalar)};
}

inline std::optional<ArrayCompareLayout> getArrayCompareLayout(mlir::Type lhs,
                                                               mlir::Type rhs) {
  auto left = getArrayCompareLayout(lhs);
  auto right = getArrayCompareLayout(rhs);
  if (!left || !right || left->elementCount != right->elementCount ||
      left->elementBits != right->elementBits ||
      left->strideBits != right->strideBits ||
      left->totalBits != right->totalBits ||
      left->fourState != right->fourState)
    return std::nullopt;
  return left;
}

} // namespace talos::sim

#endif
