//===- SimulationAggregateLowering.cpp - Aggregate rewrite patterns --===//

#include "NativeStateAccess.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Simulation/SimulationArrayCompare.h"
#include "talos/Dialect/Simulation/SimulationSplat.h"

#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/MathExtras.h"

#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>

using namespace mlir;

namespace talos::detail {

namespace {

std::optional<uint64_t> unionPayloadSpan(Type type) {
  if (auto packed = dyn_cast<sim::PackedUnionType>(type)) {
    std::optional<unsigned> width = sim::getPackedWidth(type);
    if (!width || packed.getTagBits() > *width)
      return std::nullopt;
    return static_cast<uint64_t>(*width - packed.getTagBits());
  }
  if (isa<sim::UnpackedUnionType>(type))
    return sim::getProvenanceSpan(type);
  return std::nullopt;
}

} // namespace

// A real is a legal element of every unpacked aggregate: IEEE 1800-2017 7.2
// says "unpacked structures can contain any data type", 7.4.2 says the same of
// unpacked arrays, and 7.3 spells its union example `union { int i; shortreal
// f; }`. Their native representation here is a single integer storage plane,
// so a floating-point element crosses that boundary as its bit pattern. 7.3
// calls a union "a single piece of storage that can be accessed using one of
// the named member data types", which is exactly a reinterpretation of the
// bits -- a numeric conversion would change what the other members read back.
Value toStoragePlane(ConversionPatternRewriter &rewriter, Location location,
                     Value value) {
  auto floatType = dyn_cast<FloatType>(value.getType());
  if (!floatType)
    return value;
  return arith::BitcastOp::create(
      rewriter, location, rewriter.getIntegerType(floatType.getWidth()), value);
}

Value fromStoragePlane(ConversionPatternRewriter &rewriter, Location location,
                       Type elementType, Value plane) {
  auto floatType = dyn_cast<FloatType>(elementType);
  if (!floatType || plane.getType() == elementType)
    return plane;
  return arith::BitcastOp::create(rewriter, location, floatType, plane);
}

namespace {

/// A 2-state member of a 4-state packed aggregate reads its bits converted:
/// an X or Z bit reads as 0 (IEEE 1800-2023 7.2.1, 6.11.2).
static Value knownBits(OpBuilder &builder, Location location, Value value,
                       Value unknown) {
  auto type = cast<IntegerType>(value.getType());
  Value ones = arith::ConstantOp::create(
      builder, location, type,
      builder.getIntegerAttr(type, APInt::getAllOnes(type.getWidth())));
  Value known = arith::XOrIOp::create(builder, location, unknown, ones);
  return arith::AndIOp::create(builder, location, value, known);
}

/// Set the bits that the 2-state parts of a value of `type` at bit `low` take.
/// The members of a nested untagged union with 4-state members share their
/// storage, which keeps its X and Z bits.
static void markTwoStateBits(Type type, uint64_t low, APInt &bits) {
  if (!containsLogic(type)) {
    if (std::optional<uint64_t> span = sim::getProvenanceSpan(type))
      if (!sim::isManagedHandleType(type) && low < bits.getBitWidth())
        bits.setBits(low, std::min<uint64_t>(low + *span, bits.getBitWidth()));
    return;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (auto part = sim::getAggregateProvenanceSubelement(type, index))
      markTwoStateBits(sim::getAggregateElementType(type, index),
                       low + part->first, bits);
}

} // namespace

void readTwoStateParts(OpBuilder &builder, Location location, Type type,
                       bool keepValue, SmallVectorImpl<Value> &planes) {
  if (planes.size() != 2)
    return;
  if (!containsLogic(type)) {
    if (!keepValue)
      planes[0] = knownBits(builder, location, planes[0], planes[1]);
    planes.pop_back();
    return;
  }
  auto plane = cast<IntegerType>(planes[0].getType());
  APInt twoState(plane.getWidth(), 0);
  markTwoStateBits(type, 0, twoState);
  if (twoState.isZero())
    return;
  auto constant = [&](const APInt &bits) -> Value {
    return arith::ConstantOp::create(builder, location, plane,
                                     builder.getIntegerAttr(plane, bits));
  };
  if (!keepValue) {
    Value converted =
        arith::AndIOp::create(builder, location, planes[1], constant(twoState));
    planes[0] = knownBits(builder, location, planes[0], converted);
  }
  planes[1] =
      arith::AndIOp::create(builder, location, planes[1], constant(~twoState));
}

namespace {

class PackedAggregateExtractConversion final
    : public OpConversionPattern<sim::SimAggregateExtractOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateExtractOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto subelement = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    std::optional<unsigned> resultWidth =
        nativeStateWidth(op.getResult().getType());
    if (!subelement || !resultWidth || adaptor.getInput().empty())
      return failure();
    SmallVector<Value> results;
    for (Value plane : adaptor.getInput()) {
      auto inputType = dyn_cast<IntegerType>(plane.getType());
      if (!inputType)
        return failure();
      Value selected = plane;
      if (subelement->first != 0) {
        Value amount = arith::ConstantOp::create(
            rewriter, op.getLoc(), inputType,
            rewriter.getIntegerAttr(
                inputType, APInt(inputType.getWidth(), subelement->first)));
        selected = arith::ShRUIOp::create(rewriter, op.getLoc(), plane, amount);
      }
      IntegerType outputType = rewriter.getIntegerType(*resultWidth);
      if (inputType != outputType)
        selected = arith::TruncIOp::create(rewriter, op.getLoc(), outputType,
                                           selected);
      results.push_back(selected);
    }
    if (containsLogic(op.getResult().getType()) && results.size() != 2)
      return failure();
    if (sim::holdsUnionTag(op.getInput().getType()))
      readTwoStateParts(rewriter, op.getLoc(), op.getResult().getType(),
                        /*keepValue=*/true, results);
    else if (!containsLogic(op.getResult().getType()) && results.size() > 1)
      results = {knownBits(rewriter, op.getLoc(), results[0], results[1])};
    // A real has no unknown plane, so the reinterpretation happens once the
    // surplus planes are gone.
    results.front() = fromStoragePlane(
        rewriter, op.getLoc(), op.getResult().getType(), results.front());
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class PackedAggregateInsertConversion final
    : public OpConversionPattern<sim::SimAggregateInsertOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateInsertOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    std::optional<unsigned> resultWidth =
        nativeStateWidth(op.getResult().getType());
    auto subelement = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    if (!resultWidth || !subelement || adaptor.getInput().empty() ||
        adaptor.getReplacement().empty() || subelement->first > *resultWidth ||
        subelement->second > *resultWidth - subelement->first)
      return failure();
    IntegerType planeType = rewriter.getIntegerType(*resultWidth);
    APInt fieldMask = APInt::getBitsSet(*resultWidth, subelement->first,
                                        subelement->first + subelement->second);
    Value keepMask = arith::ConstantOp::create(
        rewriter, op.getLoc(), planeType,
        rewriter.getIntegerAttr(planeType, ~fieldMask));
    Value shift = arith::ConstantOp::create(
        rewriter, op.getLoc(), planeType,
        rewriter.getIntegerAttr(planeType,
                                APInt(*resultWidth, subelement->first)));
    Value zero = arith::ConstantOp::create(
        rewriter, op.getLoc(), planeType,
        rewriter.getIntegerAttr(planeType, APInt::getZero(*resultWidth)));
    SmallVector<Value> results;
    for (auto [index, input] : llvm::enumerate(adaptor.getInput())) {
      auto inputType = dyn_cast<IntegerType>(input.getType());
      if (!inputType || inputType != planeType)
        return failure();
      Value replacement = zero;
      if (index < adaptor.getReplacement().size()) {
        Value source = toStoragePlane(rewriter, op.getLoc(),
                                      adaptor.getReplacement()[index]);
        auto sourceType = dyn_cast<IntegerType>(source.getType());
        if (!sourceType || sourceType.getWidth() > *resultWidth)
          return failure();
        replacement = sourceType == planeType
                          ? source
                          : arith::ExtUIOp::create(rewriter, op.getLoc(),
                                                   planeType, source)
                                .getResult();
        if (subelement->first != 0)
          replacement =
              arith::ShLIOp::create(rewriter, op.getLoc(), replacement, shift);
      }
      Value preserved =
          arith::AndIOp::create(rewriter, op.getLoc(), input, keepMask);
      results.push_back(
          arith::OrIOp::create(rewriter, op.getLoc(), preserved, replacement));
    }
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class PackedAggregateConstructConversion final
    : public OpConversionPattern<sim::SimAggregateConstructOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateConstructOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    std::optional<unsigned> resultWidth =
        nativeStateWidth(op.getResult().getType());
    if (!resultWidth || adaptor.getElements().size() != op.getElements().size())
      return failure();
    IntegerType outputType = rewriter.getIntegerType(*resultWidth);
    auto zero = [&] {
      return arith::ConstantOp::create(
          rewriter, op.getLoc(), outputType,
          rewriter.getIntegerAttr(outputType, APInt::getZero(*resultWidth)));
    };
    auto place = [&](Value destination, Value source,
                     uint64_t offset) -> FailureOr<Value> {
      source = toStoragePlane(rewriter, op.getLoc(), source);
      auto sourceType = dyn_cast<IntegerType>(source.getType());
      if (!sourceType || sourceType.getWidth() > outputType.getWidth())
        return failure();
      Value extended = sourceType == outputType
                           ? source
                           : arith::ExtUIOp::create(rewriter, op.getLoc(),
                                                    outputType, source);
      if (offset != 0) {
        Value amount = arith::ConstantOp::create(
            rewriter, op.getLoc(), outputType,
            rewriter.getIntegerAttr(outputType,
                                    APInt(outputType.getWidth(), offset)));
        extended =
            arith::ShLIOp::create(rewriter, op.getLoc(), extended, amount);
      }
      return arith::OrIOp::create(rewriter, op.getLoc(), destination, extended)
          .getResult();
    };

