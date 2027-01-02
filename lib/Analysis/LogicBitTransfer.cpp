//===- LogicBitTransfer.cpp - Shared four-state bit-lane transfers --------===//

#include "talos/Analysis/LogicBitTransfer.h"
#include "talos/Analysis/UnknownBitGeometry.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Matchers.h"
#include "llvm/ADT/STLExtras.h"

#include <algorithm>

using namespace mlir;

namespace talos::analysis::bits {

std::optional<unsigned> getConstantShiftAmount(Value amount, unsigned width) {
  APInt by;
  if (auto constant = amount.getDefiningOp<sim::SimLogicConstantOp>()) {
    if (!constant.getUnknown().isZero())
      return std::nullopt;
    by = constant.getValue();
  } else if (auto fromBits = amount.getDefiningOp<sim::SimLogicFromBitsOp>()) {
    if (!matchPattern(fromBits.getInput(), m_ConstantInt(&by)))
      return std::nullopt;
  } else if (!matchPattern(amount, m_ConstantInt(&by))) {
    return std::nullopt;
  }
  return by.getActiveBits() > 32 ? width
                                 : static_cast<unsigned>(std::min<uint64_t>(
                                       by.getZExtValue(), width));
}

SmallVector<unsigned, 2>
getSelectAlternativeIndices(SelectLikeOpInterface select) {
  SmallVector<unsigned, 2> indices;
  Operation *op = select.getOperation();
  Value trueValue = select.getTrueValue();
  Value falseValue = select.getFalseValue();
  for (auto [index, value] : llvm::enumerate(op->getOperands()))
    if (value == trueValue || value == falseValue)
      indices.push_back(index);
  return indices;
}

std::optional<APInt> transferExtractBits(const APInt &input, unsigned lowBit,
                                         unsigned resultWidth) {
  if (resultWidth == 0 || resultWidth > input.getBitWidth() ||
      lowBit > input.getBitWidth() - resultWidth)
    return std::nullopt;
  return input.extractBits(resultWidth, lowBit);
}

std::optional<APInt> transferInsertBits(const APInt &base,
                                        const APInt &replacement,
                                        unsigned lowBit) {
  unsigned width = base.getBitWidth();
  unsigned replWidth = replacement.getBitWidth();
  if (replWidth > width || lowBit > width - replWidth)
    return std::nullopt;
  APInt result = base;
  result.insertBits(replacement, lowBit);
  return result;
}

std::optional<APInt> transferConcatBits(ArrayRef<APInt> parts,
                                        unsigned resultWidth) {
  APInt mask(resultWidth, 0);
  unsigned high = resultWidth;
  for (const APInt &part : parts) {
    if (part.getBitWidth() > high)
      return std::nullopt;
    high -= part.getBitWidth();
    mask.insertBits(part, high);
  }
  if (high != 0)
    return std::nullopt;
  return mask;
}

std::optional<APInt> transferReplicateBits(const APInt &input,
                                           unsigned resultWidth) {
  unsigned part = input.getBitWidth();
  if (part == 0 || resultWidth % part != 0)
    return std::nullopt;
  APInt mask(resultWidth, 0);
  for (unsigned at = 0; at != resultWidth; at += part)
    mask.insertBits(input, at);
  return mask;
}

APInt transferResizeMask(const APInt &input, unsigned resultWidth,
                         bool isSigned, bool zeroExtendFill) {
  unsigned from = input.getBitWidth();
  if (resultWidth <= from)
    return input.trunc(resultWidth);
  if (isSigned)
    return input.sext(resultWidth);
  APInt result = input.zext(resultWidth);
  if (zeroExtendFill)
    result.setBitsFrom(from);
  return result;
}

APInt transferShiftMask(const APInt &input, unsigned count, sim::ShiftKind kind,
                        bool vacatedFill) {
  unsigned width = input.getBitWidth();
  unsigned shift = std::min(count, width);
  switch (kind) {
  case sim::ShiftKind::Left: {
    APInt result = input.shl(shift);
    if (vacatedFill)
      result |= APInt::getLowBitsSet(width, shift);
    return result;
  }
  case sim::ShiftKind::Right: {
    APInt result = input.lshr(shift);
    if (vacatedFill)
      result |= APInt::getHighBitsSet(width, shift);
    return result;
  }
  case sim::ShiftKind::RightArith:
    return input.ashr(shift);
  }
  llvm_unreachable("unhandled shift kind");
}

std::optional<APInt> spreadAggregateElement(Type aggregateType,
                                            const APInt &elementBits,
                                            unsigned resultWidth) {
  APInt mask(resultWidth, 0);
  for (unsigned index = 0, count = sim::getAggregateNumElements(aggregateType);
       index != count; ++index) {
    auto place = subelementPlacement(aggregateType, index, resultWidth);
    if (!place || place->second != elementBits.getBitWidth())
      return std::nullopt;
    mask.insertBits(elementBits, place->first);
  }
  return mask;
}

std::optional<APInt> transferAggregateConstruct(Type resultType,
                                                ArrayRef<APInt> elements,
                                                unsigned resultWidth) {
  APInt mask(resultWidth, 0);
  for (unsigned index = 0; index != elements.size(); ++index) {
    auto place = subelementPlacement(resultType, index, resultWidth);
    if (!place || elements[index].getBitWidth() != place->second)
      return std::nullopt;
    mask.insertBits(elements[index], place->first);
  }
  return mask;
}

std::optional<APInt> transferAggregateExtract(Type sourceType,
                                              const APInt &inputBits,
                                              uint64_t index,
                                              unsigned resultWidth) {
  auto place = subelementPlacement(sourceType, index, inputBits.getBitWidth());
  if (!place || place->second != resultWidth)
    return std::nullopt;
  return inputBits.extractBits(resultWidth, place->first);
}

std::optional<APInt> transferAggregateInsert(Type resultType,
                                             const APInt &baseBits,
                                             const APInt &replacementBits,
                                             uint64_t index,
                                             unsigned resultWidth) {
  auto place = subelementPlacement(resultType, index, resultWidth);
  if (baseBits.getBitWidth() != resultWidth || !place ||
      replacementBits.getBitWidth() != place->second)
    return std::nullopt;
  APInt result = baseBits;
  result.insertBits(replacementBits, place->first);
  return result;
}

std::optional<APInt> transferArrayDynExtract(Type sourceType,
                                             const APInt &inputBits,
                                             const APInt &fallback,
                                             unsigned resultWidth) {
  if (fallback.getBitWidth() != resultWidth)
    return std::nullopt;
  APInt mask = fallback;
  for (unsigned index = 0, count = sim::getAggregateNumElements(sourceType);
       index != count; ++index) {
    auto place =
        subelementPlacement(sourceType, index, inputBits.getBitWidth());
    if (!place || place->second != resultWidth)
      return std::nullopt;
    mask |= inputBits.extractBits(resultWidth, place->first);
  }
  return mask;
}

std::optional<APInt> demandExtractBits(const APInt &resultDemand,
                                       unsigned inputWidth, unsigned lowBit) {
  unsigned width = resultDemand.getBitWidth();
  if (width > inputWidth || lowBit > inputWidth - width)
    return std::nullopt;
  APInt input(inputWidth, 0);
  input.insertBits(resultDemand, lowBit);
  return input;
}

std::optional<APInt> demandAggregateExtractBits(Type sourceType,
                                                const APInt &resultDemand,
                                                unsigned inputWidth,
                                                uint64_t index) {
  auto placement = subelementPlacement(sourceType, index, inputWidth);
  if (!placement || placement->second != resultDemand.getBitWidth())
    return std::nullopt;
  APInt input(inputWidth, 0);
  input.insertBits(resultDemand, placement->first);
  return input;
}

APInt demandResizeBits(const APInt &resultDemand, unsigned inputWidth,
                       bool isSigned) {
  APInt input = resultDemand.zextOrTrunc(inputWidth);
  if (isSigned && inputWidth < resultDemand.getBitWidth() &&
      !resultDemand.lshr(inputWidth).isZero())
    input.setSignBit();
  return input;
}

APInt demandRightShiftBits(const APInt &resultDemand, unsigned count,
                           bool isArith) {
  unsigned width = resultDemand.getBitWidth();
  unsigned shift = std::min(count, width);
  APInt input = resultDemand.shl(shift);
  if (isArith && shift > 0 && !resultDemand.lshr(width - shift).isZero())
    input.setSignBit();
  return input;
}

std::optional<SmallVector<APInt>>
demandConcatBits(const APInt &resultDemand, ArrayRef<unsigned> partWidths) {
  unsigned high = resultDemand.getBitWidth();
  SmallVector<APInt> result;
  result.reserve(partWidths.size());
  for (unsigned width : partWidths) {
    if (width == 0 || width > high)
      return std::nullopt;
    high -= width;
    result.push_back(resultDemand.extractBits(width, high));
  }
  if (high != 0)
    return std::nullopt;
  return result;
}

std::optional<std::pair<APInt, APInt>>
demandInsertBits(const APInt &resultDemand, unsigned replacementWidth,
                 unsigned lowBit) {
  unsigned width = resultDemand.getBitWidth();
  if (replacementWidth == 0 || replacementWidth > width ||
      lowBit > width - replacementWidth)
    return std::nullopt;
  APInt base = resultDemand;
  base.clearBits(lowBit, lowBit + replacementWidth);
  return std::pair<APInt, APInt>{
      std::move(base), resultDemand.extractBits(replacementWidth, lowBit)};
}

} // namespace talos::analysis::bits
