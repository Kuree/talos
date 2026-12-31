//===- BytecodeSerialization.h - Bytecode image serialization -*- C++ -*-===//
//
// Private, target-independent helpers shared by bytecode image emitters.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODESERIALIZATION_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODESERIALIZATION_H

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHash.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/MathExtras.h"

#include <cstdint>
#include <optional>

namespace talos::bytecode {

inline void append16(llvm::SmallVectorImpl<uint8_t> &output, uint16_t value) {
  output.push_back(static_cast<uint8_t>(value));
  output.push_back(static_cast<uint8_t>(value >> 8));
}

inline void append32(llvm::SmallVectorImpl<uint8_t> &output, uint32_t value) {
  for (unsigned byte = 0; byte != 4; ++byte)
    output.push_back(static_cast<uint8_t>(value >> (byte * 8)));
}

inline void append64(llvm::SmallVectorImpl<uint8_t> &output, uint64_t value) {
  for (unsigned byte = 0; byte != 8; ++byte)
    output.push_back(static_cast<uint8_t>(value >> (byte * 8)));
}

inline void write32(llvm::SmallVectorImpl<uint8_t> &output, uint64_t offset,
                    uint32_t value) {
  for (unsigned byte = 0; byte != 4; ++byte)
    output[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

inline void write64(llvm::SmallVectorImpl<uint8_t> &output, uint64_t offset,
                    uint64_t value) {
  for (unsigned byte = 0; byte != 8; ++byte)
    output[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
}

inline void alignTo(llvm::SmallVectorImpl<uint8_t> &output,
                    uint64_t alignment) {
  while (output.size() % alignment != 0)
    output.push_back(0);
}

inline uint64_t checksum(llvm::ArrayRef<uint8_t> data,
                         uint64_t checksumOffset) {
  return talos_stable_image_checksum(data.data(), data.size(), checksumOffset);
}

inline uint64_t stableHash(llvm::StringRef text) {
  return talos_stable_hash(text.data(), text.size());
}

inline bool containsLogic(mlir::Type type) {
  return analysis::containsFourStateLogic(type);
}

inline std::optional<uint32_t> simulationWidth(mlir::Type type) {
  std::optional<unsigned> width = analysis::getSimulationStorageBitWidth(type);
  return width ? std::optional<uint32_t>(*width) : std::nullopt;
}

llvm::SmallVector<uint8_t> serializeDesignDatabase(
    sim::SimDesignOp design, uint32_t profile, bool includeStatements,
    const llvm::DenseMap<uint64_t, uint64_t> &storageOffsets,
    const llvm::DenseMap<uint64_t, uint64_t> &netOffsets,
    const llvm::DenseMap<uint64_t, uint64_t> &driverOffsets,
    const llvm::DenseSet<uint64_t> &exportWrittenStorage = {},
    const llvm::DenseSet<uint64_t> &exportWrittenNets = {});

} // namespace talos::bytecode

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_BYTECODESERIALIZATION_H
