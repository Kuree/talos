//===- NativeStateLayoutAnalysis.h - Stable native state layout -*- C++ -*-===//

#ifndef TALOS_ANALYSIS_NATIVESTATELAYOUTANALYSIS_H
#define TALOS_ANALYSIS_NATIVESTATELAYOUTANALYSIS_H

#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Support/LLVM.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"

#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace mlir {
class ModuleOp;
}

namespace talos::analysis {

/// Byte size of a plain packed sampled root that occupies exactly one native
/// container. A zero result keeps the declaration in the ordinary layout.
unsigned getSampledContainerBytes(mlir::Type type);

/// The bits a static root of `width` bits allocates: a register-sized root
/// gets a whole native container, its tail padding included, so exact-byte
/// i24/i40/i48/i56 accesses stay one machine load or store; a wider root
/// gets exactly its bits. The padding belongs to the root.
inline uint64_t getNativeRootContainerBits(uint64_t width) {
  if (width > 64)
    return width;
  uint64_t container = 8;
  while (container < width)
    container *= 2;
  return container;
}

/// The descriptor ID of the driver contribution a `!simulation.driver` value
/// names, through constant and dynamic slices: a `simulation.context.driver`
/// lookup or a process capture with a descriptor ID. Empty for any other
/// source, including a function formal.
std::optional<uint64_t> getNativeStaticDriverID(mlir::Value value);

/// Stable root allocation and connectivity facts for native simulation state.
struct NativeStateLayoutAnalysis {
  struct Bound {
    uint32_t handleID;
    uint64_t offset;
    unsigned width;
    bool fourState;
    mlir::SmallVector<uint64_t, 2> managedRootOffsets;
    mlir::SmallVector<sim::ManagedHandleSlot, 2> managedRootSlots;
    // A native-sized allocation owned by this root. Its logical handle bound
    // remains width; bits above width are padding, never another root's state.
    unsigned containerWidth = 0;
    // Retain the source field boundaries for native packed access units.
    mlir::Type type;
    bool initiallyUndriven = false;
    // A 2-state storage's declared initial value (`initial_value`).
    std::optional<llvm::APInt> initialValue;
  };
  struct Net {
    uint64_t id;
    uint32_t handleID;
    uint64_t offset;
    unsigned width;
    bool fourState;
    sim::NetResolutionKind resolution;
    std::optional<sim::Strength> chargeStrength;
    // The `default_trireg_strength integer, which orders nets of one strength.
    std::optional<uint32_t> chargeCapacity;
    mlir::SmallVector<std::optional<std::array<uint64_t, 3>>> propagationDelays;
  };
  struct Driver {
    uint64_t id;
    uint64_t netId;
    uint32_t handleID;
    uint64_t offset;
    unsigned width;
    unsigned drivenLow;
    unsigned drivenWidth;
    sim::Strength strength0;
    sim::Strength strength1;
    bool initialX;
    std::optional<uint64_t> strengthGroup;
    std::optional<unsigned> strengthBank;
  };

  static mlir::FailureOr<NativeStateLayoutAnalysis>
  compute(mlir::ModuleOp module);

  llvm::DenseMap<uint64_t, uint64_t> storage;
  llvm::DenseMap<uint64_t, uint64_t> nets;
  llvm::DenseMap<uint64_t, uint64_t> drivers;
  llvm::DenseSet<uint64_t> isolatedSingleDriverNets;
  llvm::DenseSet<uint64_t> isolatedPartitionedDriverNets;
  IsolatedWireDriverTopology::SparseRanges isolatedSparseDriverRanges;
  IsolatedWireDriverTopology::SparseRanges connectedExclusiveDriverRanges;
  llvm::DenseMap<uint64_t, uint64_t> storageOffsets;
  /// The static handle IDs of the storages with schedule Field::ExchangeState.
  llvm::DenseSet<uint32_t> exchangeStates;
  llvm::DenseMap<uint64_t, uint64_t> netOffsets;
  llvm::DenseMap<uint64_t, uint64_t> driverOffsets;
  mlir::SmallVector<Bound> bounds;
  /// The bound of a static handle. compute() allocates handle IDs in bound
  /// order from 1, so this is an index; the scan only covers a reordered
  /// table.
  const Bound *findBound(uint64_t handleID) const {
    if (handleID >= 1 && handleID <= bounds.size() &&
        bounds[handleID - 1].handleID == handleID)
      return &bounds[handleID - 1];
    for (const Bound &bound : bounds)
      if (bound.handleID == handleID)
        return &bound;
    return nullptr;
  }
  mlir::SmallVector<Net> netLayouts;
  mlir::SmallVector<Driver> driverLayouts;
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, std::pair<uint64_t, uint64_t>>
      connectivityCanonical;
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, mlir::SmallVector<NetBit>>
      connectivityComponents;
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, sim::NetResolutionKind>
      connectivityResolutions;
  bool hasPassSwitch = false;
  /// A module path or an interconnect delay ends at a net.
  bool hasNetPath = false;
  uint64_t bitCount = 0;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_NATIVESTATELAYOUTANALYSIS_H
