//===- LogicBitTransfer.h - Shared bit-lane transfers ----------*- C++ -*-===//
//
// Stateless bit-lane routing helpers shared across four-state bit-mask
// analyses (`LocalUnknownAnalysis`, `SteadyUnknownAnalysis`,
// `LogicBitAnalysis`, and `DemandedBitAnalysis`).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_LOGICBITTRANSFER_H
#define TALOS_ANALYSIS_LOGICBITTRANSFER_H

#include "talos/Dialect/Simulation/SimulationEnums.h"

#include "mlir/IR/Types.h"
#include "mlir/IR/Value.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace talos::analysis::bits {

/// Extract a constant unsigned shift amount clamped to `width` (IEEE
/// 1800-2023 11.4.10), or nullopt if `amount` is non-constant or holds X/Z.
std::optional<unsigned> getConstantShiftAmount(mlir::Value amount,
                                               unsigned width);

/// Operand indices carrying the true or false alternatives of `select`
/// (including any operand that aliases the condition value).
llvm::SmallVector<unsigned, 2>
getSelectAlternativeIndices(mlir::SelectLikeOpInterface select);

/// Forward bit-lane routing helpers.
std::optional<llvm::APInt> transferExtractBits(const llvm::APInt &input,
                                               unsigned lowBit,
                                               unsigned resultWidth);
std::optional<llvm::APInt> transferInsertBits(const llvm::APInt &base,
                                              const llvm::APInt &replacement,
                                              unsigned lowBit);
std::optional<llvm::APInt> transferConcatBits(mlir::ArrayRef<llvm::APInt> parts,
                                              unsigned resultWidth);
std::optional<llvm::APInt> transferReplicateBits(const llvm::APInt &input,
                                                 unsigned resultWidth);

/// Forward resize of a bit-mask from `input.getBitWidth()` to `resultWidth`.
/// Narrowing truncates; signed widening copies the sign bit; unsigned widening
/// fills new high bits with `zeroExtendFill`.
llvm::APInt transferResizeMask(const llvm::APInt &input, unsigned resultWidth,
                               bool isSigned, bool zeroExtendFill);

/// Forward constant-amount shift of a bit-mask. Vacated bit positions for
/// logical shifts are filled with `vacatedFill`; arithmetic right shift copies
/// the sign bit (IEEE 1800-2023 11.4.10).
llvm::APInt transferShiftMask(const llvm::APInt &input, unsigned count,
                              sim::ShiftKind kind, bool vacatedFill);

/// Packed-aggregate bit-lane routing helpers.
std::optional<llvm::APInt>
spreadAggregateElement(mlir::Type aggregateType, const llvm::APInt &elementBits,
                       unsigned resultWidth);
std::optional<llvm::APInt>
transferAggregateConstruct(mlir::Type resultType,
                           mlir::ArrayRef<llvm::APInt> elements,
                           unsigned resultWidth);
std::optional<llvm::APInt>
transferAggregateExtract(mlir::Type sourceType, const llvm::APInt &inputBits,
                         uint64_t index, unsigned resultWidth);
std::optional<llvm::APInt>
transferAggregateInsert(mlir::Type resultType, const llvm::APInt &baseBits,
                        const llvm::APInt &replacementBits, uint64_t index,
                        unsigned resultWidth);
std::optional<llvm::APInt> transferArrayDynExtract(mlir::Type sourceType,
                                                   const llvm::APInt &inputBits,
                                                   const llvm::APInt &fallback,
                                                   unsigned resultWidth);

/// Backward demanded-bit routing helpers.
std::optional<llvm::APInt> demandExtractBits(const llvm::APInt &resultDemand,
                                             unsigned inputWidth,
                                             unsigned lowBit);
std::optional<llvm::APInt>
demandAggregateExtractBits(mlir::Type sourceType,
                           const llvm::APInt &resultDemand, unsigned inputWidth,
                           uint64_t index);
llvm::APInt demandResizeBits(const llvm::APInt &resultDemand,
                             unsigned inputWidth, bool isSigned);
llvm::APInt demandRightShiftBits(const llvm::APInt &resultDemand,
                                 unsigned count, bool isArith);
std::optional<llvm::SmallVector<llvm::APInt>>
demandConcatBits(const llvm::APInt &resultDemand,
                 mlir::ArrayRef<unsigned> partWidths);
std::optional<std::pair<llvm::APInt, llvm::APInt>>
demandInsertBits(const llvm::APInt &resultDemand, unsigned replacementWidth,
                 unsigned lowBit);

} // namespace talos::analysis::bits

#endif // TALOS_ANALYSIS_LOGICBITTRANSFER_H