    Value value = zero();
    Value unknown = zero();
    for (auto [index, converted] : llvm::enumerate(adaptor.getElements())) {
      auto subelement = sim::getAggregateProvenanceSubelement(
          op.getResult().getType(), index);
      if (!subelement || converted.empty())
        return failure();
      FailureOr<Value> placed =
          place(value, converted.front(), subelement->first);
      if (failed(placed))
        return failure();
      value = *placed;
      if (converted.size() == 2) {
        placed = place(unknown, converted[1], subelement->first);
        if (failed(placed))
          return failure();
        unknown = *placed;
      }
    }
    SmallVector<Value> results{value};
    if (containsLogic(op.getResult().getType()))
      results.push_back(unknown);
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class PackedAggregateSplatConversion final
    : public OpConversionPattern<sim::SimAggregateSplatOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateSplatOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    std::optional<unsigned> resultWidth =
        nativeStateWidth(op.getResult().getType());
    std::optional<unsigned> elementWidth =
        nativeStateWidth(op.getInput().getType());
    auto layout = sim::getSplatLayout(op);
    if (!layout || !resultWidth || !elementWidth || *elementWidth == 0 ||
        layout->strideBits < *elementWidth ||
        layout->strideBits * layout->count != *resultWidth ||
        adaptor.getInput().empty())
      return failure();
    uint64_t count = layout->count;
    uint64_t stride = layout->strideBits;

    IntegerType outputType = rewriter.getIntegerType(*resultWidth);
    auto constant = [&](uint64_t value) {
      return arith::ConstantOp::create(
          rewriter, op.getLoc(), outputType,
          rewriter.getIntegerAttr(outputType, APInt(*resultWidth, value)));
    };
    auto repeatPlane = [&](Value input) -> FailureOr<Value> {
      input = toStoragePlane(rewriter, op.getLoc(), input);
      auto inputType = dyn_cast<IntegerType>(input.getType());
      if (!inputType || inputType.getWidth() != *elementWidth)
        return failure();
      Value block =
          inputType == outputType
              ? input
              : arith::ExtUIOp::create(rewriter, op.getLoc(), outputType, input)
                    .getResult();
      Value result = constant(0);
      uint64_t remaining = count;
      uint64_t blockElements = 1;
      uint64_t resultElements = 0;
      while (remaining != 0) {
        if (remaining & 1) {
          Value placed = block;
          if (resultElements != 0)
            placed = arith::ShLIOp::create(rewriter, op.getLoc(), block,
                                           constant(resultElements * stride));
          result = arith::OrIOp::create(rewriter, op.getLoc(), result, placed);
          resultElements += blockElements;
        }
        remaining >>= 1;
        if (remaining == 0)
          break;
        Value shifted = arith::ShLIOp::create(rewriter, op.getLoc(), block,
                                              constant(blockElements * stride));
        block = arith::OrIOp::create(rewriter, op.getLoc(), block, shifted);
        blockElements *= 2;
      }
      return result;
    };

    SmallVector<Value> results;
    for (Value plane : adaptor.getInput()) {
      FailureOr<Value> repeated = repeatPlane(plane);
      if (failed(repeated))
        return failure();
      results.push_back(*repeated);
    }
    if (containsLogic(op.getResult().getType())) {
      if (results.size() != 2)
        return failure();
    } else if (results.size() > 1) {
      results.resize(1);
    }
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

} // namespace

std::optional<DynamicArrayAddress>
lowerDynamicArrayAddress(ConversionPatternRewriter &rewriter, Location location,
                         Type array, ValueRange indexPlanes) {
  if (indexPlanes.empty())
    return std::nullopt;
  int64_t left;
  int64_t right;
  bool packed;
  Type element;
  if (auto type = dyn_cast<sim::PackedArrayType>(array)) {
    left = type.getLeft();
    right = type.getRight();
    packed = true;
    element = type.getElementType();
  } else if (auto type = dyn_cast<sim::UnpackedArrayType>(array)) {
    left = type.getLeft();
    right = type.getRight();
    packed = false;
    element = type.getElementType();
  } else {
    return std::nullopt;
  }
  std::optional<unsigned> resultWidth = nativeStateWidth(element);
  std::optional<uint64_t> span = sim::getArrayElementStorageStride(array);
  uint64_t count = sim::getAggregateNumElements(array);
  if (!resultWidth || !span || count == 0)
    return std::nullopt;

  IntegerType i64 = rewriter.getI64Type();
  SignedI64Index convertedIndex =
      resizeSignedIndexToI64(rewriter, location, indexPlanes.front());
  Value index = convertedIndex.value;
  Value leftValue = arith::ConstantOp::create(rewriter, location, i64,
                                              rewriter.getI64IntegerAttr(left));
  Value rightValue = arith::ConstantOp::create(
      rewriter, location, i64, rewriter.getI64IntegerAttr(right));
  Value valid;
  Value ordinal;
  if (left >= right) {
    valid = arith::AndIOp::create(
        rewriter, location,
        arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::sle,
                              index, leftValue),
        arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::sge,
                              index, rightValue));
    ordinal = arith::SubIOp::create(rewriter, location, leftValue, index);
  } else {
    valid = arith::AndIOp::create(
        rewriter, location,
        arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::sge,
                              index, leftValue),
        arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::sle,
                              index, rightValue));
    ordinal = arith::SubIOp::create(rewriter, location, index, leftValue);
  }
  // The declared bounds fit in i64, but truncating a wider source index can
  // wrap an out-of-range value into that range.
  valid = arith::AndIOp::create(rewriter, location, valid,
                                convertedIndex.representable);
  if (indexPlanes.size() == 2) {
    Value known = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::eq, indexPlanes[1],
        arith::ConstantOp::create(
            rewriter, location, indexPlanes[1].getType(),
            rewriter.getZeroAttr(indexPlanes[1].getType())));
    valid = arith::AndIOp::create(rewriter, location, valid, known);
  }
  if (packed) {
    Value last = arith::ConstantOp::create(
        rewriter, location, i64,
        rewriter.getI64IntegerAttr(static_cast<int64_t>(count - 1)));
    ordinal = arith::SubIOp::create(rewriter, location, last, ordinal);
  }
  Value safeOrdinal = arith::SelectOp::create(
      rewriter, location, valid, ordinal,
      arith::ConstantOp::create(rewriter, location, i64,
                                rewriter.getI64IntegerAttr(0)));
  Value offset = arith::MulIOp::create(
      rewriter, location, safeOrdinal,
      arith::ConstantOp::create(rewriter, location, i64,
                                rewriter.getI64IntegerAttr(*span)));
  return DynamicArrayAddress{valid, offset, *resultWidth, *span, element};
}

