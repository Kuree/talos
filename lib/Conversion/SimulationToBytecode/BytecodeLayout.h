//===- BytecodeLayout.h - Bytecode register and state layout -*- C++ -*-===//
//
// Private layout model shared by bytecode planning and serialization.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODELAYOUT_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODELAYOUT_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/DataLayout.h"

#include <array>
#include <cstdint>
#include <optional>

namespace talos::bytecode {

enum RegisterKind : uint8_t {
  Invalid = TALOS_RT_DBREG_INVALID,
  Bits = TALOS_RT_DBREG_BITS,
  Logic = TALOS_RT_DBREG_LOGIC,
  Handle = TALOS_RT_DBREG_HANDLE,
  Status = TALOS_RT_DBREG_STATUS,
  Resource = TALOS_RT_DBREG_RESOURCE,
  Bytes = TALOS_RT_DBREG_BYTES,
  Managed = TALOS_RT_DBREG_MANAGED,
  ManagedRef = TALOS_RT_DBREG_MANAGED_REF,
  ArgumentRef = TALOS_RT_DBREG_ARGUMENT_REF,
  String = TALOS_RT_DBREG_STRING,
  Real32 = TALOS_RT_DBREG_REAL32,
  Real64 = TALOS_RT_DBREG_REAL64,
};

struct Layout {
  uint8_t kind = Invalid;
  uint8_t flags = 0;
  uint32_t width = 0;
  uint64_t offset = 0;
  uint64_t size = 0;
  uint64_t auxiliary = 0;
};

inline bool isManagedAggregateWord(uint8_t kind) {
  return kind == Managed || kind == String;
}

/// Whether an aggregate element register fills a one-word handle lane of the
/// aggregate: a class or string handle, or an event, whose lane holds its
/// stable identity.
inline bool isAggregateHandleWord(const Layout &layout) {
  return isManagedAggregateWord(layout.kind) ||
         (layout.kind == Handle && layout.flags == TALOS_RT_DBREG_EVENT);
}

struct ManagedValueStorage {
  uint64_t planeSize;
  uint32_t alignment;
  bool fourState;
};

struct StateLayout {
  struct Net {
    uint64_t id;
    uint64_t offset;
    uint32_t width;
    bool fourState;
    sim::NetResolutionKind resolution;
    std::optional<sim::Strength> chargeStrength;
    std::optional<uint32_t> chargeCapacity;
    llvm::SmallVector<std::optional<std::array<uint64_t, 3>>> propagationDelays;
    bool userDefined = false;
  };
  struct Driver {
    uint64_t id;
    uint64_t offset;
    uint64_t netOffset;
    uint32_t width;
    uint32_t drivenLow;
    uint32_t drivenWidth;
    sim::NetResolutionKind resolution;
    sim::Strength strength0;
    sim::Strength strength1;
    bool initialX;
    std::optional<unsigned> strengthBank;
    // `simulation.contribution_mirrors_net`: the runtime reads the driven net
    // bits in place of the slot, which native drives do not store.
    bool mirrorsNet = false;
  };
  struct Connection {
    uint64_t lhsOffset;
    uint64_t rhsOffset;
    uint64_t width;
    sim::NetResolutionKind lhsResolution;
    sim::NetResolutionKind rhsResolution;
    bool rhsReversed;
    bool hasDominance;
    bool rhsDominates;
    uint32_t passSwitchId;
    bool passResistive;
    bool passControlled;
    bool passDirected;
    bool passRhsToLhs;
    bool passDelayed;
  };
  // What a release through VPI does to a part of a variable (IEEE 1800-2023
  // 10.6.2, 38.34): it advances the epoch, and if that evaluates the part again
  // without a delay, the part keeps the forced value until then. For a
  // procedural assign, it does so only while the 64-bit state at `owner` holds
  // `activeId`.
  struct ReleaseEpoch {
    uint64_t offset;
    uint64_t width;
    uint64_t epochOffset;
    bool reevaluated;
    std::optional<uint64_t> owner = std::nullopt;
    uint64_t activeId = 0;
  };
  llvm::DenseMap<uint64_t, uint64_t> storage;
  llvm::DenseMap<uint64_t, uint64_t> nets;
  llvm::DenseMap<uint64_t, uint64_t> drivers;
  llvm::DenseMap<uint64_t, uint64_t> storageOffsets;
  llvm::DenseMap<uint64_t, uint64_t> netOffsets;
  llvm::DenseMap<uint64_t, uint64_t> driverOffsets;
  llvm::SmallVector<ReleaseEpoch> releaseEpochs;
  llvm::SmallVector<Net> netLayouts;
  llvm::SmallVector<Driver> driverLayouts;
  llvm::SmallVector<Connection> connections;
  uint64_t bits = 0;
};

mlir::FailureOr<Layout> getLayout(mlir::Type type);
mlir::FailureOr<ManagedValueStorage>
getManagedValueStorage(mlir::Type type, const llvm::DataLayout &dataLayout);
mlir::FailureOr<StateLayout> buildStateLayout(sim::SimDesignOp design);

} // namespace talos::bytecode

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODELAYOUT_H