namespace {

class AggregateDynamicExtractConversion final
    : public OpConversionPattern<sim::SimArrayDynExtractOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArrayDynExtractOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().empty())
      return failure();
    Location location = op.getLoc();
    std::optional<DynamicArrayAddress> address = lowerDynamicArrayAddress(
        rewriter, location, op.getInput().getType(), adaptor.getIndex());
    if (!address)
      return failure();
    Type element = address->elementType;
    unsigned resultWidth = address->elementWidth;
    IntegerType outputType = rewriter.getIntegerType(resultWidth);
    // IEEE 1800-2023 Table 7-1: an invalid index reads the element default.
    analysis::DefaultStoragePlanes defaults =
        analysis::getDefaultStoragePlanes(element);
    SmallVector<Value> results;
    for (auto [planeIndex, plane] : llvm::enumerate(adaptor.getInput())) {
      auto planeType = cast<IntegerType>(plane.getType());
      Value amount =
          resizeNativeInteger(rewriter, location, address->offset, planeType);
      Value shifted = arith::ShRUIOp::create(rewriter, location, plane, amount);
      Value extracted =
          planeType == outputType
              ? shifted
              : arith::TruncIOp::create(rewriter, location, outputType, shifted)
                    .getResult();
      APInt fallback = planeIndex == 0 ? defaults.value.zextOrTrunc(resultWidth)
                       : containsLogic(element)
                           ? defaults.unknown.zextOrTrunc(resultWidth)
                           : APInt::getZero(resultWidth);
      Value defaultValue = arith::ConstantOp::create(
          rewriter, location, outputType,
          rewriter.getIntegerAttr(outputType, fallback));
      results.push_back(arith::SelectOp::create(
          rewriter, location, address->valid, extracted, defaultValue));
    }
    if (containsLogic(element)) {
      if (results.size() != 2)
        return failure();
    } else if (results.size() > 1) {
      results.resize(1);
    }
    results.front() =
        fromStoragePlane(rewriter, location, element, results.front());
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class NativeWordExtractConversion final
    : public OpConversionPattern<schedule::NativeWordExtractOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(schedule::NativeWordExtractOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto span = sim::getProvenanceSpan(op.getInput().getType());
    auto width = sim::getPackedWidth(op.getResult().getType());
    if (!span || !width || adaptor.getInput().empty())
      return failure();
    Location loc = op.getLoc();
    Value offset = adaptor.getLowBit().front();
    auto offsetType = cast<IntegerType>(offset.getType());
    // Compare before narrowing to a storage plane. Sign extension makes a
    // negative offset fail the unsigned upper-bound check as well.
    if (offsetType.getWidth() < 65) {
      offsetType = rewriter.getIntegerType(65);
      offset = arith::ExtSIOp::create(rewriter, loc, offsetType, offset);
    }
    Value limit = arith::ConstantOp::create(
        rewriter, loc, offsetType,
        rewriter.getIntegerAttr(offsetType,
                                APInt(offsetType.getWidth(), *span - *width)));
    Value valid = arith::CmpIOp::create(
        rewriter, loc, arith::CmpIPredicate::ule, offset, limit);
    Value zero = arith::ConstantOp::create(rewriter, loc, offsetType,
                                           rewriter.getZeroAttr(offsetType));
    Value safeOffset =
        arith::SelectOp::create(rewriter, loc, valid, offset, zero);
    auto resultType = rewriter.getIntegerType(*width);
    SmallVector<Value> results;
    for (auto [i, plane] : llvm::enumerate(adaptor.getInput())) {
      auto planeType = cast<IntegerType>(plane.getType());
      Value amount = resizeNativeInteger(rewriter, loc, safeOffset, planeType);
      Value value = arith::ShRUIOp::create(rewriter, loc, plane, amount);
      if (planeType != resultType)
        value = arith::TruncIOp::create(rewriter, loc, resultType, value);
      Value fallback = arith::ConstantOp::create(
          rewriter, loc, resultType,
          rewriter.getIntegerAttr(resultType, i == 1 ? APInt::getAllOnes(*width)
                                                     : APInt::getZero(*width)));
      results.push_back(
          arith::SelectOp::create(rewriter, loc, valid, value, fallback));
    }
    rewriter.replaceOpWithMultiple(op, {ValueRange(results)});
    return success();
  }
};

class AggregateDynamicInsertConversion final
    : public OpConversionPattern<sim::SimArrayDynInsertOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArrayDynInsertOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().empty() ||
        adaptor.getReplacement().size() != adaptor.getInput().size())
      return failure();
    Location location = op.getLoc();
    std::optional<DynamicArrayAddress> address = lowerDynamicArrayAddress(
        rewriter, location, op.getInput().getType(), adaptor.getIndex());
    if (!address)
      return failure();
    std::optional<unsigned> arrayWidth =
        nativeStateWidth(op.getResult().getType());
    // The replacement occupies the low bits of the element's slot; writing more
    // than the slot spans would reach into the neighboring element.
    if (!arrayWidth || address->elementWidth > address->elementSpan ||
        address->elementWidth > *arrayWidth)
      return failure();
    IntegerType planeType = rewriter.getIntegerType(*arrayWidth);
    Value amount =
        resizeNativeInteger(rewriter, location, address->offset, planeType);
    Value elementMask = arith::ConstantOp::create(
        rewriter, location, planeType,
        rewriter.getIntegerAttr(
            planeType,
            APInt::getLowBitsSet(*arrayWidth, address->elementWidth)));
    Value keepMask = arith::XOrIOp::create(
        rewriter, location,
        arith::ConstantOp::create(
            rewriter, location, planeType,
            rewriter.getIntegerAttr(planeType, APInt::getAllOnes(*arrayWidth))),
        arith::ShLIOp::create(rewriter, location, elementMask, amount));
    SmallVector<Value> results;
    for (auto [plane, replacement] :
         llvm::zip(adaptor.getInput(), adaptor.getReplacement())) {
      if (cast<IntegerType>(plane.getType()) != planeType)
        return failure();
      Value source = toStoragePlane(rewriter, location, replacement);
      auto sourceType = dyn_cast<IntegerType>(source.getType());
      if (!sourceType || sourceType.getWidth() > *arrayWidth)
        return failure();
      Value extended =
          sourceType == planeType
              ? source
              : arith::ExtUIOp::create(rewriter, location, planeType, source)
                    .getResult();
      Value placed = arith::ShLIOp::create(
          rewriter, location,
          arith::AndIOp::create(rewriter, location, extended, elementMask),
          amount);
      Value preserved =
          arith::AndIOp::create(rewriter, location, plane, keepMask);
      Value written =
          arith::OrIOp::create(rewriter, location, preserved, placed);
      // IEEE 1800-2023 7.4.5: a write through an invalid index performs no
      // operation, so the plane keeps the value it already held.
      results.push_back(arith::SelectOp::create(
          rewriter, location, address->valid, written, plane));
    }
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class AggregateDefaultConversion final
    : public OpConversionPattern<sim::SimAggregateDefaultOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateDefaultOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    std::optional<unsigned> width = nativeStateWidth(op.getResult().getType());
    if (!width)
      return failure();
    IntegerType plane = rewriter.getIntegerType(*width);
    analysis::DefaultStoragePlanes defaults =
        analysis::getDefaultStoragePlanes(op.getResult().getType());
    SmallVector<Value> results{arith::ConstantOp::create(
        rewriter, op.getLoc(), plane,
        rewriter.getIntegerAttr(plane, defaults.value.zextOrTrunc(*width)))};
    if (containsLogic(op.getResult().getType()))
      results.push_back(arith::ConstantOp::create(
          rewriter, op.getLoc(), plane,
          rewriter.getIntegerAttr(plane,
                                  defaults.unknown.zextOrTrunc(*width))));
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class UnionConstructConversion final
    : public OpConversionPattern<sim::SimUnionConstructOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimUnionConstructOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getValue().empty())
      return failure();
    Type unionType = op.getResult().getType();
    std::optional<unsigned> width = nativeStateWidth(unionType);
    std::optional<uint64_t> payloadSpan = unionPayloadSpan(unionType);
    auto selected = sim::getAggregateProvenanceSubelement(
        unionType, static_cast<unsigned>(op.getIndex()));
    if (!width || !payloadSpan || !selected || *payloadSpan > *width ||
        selected->first > *payloadSpan ||
        selected->second > *payloadSpan - selected->first)
      return failure();
    IntegerType plane = rewriter.getIntegerType(*width);
    auto extend = [&](Value value) -> FailureOr<Value> {
      value = toStoragePlane(rewriter, op.getLoc(), value);
      auto type = dyn_cast<IntegerType>(value.getType());
      if (!type || type.getWidth() > plane.getWidth())
        return failure();
      if (type == plane)
        return value;
      return arith::ExtUIOp::create(rewriter, op.getLoc(), plane, value)
          .getResult();
    };
    FailureOr<Value> value = extend(adaptor.getValue().front());
    if (failed(value))
      return failure();
    Value unknown = arith::ConstantOp::create(
        rewriter, op.getLoc(), plane,
        rewriter.getIntegerAttr(plane, APInt::getZero(*width)));
    if (adaptor.getValue().size() == 2) {
      FailureOr<Value> convertedUnknown = extend(adaptor.getValue()[1]);
      if (failed(convertedUnknown))
        return failure();
      unknown = *convertedUnknown;
    }
    if (selected->first != 0) {
      Value amount = arith::ConstantOp::create(
          rewriter, op.getLoc(), plane,
          rewriter.getIntegerAttr(plane,
                                  APInt(plane.getWidth(), selected->first)));
      *value = arith::ShLIOp::create(rewriter, op.getLoc(), *value, amount);
      unknown = arith::ShLIOp::create(rewriter, op.getLoc(), unknown, amount);
    }

    uint64_t tag = 0;
    unsigned tagBits = 0;
    if (auto packed = dyn_cast<sim::PackedUnionType>(unionType);
        packed && packed.getIsTagged()) {
      tag = op.getIndex();
      tagBits = packed.getTagBits();
    } else if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(unionType);
               unpacked && unpacked.getIsTagged()) {
      tag = static_cast<uint64_t>(op.getIndex()) + 1;
      tagBits = llvm::Log2_64_Ceil(
          static_cast<uint64_t>(sim::getAggregateNumElements(unionType)) + 1);
    }
    if (tagBits != 0) {
      APInt tagValue(*width, tag);
      tagValue <<= *payloadSpan;
      Value encoded =
          arith::ConstantOp::create(rewriter, op.getLoc(), plane,
                                    rewriter.getIntegerAttr(plane, tagValue));
      *value = arith::OrIOp::create(rewriter, op.getLoc(), *value, encoded);
    }
    SmallVector<Value> results{*value};
    if (containsLogic(unionType))
      results.push_back(unknown);
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class UnionExtractConversion final
    : public OpConversionPattern<sim::SimUnionExtractOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimUnionExtractOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    std::optional<unsigned> resultWidth =
        nativeStateWidth(op.getResult().getType());
    auto selected = sim::getAggregateProvenanceSubelement(
        op.getInput().getType(), static_cast<unsigned>(op.getIndex()));
    if (!resultWidth || !selected || adaptor.getInput().empty())
      return failure();
    IntegerType resultType = rewriter.getIntegerType(*resultWidth);
    SmallVector<Value> results;
    for (Value plane : adaptor.getInput()) {
      auto inputType = dyn_cast<IntegerType>(plane.getType());
      if (!inputType || inputType.getWidth() < *resultWidth)
        return failure();
      Value selectedPlane = plane;
      if (selected->first != 0) {
        Value amount = arith::ConstantOp::create(
            rewriter, op.getLoc(), inputType,
            rewriter.getIntegerAttr(
                inputType, APInt(inputType.getWidth(), selected->first)));
        selectedPlane =
            arith::ShRUIOp::create(rewriter, op.getLoc(), plane, amount);
      }
      if (inputType != resultType)
        selectedPlane = arith::TruncIOp::create(rewriter, op.getLoc(),
                                                resultType, selectedPlane);
      results.push_back(selectedPlane);
    }
    if (containsLogic(op.getResult().getType()) && results.size() != 2)
      return failure();
    // The 2-state parts of the member read the X and Z bits that another
    // member left as zeros (IEEE 1800-2023 6.11.2, 7.3).
    auto choice = dyn_cast<sim::UnpackedUnionType>(op.getInput().getType());
    bool keepValue = (choice && choice.getIsTagged()) ||
                     sim::holdsUnionTag(op.getResult().getType());
    readTwoStateParts(rewriter, op.getLoc(), op.getResult().getType(),
                      keepValue, results);
    results.front() = fromStoragePlane(
        rewriter, op.getLoc(), op.getResult().getType(), results.front());
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

class UnionIsActiveConversion final
    : public OpConversionPattern<sim::SimUnionIsActiveOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimUnionIsActiveOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type unionType = op.getInput().getType();
    std::optional<uint64_t> payloadSpan = unionPayloadSpan(unionType);
    if (!payloadSpan || adaptor.getInput().empty())
      return failure();
    unsigned tagBits = 0;
    uint64_t expected = 0;
    if (auto packed = dyn_cast<sim::PackedUnionType>(unionType)) {
      tagBits = packed.getTagBits();
      expected = op.getIndex();
    } else if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(unionType)) {
      tagBits = llvm::Log2_64_Ceil(
          static_cast<uint64_t>(sim::getAggregateNumElements(unionType)) + 1);
      expected = static_cast<uint64_t>(op.getIndex()) + 1;
    }
    if (tagBits == 0) {
      Value active =
          arith::ConstantOp::create(rewriter, op.getLoc(), rewriter.getI1Type(),
                                    rewriter.getBoolAttr(true));
      rewriter.replaceOp(op, active);
      return success();
    }
    auto extractTag = [&](Value plane) -> FailureOr<Value> {
      auto planeType = dyn_cast<IntegerType>(plane.getType());
      if (!planeType || *payloadSpan + tagBits > planeType.getWidth())
        return failure();
      Value shifted = plane;
      if (*payloadSpan != 0) {
        Value amount = arith::ConstantOp::create(
            rewriter, op.getLoc(), planeType,
            rewriter.getIntegerAttr(planeType, *payloadSpan));
        shifted = arith::ShRUIOp::create(rewriter, op.getLoc(), plane, amount);
      }
      auto tagType = rewriter.getIntegerType(tagBits);
      if (tagType != planeType)
        shifted =
            arith::TruncIOp::create(rewriter, op.getLoc(), tagType, shifted);
      return shifted;
    };
    FailureOr<Value> tag = extractTag(adaptor.getInput().front());
    if (failed(tag))
      return failure();
    auto tagType = cast<IntegerType>((*tag).getType());
    Value expectedTag =
        arith::ConstantOp::create(rewriter, op.getLoc(), tagType,
                                  rewriter.getIntegerAttr(tagType, expected));
    Value equal = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, *tag, expectedTag);
    if (adaptor.getInput().size() == 2) {
      FailureOr<Value> unknownTag = extractTag(adaptor.getInput()[1]);
      if (failed(unknownTag))
        return failure();
      Value zero = arith::ConstantOp::create(
          rewriter, op.getLoc(), tagType, rewriter.getIntegerAttr(tagType, 0));
      Value known = arith::CmpIOp::create(
          rewriter, op.getLoc(), arith::CmpIPredicate::eq, *unknownTag, zero);
      equal = arith::AndIOp::create(rewriter, op.getLoc(), equal, known);
    }
    rewriter.replaceOp(op, equal);
    return success();
  }
};

/// Lower plain-integral fixed unpacked array comparison (IEEE 1800-2023 7.4.6,
/// 11.4.5). Small SSA arrays (<= 128 bits) compare directly in integer
/// registers; wider or memory-backed arrays compare in <N x i64> vector lanes
/// with llvm.vector.reduce.or (in 64-byte blocks with early exit for large
/// arrays) so no integer wider than 128 bits is produced and compile time
/// scales linearly.
class ArrayCompareConversion final
    : public OpConversionPattern<sim::SimArrayCompareOp> {
public:
  ArrayCompareConversion(const TypeConverter &converter, MLIRContext *context,
                         bool experimentalTwoState)
      : OpConversionPattern(converter, context),
        experimentalTwoState(experimentalTwoState) {}

  LogicalResult
  matchAndRewrite(sim::SimArrayCompareOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto layout = sim::getArrayCompareLayout(op.getLhs().getType(),
                                             op.getRhs().getType());
    if (!layout || adaptor.getLhs().empty() || adaptor.getRhs().empty())
      return failure();

    Location loc = op.getLoc();
    IntegerType i1 = rewriter.getI1Type();
    IntegerType i64 = rewriter.getI64Type();
    bool returnsLogic = isa<sim::LogicType>(op.getResult().getType());

    auto isZeroUnknown = [](Value plane) -> bool {
      if (!plane)
        return true;
      if (isa<LLVM::LLVMPointerType>(plane.getType()))
        return isa_and_nonnull<LLVM::ZeroOp>(plane.getDefiningOp());
      return matchPattern(plane, m_Zero());
    };

    Value lv = adaptor.getLhs().front();
    Value rv = adaptor.getRhs().front();
    Value lu = (!experimentalTwoState && adaptor.getLhs().size() == 2 &&
                !isZeroUnknown(adaptor.getLhs()[1]))
                   ? adaptor.getLhs()[1]
                   : Value();
    Value ru = (!experimentalTwoState && adaptor.getRhs().size() == 2 &&
                !isZeroUnknown(adaptor.getRhs()[1]))
                   ? adaptor.getRhs()[1]
                   : Value();

    auto replaceResult = [&](Value valueBit, Value unknownBit = Value()) {
      if (!returnsLogic) {
        rewriter.replaceOp(op, valueBit);
        return;
      }
      if (!unknownBit)
        unknownBit = arith::ConstantOp::create(rewriter, loc, i1,
                                               rewriter.getBoolAttr(false));
      SmallVector<Value> results{valueBit, unknownBit};
      rewriter.replaceOpWithMultiple(op, {ValueRange(results)});
    };

    bool leftIsPtr = isa<LLVM::LLVMPointerType>(lv.getType());
    bool rightIsPtr = isa<LLVM::LLVMPointerType>(rv.getType());
    if (!leftIsPtr && !rightIsPtr && layout->totalBits <= 128) {
      auto planeType = dyn_cast<IntegerType>(lv.getType());
      if (!planeType || planeType != rv.getType() ||
          planeType.getWidth() != layout->totalBits)
        return failure();
      unsigned width = planeType.getWidth();
      APInt mask = APInt::getAllOnes(width);
      if (layout->elementBits < layout->strideBits) {
        mask = APInt::getZero(width);
        APInt elemMask = APInt::getLowBitsSet(width, layout->elementBits);
        for (uint64_t i = 0; i != layout->elementCount; ++i)
          mask |= elemMask.shl(i * layout->strideBits);
      }
      bool hasMask = !mask.isAllOnes();
      Value maskVal = hasMask ? arith::ConstantOp::create(
                                    rewriter, loc, planeType,
                                    rewriter.getIntegerAttr(planeType, mask))
                                    .getResult()
                              : Value();
      Value zero = arith::ConstantOp::create(
          rewriter, loc, planeType,
          rewriter.getIntegerAttr(planeType, APInt::getZero(width)));
      if (!lu && !ru) {
        Value diff = arith::XOrIOp::create(rewriter, loc, lv, rv);
        if (hasMask)
          diff = arith::AndIOp::create(rewriter, loc, diff, maskVal);
        Value equal = arith::CmpIOp::create(
            rewriter, loc, arith::CmpIPredicate::eq, diff, zero);
        replaceResult(equal);
        return success();
      }
      if (op.getKind() == sim::CompareKind::CaseEq) {
        Value dv = arith::XOrIOp::create(rewriter, loc, lv, rv);
        Value du = (lu && ru)
                       ? Value(arith::XOrIOp::create(rewriter, loc, lu, ru))
                       : (lu ? lu : ru);
        Value diff = arith::OrIOp::create(rewriter, loc, dv, du);
        if (hasMask)
          diff = arith::AndIOp::create(rewriter, loc, diff, maskVal);
        Value equal = arith::CmpIOp::create(
            rewriter, loc, arith::CmpIPredicate::eq, diff, zero);
        replaceResult(equal);
        return success();
      }
      if (!returnsLogic) {
        Value dv = arith::XOrIOp::create(rewriter, loc, lv, rv);
        Value u = (lu && ru)
                      ? Value(arith::OrIOp::create(rewriter, loc, lu, ru))
                      : (lu ? lu : ru);
        Value bad = arith::OrIOp::create(rewriter, loc, dv, u);
        if (hasMask)
          bad = arith::AndIOp::create(rewriter, loc, bad, maskVal);
        Value equal = arith::CmpIOp::create(
            rewriter, loc, arith::CmpIPredicate::eq, bad, zero);
        replaceResult(equal);
        return success();
      }
      Value u = (lu && ru) ? Value(arith::OrIOp::create(rewriter, loc, lu, ru))
                           : (lu ? lu : ru);
      if (hasMask)
        u = arith::AndIOp::create(rewriter, loc, u, maskVal);
      Value dv = arith::XOrIOp::create(rewriter, loc, lv, rv);
      Value allOrMask = hasMask ? maskVal
                                : arith::ConstantOp::create(
                                      rewriter, loc, planeType,
                                      rewriter.getIntegerAttr(
                                          planeType, APInt::getAllOnes(width)))
                                      .getResult();
      Value knownMask = arith::XOrIOp::create(rewriter, loc, u, allOrMask);
      Value defDiff = arith::AndIOp::create(rewriter, loc, dv, knownMask);
      Value anyDefDiff = arith::CmpIOp::create(
          rewriter, loc, arith::CmpIPredicate::ne, defDiff, zero);
      Value anyUnk = arith::CmpIOp::create(rewriter, loc,
                                           arith::CmpIPredicate::ne, u, zero);
      Value combined = arith::OrIOp::create(rewriter, loc, defDiff, u);
      Value outVal = arith::CmpIOp::create(
          rewriter, loc, arith::CmpIPredicate::eq, combined, zero);
      Value trueI1 = arith::ConstantOp::create(rewriter, loc, i1,
                                               rewriter.getBoolAttr(true));
      Value noDefDiff =
          arith::XOrIOp::create(rewriter, loc, anyDefDiff, trueI1);
      Value outUnk = arith::AndIOp::create(rewriter, loc, noDefDiff, anyUnk);
      replaceResult(outVal, outUnk);
      return success();
    }

    SmallVector<Value, 4> temporaries;
    auto ensurePointer = [&](Value plane) -> Value {
      if (!plane || isa<LLVM::LLVMPointerType>(plane.getType()))
        return plane;
      Value buffer = beginTemporary(rewriter, loc, plane.getType(), 8);
      LLVM::StoreOp::create(rewriter, loc, plane, buffer, 8);
      temporaries.push_back(buffer);
      return buffer;
    };
    Value lvPtr = ensurePointer(lv);
    Value rvPtr = ensurePointer(rv);
    Value luPtr = ensurePointer(lu);
    Value ruPtr = ensurePointer(ru);

    bool hasUnknown = static_cast<bool>(luPtr || ruPtr);
    bool logicalFourState = returnsLogic && hasUnknown;
    bool condFourState =
        !returnsLogic && op.getKind() == sim::CompareKind::Eq && hasUnknown;
    bool caseFourState = op.getKind() == sim::CompareKind::CaseEq && hasUnknown;
    Value zeroI64 = llvmConstant(rewriter, loc, i64, 0);

    auto makeAllOnes = [&](Type type) -> Value {
      if (auto vec = dyn_cast<VectorType>(type)) {
        SmallVector<uint64_t, 8> ones(vec.getNumElements(), ~uint64_t{0});
        return LLVM::ConstantOp::create(
                   rewriter, loc, vec,
                   DenseIntElementsAttr::get(vec, ArrayRef<uint64_t>(ones)))
            .getResult();
      }
      return llvmConstant(rewriter, loc, i64, ~uint64_t{0});
    };

    auto makeMaskValue = [&](Type laneType, ArrayRef<uint64_t> wordMasks,
                             uint64_t startWordMod) -> Value {
      if (auto vec = dyn_cast<VectorType>(laneType)) {
        unsigned lanes = vec.getNumElements();
        SmallVector<uint64_t, 8> values;
        values.reserve(lanes);
        bool allOnes = true;
        for (unsigned k = 0; k != lanes; ++k) {
          uint64_t m = wordMasks[(startWordMod + k) % wordMasks.size()];
          values.push_back(m);
          allOnes &= (m == ~uint64_t{0});
        }
        if (allOnes)
          return Value();
        return LLVM::ConstantOp::create(
                   rewriter, loc, vec,
                   DenseIntElementsAttr::get(vec, ArrayRef<uint64_t>(values)))
            .getResult();
      }
      uint64_t m = wordMasks[startWordMod % wordMasks.size()];
      return m == ~uint64_t{0} ? Value() : llvmConstant(rewriter, loc, i64, m);
    };

    auto evalLaneOps = [&](Value leftVal, Value leftUnk, Value rightVal,
                           Value rightUnk,
                           Value maskVal) -> std::pair<Value, Value> {
      if (!leftUnk && !rightUnk) {
        Value diff = LLVM::XOrOp::create(rewriter, loc, leftVal, rightVal);
        if (maskVal)
          diff = LLVM::AndOp::create(rewriter, loc, diff, maskVal);
        return {diff, Value()};
      }
      if (caseFourState) {
        Value dv = LLVM::XOrOp::create(rewriter, loc, leftVal, rightVal);
        Value du =
            (leftUnk && rightUnk)
                ? Value(LLVM::XOrOp::create(rewriter, loc, leftUnk, rightUnk))
                : (leftUnk ? leftUnk : rightUnk);
        Value diff = LLVM::OrOp::create(rewriter, loc, dv, du);
        if (maskVal)
          diff = LLVM::AndOp::create(rewriter, loc, diff, maskVal);
        return {diff, Value()};
      }
      if (condFourState) {
        Value dv = LLVM::XOrOp::create(rewriter, loc, leftVal, rightVal);
        Value u =
            (leftUnk && rightUnk)
                ? Value(LLVM::OrOp::create(rewriter, loc, leftUnk, rightUnk))
                : (leftUnk ? leftUnk : rightUnk);
        Value bad = LLVM::OrOp::create(rewriter, loc, dv, u);
        if (maskVal)
          bad = LLVM::AndOp::create(rewriter, loc, bad, maskVal);
        return {bad, Value()};
      }
      Value u =
          (leftUnk && rightUnk)
              ? Value(LLVM::OrOp::create(rewriter, loc, leftUnk, rightUnk))
              : (leftUnk ? leftUnk : rightUnk);
      if (maskVal)
        u = LLVM::AndOp::create(rewriter, loc, u, maskVal);
      Value dv = LLVM::XOrOp::create(rewriter, loc, leftVal, rightVal);
      Value allOrMask = maskVal ? maskVal : makeAllOnes(leftVal.getType());
      Value knownMask = LLVM::XOrOp::create(rewriter, loc, u, allOrMask);
      Value defDiff = LLVM::AndOp::create(rewriter, loc, dv, knownMask);
      return {defDiff, u};
    };

    auto evalWordChunk =
        [&](Value dynOff, uint64_t staticOff, uint64_t numWords,
            ArrayRef<uint64_t> wordMasks) -> std::pair<Value, Value> {
      Type laneType = numWords == 1
                          ? Type(i64)
                          : Type(VectorType::get({int64_t(numWords)}, i64));
      Value leftVal =
          createLoadAt(rewriter, loc, laneType, lvPtr, dynOff, staticOff, 1);
      Value rightVal =
          createLoadAt(rewriter, loc, laneType, rvPtr, dynOff, staticOff, 1);
      Value leftUnk = luPtr ? createLoadAt(rewriter, loc, laneType, luPtr,
                                           dynOff, staticOff, 1)
                            : Value();
      Value rightUnk = ruPtr ? createLoadAt(rewriter, loc, laneType, ruPtr,
                                            dynOff, staticOff, 1)
                             : Value();
      Value maskVal = makeMaskValue(laneType, wordMasks, 0);
      return evalLaneOps(leftVal, leftUnk, rightVal, rightUnk, maskVal);
    };

    auto reduceToI64 = [&](Value v) -> Value {
      if (!v)
        return Value();
      if (isa<VectorType>(v.getType()))
        return LLVM::vector_reduce_or::create(rewriter, loc, i64, v)
            .getResult();
      return v;
    };

    auto loadTailWord = [&](Value base, Value dynOff, uint64_t staticOff,
                            unsigned tailBytes) -> Value {
      if (tailBytes == 8)
        return createLoadAt(rewriter, loc, i64, base, dynOff, staticOff, 1);
      Value acc;
      unsigned pos = 0;
      auto addPiece = [&](unsigned pieceBytes) {
        IntegerType pieceTy = rewriter.getIntegerType(pieceBytes * 8);
        Value raw = createLoadAt(rewriter, loc, pieceTy, base, dynOff,
                                 staticOff + pos, 1);
        Value wide = arith::ExtUIOp::create(rewriter, loc, i64, raw);
        if (pos != 0) {
          Value shift = llvmConstant(rewriter, loc, i64, uint64_t{pos} * 8);
          wide = arith::ShLIOp::create(rewriter, loc, wide, shift);
        }
        acc =
            acc ? Value(arith::OrIOp::create(rewriter, loc, acc, wide)) : wide;
        pos += pieceBytes;
      };
      if (tailBytes >= 4)
        addPiece(4);
      if (tailBytes - pos >= 2)
        addPiece(2);
      if (tailBytes - pos >= 1)
        addPiece(1);
      return acc;
    };

    auto evalTail = [&](Value dynOff, uint64_t staticOff, unsigned tailBits,
                        uint64_t wordMask) -> std::pair<Value, Value> {
      unsigned tailBytes = llvm::divideCeil(tailBits, 8u);
      uint64_t tailMask = wordMask & llvm::maskTrailingOnes<uint64_t>(tailBits);
      Value leftVal = loadTailWord(lvPtr, dynOff, staticOff, tailBytes);
      Value rightVal = loadTailWord(rvPtr, dynOff, staticOff, tailBytes);
      Value leftUnk =
          luPtr ? loadTailWord(luPtr, dynOff, staticOff, tailBytes) : Value();
      Value rightUnk =
          ruPtr ? loadTailWord(ruPtr, dynOff, staticOff, tailBytes) : Value();
      uint64_t loadedMask = llvm::maskTrailingOnes<uint64_t>(tailBytes * 8);
      Value maskVal = tailMask == loadedMask
                          ? Value()
                          : llvmConstant(rewriter, loc, i64, tailMask);
      return evalLaneOps(leftVal, leftUnk, rightVal, rightUnk, maskVal);
    };

    auto orInto = [&](Value acc, Value next) -> Value {
      if (!next)
        return acc;
      return acc ? Value(LLVM::OrOp::create(rewriter, loc, acc, next)) : next;
    };

    auto emitRegionCompare =
        [&](Value baseDynOff, uint64_t regionBits,
            ArrayRef<uint64_t> wordMasks) -> std::pair<Value, Value> {
      uint64_t fullWords = regionBits / 64;
      unsigned tailBits = static_cast<unsigned>(regionBits % 64);
      uint64_t periodWords = wordMasks.size();
      uint64_t blockWords = (8 / periodWords) * periodWords;
      uint64_t straightLineLimit = 2 * blockWords;

      if (fullWords <= straightLineLimit) {
        Value accDiff, accUnk;
        if (fullWords == 2 * blockWords) {
          auto [d0, u0] = evalWordChunk(baseDynOff, 0, blockWords, wordMasks);
          auto [d1, u1] =
              evalWordChunk(baseDynOff, blockWords * 8, blockWords, wordMasks);
          Value combinedDiff = LLVM::OrOp::create(rewriter, loc, d0, d1);
          accDiff = reduceToI64(combinedDiff);
          if (logicalFourState) {
            Value combinedUnk = LLVM::OrOp::create(rewriter, loc, u0, u1);
            accUnk = reduceToI64(combinedUnk);
          }
        } else {
          uint64_t posWords = 0;
          while (posWords < fullWords) {
            uint64_t chunk = std::min(blockWords, fullWords - posWords);
            auto [d, u] =
                evalWordChunk(baseDynOff, posWords * 8, chunk, wordMasks);
            accDiff = orInto(accDiff, reduceToI64(d));
            if (logicalFourState)
              accUnk = orInto(accUnk, reduceToI64(u));
            posWords += chunk;
          }
        }
        if (tailBits != 0) {
          auto [td, tu] = evalTail(baseDynOff, fullWords * 8, tailBits,
                                   wordMasks[fullWords % periodWords]);
          accDiff = orInto(accDiff, td);
          if (logicalFourState)
            accUnk = orInto(accUnk, tu);
        }
        Value ok = LLVM::ICmpOp::create(rewriter, loc, LLVM::ICmpPredicate::eq,
                                        accDiff, zeroI64);
        return {ok, accUnk};
      }

      uint64_t loopBlocks = fullWords / blockWords;
      uint64_t blockBytes = blockWords * 8;
      uint64_t loopEndBytes = loopBlocks * blockBytes;
      uint64_t remWords = fullWords % blockWords;
      bool hasTail = remWords != 0 || tailBits != 0;

      Block *entry = rewriter.getInsertionBlock();
      Block *after = rewriter.splitBlock(entry, rewriter.getInsertionPoint());
      after->addArgument(i1, loc);
      if (logicalFourState)
        after->addArgument(i64, loc);

      SmallVector<Type, 2> loopTypes{i64};
      SmallVector<Location, 2> loopLocs{loc};
      if (logicalFourState) {
        loopTypes.push_back(i64);
        loopLocs.push_back(loc);
      }
      Block *loop = rewriter.createBlock(after, loopTypes, loopLocs);
      rewriter.setInsertionPointToEnd(entry);
      SmallVector<Value, 2> entryArgs{zeroI64};
      if (logicalFourState)
        entryArgs.push_back(zeroI64);
      cf::BranchOp::create(rewriter, loc, loop, entryArgs);

      rewriter.setInsertionPointToStart(loop);
      Value loopOff = loop->getArgument(0);
      Value dynOff =
          baseDynOff
              ? Value(LLVM::AddOp::create(rewriter, loc, baseDynOff, loopOff))
              : loopOff;
      auto [vecDiff, vecUnk] = evalWordChunk(dynOff, 0, blockWords, wordMasks);
      Value chunkDiff = reduceToI64(vecDiff);
      Value newUnk;
      if (logicalFourState) {
        Value chunkUnk = reduceToI64(vecUnk);
        newUnk =
            LLVM::OrOp::create(rewriter, loc, loop->getArgument(1), chunkUnk);
      }
      Value chunkOk = LLVM::ICmpOp::create(
          rewriter, loc, LLVM::ICmpPredicate::eq, chunkDiff, zeroI64);
      Value blockBytesVal = llvmConstant(rewriter, loc, i64, blockBytes);
      Value nextOff =
          LLVM::AddOp::create(rewriter, loc, loopOff, blockBytesVal);
      Value loopEndVal = llvmConstant(rewriter, loc, i64, loopEndBytes);
      Value more = LLVM::ICmpOp::create(rewriter, loc, LLVM::ICmpPredicate::ult,
                                        nextOff, loopEndVal);
      Value keepGoing = LLVM::AndOp::create(rewriter, loc, chunkOk, more);

      SmallVector<Value, 2> backArgs{nextOff};
      if (logicalFourState)
        backArgs.push_back(newUnk);

      if (!hasTail) {
        SmallVector<Value, 2> exitArgs{chunkOk};
        if (logicalFourState)
          exitArgs.push_back(newUnk);
        cf::CondBranchOp::create(rewriter, loc, keepGoing, loop, backArgs,
                                 after, exitArgs);
      } else {
        Block *loopExit = rewriter.createBlock(after);
        Block *checkTail = rewriter.createBlock(after);
        rewriter.setInsertionPointToEnd(loop);
        cf::CondBranchOp::create(rewriter, loc, keepGoing, loop, backArgs,
                                 loopExit, ValueRange{});

        rewriter.setInsertionPointToStart(loopExit);
        Value falseI1 = arith::ConstantOp::create(rewriter, loc, i1,
                                                  rewriter.getBoolAttr(false));
        SmallVector<Value, 2> earlyArgs{falseI1};
        if (logicalFourState)
          earlyArgs.push_back(newUnk);
        cf::CondBranchOp::create(rewriter, loc, chunkOk, checkTail,
                                 ValueRange{}, after, earlyArgs);

        rewriter.setInsertionPointToStart(checkTail);
        Value tailDiff;
        Value tailUnk = newUnk;
        if (remWords != 0) {
          auto [rd, ru] =
              evalWordChunk(baseDynOff, loopEndBytes, remWords, wordMasks);
          tailDiff = orInto(tailDiff, reduceToI64(rd));
          if (logicalFourState)
            tailUnk = orInto(tailUnk, reduceToI64(ru));
        }
        if (tailBits != 0) {
          auto [td, tu] = evalTail(baseDynOff, fullWords * 8, tailBits,
                                   wordMasks[fullWords % periodWords]);
          tailDiff = orInto(tailDiff, td);
          if (logicalFourState)
            tailUnk = orInto(tailUnk, tu);
        }
        Value tailOk = LLVM::ICmpOp::create(
            rewriter, loc, LLVM::ICmpPredicate::eq, tailDiff, zeroI64);
        SmallVector<Value, 2> tailArgs{tailOk};
        if (logicalFourState)
          tailArgs.push_back(tailUnk);
        cf::BranchOp::create(rewriter, loc, after, tailArgs);
      }

      rewriter.setInsertionPointToStart(after);
      return {after->getArgument(0),
              logicalFourState ? after->getArgument(1) : Value()};
    };

    Value noDefDiff, finalUnk;
    if (layout->elementBits == layout->strideBits) {
      std::tie(noDefDiff, finalUnk) =
          emitRegionCompare(Value(), layout->totalBits, {~uint64_t{0}});
    } else {
      uint64_t periodWords =
          layout->strideBits / std::gcd<uint64_t>(layout->strideBits, 64);
      if (periodWords <= 8) {
        uint64_t periodBits = periodWords * 64;
        SmallVector<uint64_t, 8> wordMasks(periodWords, 0);
        for (uint64_t bit = 0; bit != periodBits; ++bit)
          if (bit % layout->strideBits < layout->elementBits)
            wordMasks[bit / 64] |= uint64_t{1} << (bit % 64);
        std::tie(noDefDiff, finalUnk) =
            emitRegionCompare(Value(), layout->totalBits, wordMasks);
      } else {
        // Large padded elements (> 512 bits with byte-aligned stride): loop
        // over elements and compare each element's active bits with <N x i64>
        // vectors so the code size remains O(1).
        if (layout->strideBits % 8 != 0)
          return failure();
        uint64_t strideBytes = layout->strideBits / 8;
        uint64_t endBytes = layout->elementCount * strideBytes;

        Block *entry = rewriter.getInsertionBlock();
        Block *after = rewriter.splitBlock(entry, rewriter.getInsertionPoint());
        after->addArgument(i1, loc);
        if (logicalFourState)
          after->addArgument(i64, loc);

        SmallVector<Type, 2> loopTypes{i64};
        SmallVector<Location, 2> loopLocs{loc};
        if (logicalFourState) {
          loopTypes.push_back(i64);
          loopLocs.push_back(loc);
        }
        Block *elemLoop = rewriter.createBlock(after, loopTypes, loopLocs);
        rewriter.setInsertionPointToEnd(entry);
        SmallVector<Value, 2> entryArgs{zeroI64};
        if (logicalFourState)
          entryArgs.push_back(zeroI64);
        cf::BranchOp::create(rewriter, loc, elemLoop, entryArgs);

        rewriter.setInsertionPointToStart(elemLoop);
        Value elemOff = elemLoop->getArgument(0);
        auto [elemOk, elemUnk] =
            emitRegionCompare(elemOff, layout->elementBits, {~uint64_t{0}});
        Value newUnk;
        if (logicalFourState)
          newUnk = LLVM::OrOp::create(rewriter, loc, elemLoop->getArgument(1),
                                      elemUnk);
        Value strideVal = llvmConstant(rewriter, loc, i64, strideBytes);
        Value nextOff = LLVM::AddOp::create(rewriter, loc, elemOff, strideVal);
        Value endVal = llvmConstant(rewriter, loc, i64, endBytes);
        Value more = LLVM::ICmpOp::create(
            rewriter, loc, LLVM::ICmpPredicate::ult, nextOff, endVal);
        Value keepGoing = LLVM::AndOp::create(rewriter, loc, elemOk, more);

        SmallVector<Value, 2> backArgs{nextOff};
        SmallVector<Value, 2> exitArgs{elemOk};
        if (logicalFourState) {
          backArgs.push_back(newUnk);
          exitArgs.push_back(newUnk);
        }
        cf::CondBranchOp::create(rewriter, loc, keepGoing, elemLoop, backArgs,
                                 after, exitArgs);
        rewriter.setInsertionPointToStart(after);
        noDefDiff = after->getArgument(0);
        if (logicalFourState)
          finalUnk = after->getArgument(1);
      }
    }

    for (Value tmp : temporaries)
      endTemporary(rewriter, loc, tmp);

    if (logicalFourState) {
      Value anyUnk = LLVM::ICmpOp::create(
          rewriter, loc, LLVM::ICmpPredicate::ne, finalUnk, zeroI64);
      Value trueI1 = arith::ConstantOp::create(rewriter, loc, i1,
                                               rewriter.getBoolAttr(true));
      Value noUnk = LLVM::XOrOp::create(rewriter, loc, anyUnk, trueI1);
      Value outVal = LLVM::AndOp::create(rewriter, loc, noDefDiff, noUnk);
      Value outUnk = LLVM::AndOp::create(rewriter, loc, noDefDiff, anyUnk);
      replaceResult(outVal, outUnk);
    } else {
      replaceResult(noDefDiff);
    }
    return success();
  }

private:
  bool experimentalTwoState;
};

} // namespace

void populateAggregateToLLVMConversionPatterns(RewritePatternSet &patterns,
                                               TypeConverter &converter,
                                               bool experimentalTwoState) {
  MLIRContext *context = patterns.getContext();
  patterns
      .add<PackedAggregateExtractConversion, PackedAggregateInsertConversion,
           PackedAggregateConstructConversion, PackedAggregateSplatConversion,
           AggregateDynamicExtractConversion, NativeWordExtractConversion,
           AggregateDynamicInsertConversion, AggregateDefaultConversion,
           UnionConstructConversion, UnionExtractConversion,
           UnionIsActiveConversion>(converter, context);
  patterns.add<ArrayCompareConversion>(converter, context,
                                       experimentalTwoState);
}

} // namespace talos::detail
