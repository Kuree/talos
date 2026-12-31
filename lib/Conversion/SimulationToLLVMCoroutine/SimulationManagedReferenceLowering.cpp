//===- SimulationManagedReferenceLowering.cpp - Reference patterns ---===//

#include "NativeStateAccess.h"
#include "SimulationLocalStorageLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Analysis/SimulationStorageAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/Alignment.h"
#include "llvm/Support/MathExtras.h"

#include <cstddef>
#include <limits>
#include <type_traits>

using namespace mlir;

namespace talos::detail {

namespace {

Value packArgumentReference(OpBuilder &builder, Location location, Value owner,
                            Value payload, uint32_t managed) {
  Type i192 = builder.getIntegerType(192);
  Value packed = arith::ExtUIOp::create(builder, location, i192, owner);
  Value extendedPayload =
      arith::ExtUIOp::create(builder, location, i192, payload);
  Value payloadShift = llvmConstant(builder, location, i192, 64);
  extendedPayload =
      arith::ShLIOp::create(builder, location, extendedPayload, payloadShift);
  packed = arith::OrIOp::create(builder, location, packed, extendedPayload);
  if (managed) {
    APInt tag(192, managed);
    tag <<= 128;
    Value tagValue = arith::ConstantOp::create(
        builder, location, i192, builder.getIntegerAttr(i192, tag));
    packed = arith::OrIOp::create(builder, location, packed, tagValue);
  }
  return packed;
}

struct UnpackedArgumentReference {
  Value owner;
  Value payload;
  Value managed;
};

UnpackedArgumentReference unpackArgumentReference(OpBuilder &builder,
                                                  Location location,
                                                  Value reference) {
  Type i192 = builder.getIntegerType(192);
  Type i64 = builder.getI64Type();
  Value owner = arith::TruncIOp::create(builder, location, i64, reference);
  Value payloadShift = llvmConstant(builder, location, i192, 64);
  Value shiftedPayload =
      arith::ShRUIOp::create(builder, location, reference, payloadShift);
  Value payload =
      arith::TruncIOp::create(builder, location, i64, shiftedPayload);
  Value tagShift = llvmConstant(builder, location, i192, 128);
  Value shiftedTag =
      arith::ShRUIOp::create(builder, location, reference, tagShift);
  Value managed = arith::TruncIOp::create(builder, location,
                                          builder.getI32Type(), shiftedTag);
  return {owner, payload, managed};
}

class VPIFrameBindConversion final
    : public OpConversionPattern<sim::SimVPIFrameBindOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVPIFrameBindOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto id = native::get<native::VpiLocalId>(op);
    if (!id || adaptor.getExecutionContext().size() != 1 ||
        adaptor.getReference().size() != 1)
      return rewriter.notifyMatchFailure(
          op, "missing verified local declaration ID");
    Value context = adaptor.getExecutionContext().front();
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::VpiFrameBind),
            ValueRange{context,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), id.getInt()),
                       adaptor.getReference().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

template <typename Op>
class ArgumentRefFrameLifetimeConversion final
    : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 1)
      return failure();
    Location location = op.getLoc();
    UnpackedArgumentReference reference = unpackArgumentReference(
        rewriter, location, adaptor.getReference().front());
    Value ordinary = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::eq, reference.managed,
        llvmConstant(rewriter, location, rewriter.getI32Type(), 0));
    Block *entry = op->getBlock();
    Block *resume = rewriter.splitBlock(entry, op->getIterator());
    Block *lifetime = rewriter.createBlock(resume);
    rewriter.setInsertionPointToEnd(entry);
    cf::CondBranchOp::create(rewriter, location, ordinary, lifetime, resume);
    rewriter.setInsertionPointToStart(lifetime);
    auto [context, lane] = managedContextAndLane(rewriter, location);
    constexpr NativeRuntimeEntry runtimeEntry =
        std::is_same_v<Op, sim::SimArgumentRefFrameRetainOp>
            ? NativeRuntimeEntry::NativeStateFrameRetain
            : NativeRuntimeEntry::NativeStateFrameRelease;
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(), runtimeEntry),
            ValueRange{context, reference.payload})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    cf::BranchOp::create(rewriter, location, resume);
    rewriter.eraseOp(op);
    return success();
  }
};

class ArgumentRefFromRefConversion final
    : public OpConversionPattern<sim::SimArgumentRefFromRefOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArgumentRefFromRefOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    Value zero = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), 0);
    rewriter.replaceOp(op, packArgumentReference(rewriter, op.getLoc(), zero,
                                                 adaptor.getInput().front(),
                                                 false));
    return success();
  }
};

class ArgumentRefFromManagedConversion final
    : public OpConversionPattern<sim::SimArgumentRefFromManagedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArgumentRefFromManagedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 2)
      return failure();
    rewriter.replaceOp(op, packArgumentReference(rewriter, op.getLoc(),
                                                 adaptor.getInput()[0],
                                                 adaptor.getInput()[1], true));
    return success();
  }
};

class ArgumentRefRetypeConversion final
    : public OpConversionPattern<sim::SimArgumentRefRetypeOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArgumentRefRetypeOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOp(op, adaptor.getInput());
    return success();
  }
};

class ReferencePathIndexConversion final
    : public OpConversionPattern<sim::SimReferencePathIndexOp> {
public:
  ReferencePathIndexConversion(const TypeConverter &converter,
                               MLIRContext *context, uint64_t stateBitCount)
      : OpConversionPattern(converter, context), stateBitCount(stateBitCount) {}
  LogicalResult
  matchAndRewrite(sim::SimReferencePathIndexOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1 || adaptor.getIndex().size() != 1 ||
        adaptor.getOwnerReference().size() > 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    bool watching = !adaptor.getOwnerReference().empty();
    UnpackedArgumentReference ownerReference{
        llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), 0),
        llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), 0),
        llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), 0)};
    Value valueState = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    Value unknownState = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (watching) {
      ownerReference = unpackArgumentReference(
          rewriter, op.getLoc(), adaptor.getOwnerReference().front());
      valueState = detail::createStatePlaneAddress(rewriter, op.getLoc(),
                                                   schedule::StatePlane::Value);
      unknownState = detail::createStatePlaneAddress(
          rewriter, op.getLoc(), schedule::StatePlane::Unknown);
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ReferencePathIndexCreate),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getContainer().front()),
                       adaptor.getIndex().front(),
                       managedObjectPointer(rewriter, op.getLoc(),
                                            ownerReference.owner),
                       ownerReference.payload, ownerReference.managed,
                       valueState, unknownState,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(),
                                    watching ? stateBitCount : 0),
                       output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value path =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), path));
    return success();
  }

private:
  uint64_t stateBitCount;
};

template <typename OptionOp>
class CovergroupOptionReferenceConversion final
    : public OpConversionPattern<OptionOp> {
public:
  CovergroupOptionReferenceConversion(const TypeConverter &converter,
                                      MLIRContext *context,
                                      uint64_t stateBitCount)
      : OpConversionPattern<OptionOp>(converter, context),
        stateBitCount(stateBitCount) {}

  LogicalResult matchAndRewrite(
      OptionOp op,
      typename OpConversionPattern<OptionOp>::OneToNOpAdaptor adaptor,
      ConversionPatternRewriter &rewriter) const override {
    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, location);
    Value zero = llvmConstant(rewriter, location, i64, 0);
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
    Value handle = zero, type = zero, owner = null, payload = zero;
    Value managed = llvmConstant(rewriter, location, rewriter.getI32Type(), 0);
    Value valueState = null, unknownState = null, bitCount = zero;
    if constexpr (std::is_same_v<OptionOp,
                                 sim::SimCovergroupTypeOptionReferenceOp>) {
      auto reference = unpackArgumentReference(rewriter, location,
                                               adaptor.getReference().front());
      type = llvmConstant(rewriter, location, i64, op.getTypeId());
      owner = managedObjectPointer(rewriter, location, reference.owner);
      payload = reference.payload;
      managed = reference.managed;
      valueState = detail::createStatePlaneAddress(rewriter, location,
                                                   schedule::StatePlane::Value);
      unknownState = detail::createStatePlaneAddress(
          rewriter, location, schedule::StatePlane::Unknown);
      bitCount = llvmConstant(rewriter, location, i64, stateBitCount);
    } else {
      handle = adaptor.getHandle().front();
    }
    Value output = entryAlloca(rewriter, location, pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, location, null, output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ReferencePathCovergroupOptionCreate),
            ValueRange{lane, handle, type,
                       llvmConstant(rewriter, location, i64, op.getItem()),
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       adaptor.getMask().front(), adaptor.getIndex().front(),
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    op.getCharacter()),
                       owner, payload, managed, valueState, unknownState,
                       bitCount, output})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    Value path = LLVM::LoadOp::create(rewriter, location, pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, location, path));
    return success();
  }

private:
  uint64_t stateBitCount;
};

class ReferencePathStringCharacterConversion final
    : public OpConversionPattern<sim::SimReferencePathStringCharacterOp> {
public:
  ReferencePathStringCharacterConversion(const TypeConverter &converter,
                                         MLIRContext *context,
                                         uint64_t stateBitCount)
      : OpConversionPattern(converter, context), stateBitCount(stateBitCount) {}

  LogicalResult
  matchAndRewrite(sim::SimReferencePathStringCharacterOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getString().size() != 1 || adaptor.getIndex().size() != 1 ||
        adaptor.getOwnerReference().size() != 1)
      return failure();
    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, location);
    Value output = entryAlloca(rewriter, location, pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, location,
                          LLVM::ZeroOp::create(rewriter, location, pointer),
                          output, 8);
    UnpackedArgumentReference ownerReference = unpackArgumentReference(
        rewriter, location, adaptor.getOwnerReference().front());
    Value valueState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Value);
    Value unknownState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Unknown);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ReferencePathStringCharacterCreate),
            ValueRange{
                lane, adaptor.getString().front(), adaptor.getIndex().front(),
                managedObjectPointer(rewriter, location, ownerReference.owner),
                ownerReference.payload, ownerReference.managed, valueState,
                unknownState,
                llvmConstant(rewriter, location, i64, stateBitCount), output})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    Value path = LLVM::LoadOp::create(rewriter, location, pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, location, path));
    return success();
  }

private:
  uint64_t stateBitCount;
};

template <typename Op>
class ReferencePathAggregateElementConversion final
    : public OpConversionPattern<Op> {
public:
  ReferencePathAggregateElementConversion(const TypeConverter &converter,
                                          MLIRContext *context,
                                          const llvm::DataLayout &dataLayout,
                                          uint64_t stateBitCount)
      : OpConversionPattern<Op>(converter, context), dataLayout(dataLayout),
        stateBitCount(stateBitCount) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getOwnerReference().size() != 1)
      return failure();
    uint64_t ownerWidth, ownerSize;
    bool ownerFourState;
    if constexpr (std::is_same_v<Op, sim::SimReferencePathAggregateSliceOp>) {
      ownerWidth = op.getOwnerBitWidth();
      ownerSize = op.getOwnerPlaneSize();
      ownerFourState = op.getOwnerFourState();
    } else {
      if (adaptor.getIndex().size() != 1)
        return failure();
      Type ownerType = op.getOwnerReference().getType().getElementType();
      llvm::DataLayout local(dataLayout.getStringRepresentation());
      llvm::LLVMContext llvmContext;
      auto storage = analysis::getSimulationStorageProperties(ownerType, local,
                                                              llvmContext);
      auto width = nativeStateWidth(ownerType);
      if (failed(storage) || !width)
        return failure();
      ownerWidth = *width;
      ownerSize = storage->size;
      ownerFourState = storage->fourState;
    }

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, location);
    Value output = entryAlloca(rewriter, location, pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, location,
                          LLVM::ZeroOp::create(rewriter, location, pointer),
                          output, 8);
    UnpackedArgumentReference ownerReference = unpackArgumentReference(
        rewriter, location, adaptor.getOwnerReference().front());
    Value valueState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Value);
    Value unknownState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Unknown);
    Value traceSlots = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (!op.getTraceOffsets().empty())
      traceSlots = LLVM::AddressOfOp::create(
          rewriter, location, pointer,
          "__talos_element_trace_" + std::to_string(op.getTypeId()));
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, location, i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, location, i64, value);
    };
    Value index;
    uint64_t left, right, span;
    if constexpr (std::is_same_v<Op, sim::SimReferencePathAggregateSliceOp>) {
      index = c64(op.getBitOffset());
      left = 0;
      right = ownerWidth - 1;
      span = 1;
    } else {
      index = adaptor.getIndex().front();
      left = op.getLeft();
      right = op.getRight();
      span = op.getElementSpan();
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ReferencePathAggregateElementCreate),
            ValueRange{
                lane,
                managedObjectPointer(rewriter, location, ownerReference.owner),
                ownerReference.payload,
                ownerReference.managed,
                valueState,
                unknownState,
                c64(stateBitCount),
                index,
                c64(left),
                c64(right),
                c64(span),
                c64(ownerWidth),
                c64(ownerSize),
                c32(ownerFourState),
                c64(op.getTypeId()),
                c32(static_cast<uint32_t>(op.getElementKind())),
                c32(static_cast<uint32_t>(op.getElementFlags())),
                c64(op.getValueSize()),
                c64(op.getAlignment()),
                c64(op.getBitWidth()),
                traceSlots,
                c64(op.getTraceOffsets().size()),
                output})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    Value path = LLVM::LoadOp::create(rewriter, location, pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, location, path));
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
  uint64_t stateBitCount;
};

class ReferencePathAssocConversion final
    : public OpConversionPattern<sim::SimReferencePathAssocOp> {
public:
  ReferencePathAssocConversion(const TypeConverter &converter,
                               MLIRContext *context, uint64_t stateBitCount)
      : OpConversionPattern(converter, context), stateBitCount(stateBitCount) {}
  LogicalResult
  matchAndRewrite(sim::SimReferencePathAssocOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1 || adaptor.getKey().empty() ||
        adaptor.getKey().size() > 2 || adaptor.getOwnerReference().size() != 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    Value key = makeNativeAssocKey(rewriter, op.getLoc(),
                                   op.getArray().getType(), adaptor.getKey());
    UnpackedArgumentReference ownerReference = unpackArgumentReference(
        rewriter, op.getLoc(), adaptor.getOwnerReference().front());
    Value valueState = detail::createStatePlaneAddress(
        rewriter, op.getLoc(), schedule::StatePlane::Value);
    Value unknownState = detail::createStatePlaneAddress(
        rewriter, op.getLoc(), schedule::StatePlane::Unknown);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ReferencePathAssocCreate),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getArray().front()),
                       key,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            ownerReference.owner),
                       ownerReference.payload, ownerReference.managed,
                       valueState, unknownState,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), stateBitCount),
                       output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value path =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), path));
    return success();
  }

private:
  uint64_t stateBitCount;
};

class ArgumentRefFromPathConversion final
    : public OpConversionPattern<sim::SimArgumentRefFromPathOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArgumentRefFromPathOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    Value zero = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), 0);
    rewriter.replaceOp(op, packArgumentReference(rewriter, op.getLoc(),
                                                 adaptor.getInput().front(),
                                                 zero, 2));
    return success();
  }
};

class ArgumentRefLoadConversion final
    : public OpConversionPattern<sim::SimArgumentRefLoadOp> {
public:
  ArgumentRefLoadConversion(const TypeConverter &converter,
                            MLIRContext *context,
                            const llvm::DataLayout &dataLayout,
                            uint64_t stateBitCount)
      : OpConversionPattern(converter, context), dataLayout(dataLayout),
        stateBitCount(stateBitCount) {}

  LogicalResult
  matchAndRewrite(sim::SimArgumentRefLoadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 1)
      return failure();
    SmallVector<Type> convertedTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               convertedTypes)) ||
        convertedTypes.empty())
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    std::optional<unsigned> bitWidth =
        nativeStateWidth(op.getResult().getType());
    if (failed(storage) || !bitWidth ||
        convertedTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    UnpackedArgumentReference reference = unpackArgumentReference(
        rewriter, location, adaptor.getReference().front());
    Value context = managedContext(rewriter, location);
    Value valueOut = entryAlloca(rewriter, location, convertedTypes[0], 1,
                                 storage->alignment);
    LLVM::StoreOp::create(
        rewriter, location,
        LLVM::ZeroOp::create(rewriter, location, convertedTypes[0]), valueOut,
        storage->alignment);
    Value unknownOut = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (convertedTypes.size() == 2) {
      unknownOut = entryAlloca(rewriter, location, convertedTypes[1], 1,
                               storage->alignment);
      LLVM::StoreOp::create(
          rewriter, location,
          LLVM::ZeroOp::create(rewriter, location, convertedTypes[1]),
          unknownOut, storage->alignment);
    }
    Value valueState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Value);
    Value unknownState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Unknown);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ArgumentRefLoad),
            ValueRange{
                context, valueState, unknownState,
                llvmConstant(rewriter, location, i64, stateBitCount),
                managedObjectPointer(rewriter, location, reference.owner),
                reference.payload, reference.managed,
                llvmConstant(rewriter, location, i64, *bitWidth),
                llvmConstant(rewriter, location, i64, storage->size),
                llvmConstant(rewriter, location, i32, storage->fourState),
                llvmConstant(
                    rewriter, location, i32,
                    isa<sim::StringType>(op.getResult().getType())
                        ? TALOS_RT_ARGUMENT_VALUE_STRING
                    : sim::isManagedHandleType(op.getResult().getType())
                        ? TALOS_RT_ARGUMENT_VALUE_CLASS
                        : TALOS_RT_ARGUMENT_VALUE_BITS),
                valueOut, unknownOut})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results{LLVM::LoadOp::create(
        rewriter, location, convertedTypes[0], valueOut, storage->alignment)};
    if (convertedTypes.size() == 2)
      results.push_back(LLVM::LoadOp::create(rewriter, location,
                                             convertedTypes[1], unknownOut,
                                             storage->alignment));
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
  uint64_t stateBitCount;
};

class ArgumentRefStoreConversion final
    : public OpConversionPattern<sim::SimArgumentRefStoreOp> {
public:
  ArgumentRefStoreConversion(const TypeConverter &converter,
                             MLIRContext *context,
                             const llvm::DataLayout &dataLayout,
                             uint64_t stateBitCount)
      : OpConversionPattern(converter, context), dataLayout(dataLayout),
        stateBitCount(stateBitCount) {}

  LogicalResult
  matchAndRewrite(sim::SimArgumentRefStoreOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 1 || adaptor.getValue().empty())
      return failure();
    Type valueType = op.getValue().getType();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(valueType, local, llvmContext);
    std::optional<unsigned> bitWidth = nativeStateWidth(valueType);
    if (failed(storage) || !bitWidth ||
        adaptor.getValue().size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    UnpackedArgumentReference reference = unpackArgumentReference(
        rewriter, location, adaptor.getReference().front());
    Value context = managedContext(rewriter, location);
    Value valueState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Value);
    Value unknownState = detail::createStatePlaneAddress(
        rewriter, location, schedule::StatePlane::Unknown);
    SmallVector<Value> commonArguments{
        context,
        valueState,
        unknownState,
        llvmConstant(rewriter, location, i64, stateBitCount),
        managedObjectPointer(rewriter, location, reference.owner),
        reference.payload,
        reference.managed,
        llvmConstant(rewriter, location, i64, *bitWidth),
        llvmConstant(rewriter, location, i64, storage->size),
        llvmConstant(rewriter, location, i32, storage->fourState),
        llvmConstant(rewriter, location, i32,
                     isa<sim::StringType>(valueType)
                         ? TALOS_RT_ARGUMENT_VALUE_STRING
                     : sim::isManagedHandleType(valueType)
                         ? TALOS_RT_ARGUMENT_VALUE_CLASS
                         : TALOS_RT_ARGUMENT_VALUE_BITS)};
    Value valueIn =
        entryAlloca(rewriter, location, adaptor.getValue().front().getType(), 1,
                    storage->alignment);
    LLVM::StoreOp::create(rewriter, location, adaptor.getValue().front(),
                          valueIn, storage->alignment);
    Value unknownIn = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (adaptor.getValue().size() == 2) {
      unknownIn =
          entryAlloca(rewriter, location, adaptor.getValue()[1].getType(), 1,
                      storage->alignment);
      LLVM::StoreOp::create(rewriter, location, adaptor.getValue()[1],
                            unknownIn, storage->alignment);
    }
    // A NaN counts as a change only where this store assigns it (IEEE
    // 1800-2023 6.12, 9.4.2, 11.4.5).
    SmallVector<sim::RealFieldSpan, 4> realSpans;
    if (sim::containsRealType(valueType) &&
        !sim::collectRealFieldSpans(
            valueType, op.getPart().value_or(ArrayRef<int64_t>{}), realSpans))
      return op.emitOpError("cannot compute real-field layout");
    SmallVector<Value> storeArguments(commonArguments);
    auto entry = NativeRuntimeEntry::ArgumentRefStore;
    if (!realSpans.empty()) {
      entry = NativeRuntimeEntry::ArgumentRefStoreReals;
      storeArguments.pop_back();
    }
    storeArguments.push_back(valueIn);
    storeArguments.push_back(unknownIn);
    if (!realSpans.empty()) {
      storeArguments.push_back(emitRealSpanTableGlobal(
          op->getParentOfType<ModuleOp>(), location, realSpans, rewriter));
      storeArguments.push_back(
          llvmConstant(rewriter, location, i32, realSpans.size()));
    }
    if (op.getMask()) {
      Value mask = adaptor.getMask().front();
      Value address = entryAlloca(rewriter, location, mask.getType(), 1,
                                  storage->alignment);
      LLVM::StoreOp::create(rewriter, location, mask, address,
                            storage->alignment);
      storeArguments.push_back(address);
      entry = NativeRuntimeEntry::ArgumentRefStoreMasked;
    }
    Value status = LLVM::CallOp::create(
                       rewriter, location, TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(), entry),
                       storeArguments)
                       .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
  uint64_t stateBitCount;
};

} // namespace

// Whether a property of `type` holds no managed word, as its class's trace
// layout records it. An array holds one exactly when its element does, so a
// long array of handles is not walked at every store.
bool holdsNoManagedWord(Type type) {
  while (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    type = array.getElementType();
  SmallVector<sim::ManagedHandleSlot> managed;
  return sim::getManagedHandleSlots(type, managed) && managed.empty();
}

// A null handle reports the null-handle status the runtime's field
// accessors return (IEEE 1800-2023 8.4). Otherwise the property lies inside
// the object: the handle's static class fixes its offset, and a derived
// class extends that layout. The heap keeps the object in place while its
// lane runs.
Value checkedFieldAddress(ConversionPatternRewriter &rewriter, Location loc,
                          Value object, Value byteOffset) {
  Value missing = LLVM::ICmpOp::create(
      rewriter, loc, LLVM::ICmpPredicate::eq, object,
      LLVM::ZeroOp::create(rewriter, loc, object.getType()));
  Type i32 = rewriter.getI32Type();
  Value nullHandle = llvmConstant(rewriter, loc, i32, TALOS_RT_NULL_HANDLE);
  Value ok = llvmConstant(rewriter, loc, i32, TALOS_RT_OK);
  Value status =
      LLVM::SelectOp::create(rewriter, loc, missing, nullHandle, ok);
  reportManagedStatus(rewriter, loc, Value{}, status);
  return createAddressAt(rewriter, loc, object, byteOffset, 0);
}

Value loadWriteHooks(ConversionPatternRewriter &rewriter, Location location,
                     Value object) {
  Type i32 = rewriter.getI32Type();
  Value address = LLVM::GEPOp::create(
      rewriter, location, LLVM::LLVMPointerType::get(rewriter.getContext()),
      rewriter.getI8Type(), object,
      ArrayRef<LLVM::GEPArg>{TALOS_RT_OBJECT_WRITE_HOOKS_OFFSET});
  Value hooks = LLVM::LoadOp::create(rewriter, location, i32, address,
                                     /*alignment=*/4);
  return LLVM::ICmpOp::create(rewriter, location, LLVM::ICmpPredicate::ne,
                              hooks, llvmConstant(rewriter, location, i32, 0));
}

namespace {

class ManagedLoadConversion final
    : public OpConversionPattern<sim::SimManagedLoadOp> {
public:
  ManagedLoadConversion(const TypeConverter &converter, MLIRContext *context,
                        const llvm::DataLayout &dataLayout,
                        const LocalStorageLowering *locals)
      : OpConversionPattern(converter, context), dataLayout(dataLayout),
        locals(locals) {}

  LogicalResult
  matchAndRewrite(sim::SimManagedLoadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 2)
      return failure();
    SmallVector<Type> convertedTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               convertedTypes)) ||
        convertedTypes.empty())
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    if (failed(storage) ||
        convertedTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Value object =
        managedObjectPointer(rewriter, op.getLoc(), adaptor.getReference()[0]);
    Value baseOffset = adaptor.getReference()[1];
    // Processes run one at a time, so the read needs no lock: the runtime's
    // object lock only orders public calls from foreign threads. Each plane
    // follows the previous one, as the runtime stores them.
    Value address =
        checkedFieldAddress(rewriter, op.getLoc(), object, baseOffset);
    SmallVector<Value> results;
    if (locals && locals->isMemoryValue(op.getResult())) {
      for (unsigned plane = 0;
           plane != analysis::getSimulationPhysicalStorageCount(*storage);
           ++plane) {
        Value source = createAddressAt(rewriter, op.getLoc(), address, Value(),
                                       plane * storage->size);
        if (!locals->canBorrowMemory(op.getResult())) {
          // The property may be written before the value's last use.
          Value snapshot =
              allocatePlaneBuffer(rewriter, op.getLoc(), storage->size,
                                  getLastMemoryUser(op.getResult()));
          LLVM::MemcpyOp::create(rewriter, op.getLoc(), snapshot, source,
                                 llvmConstant(rewriter, op.getLoc(),
                                              rewriter.getI64Type(),
                                              storage->size),
                                 false);
          source = snapshot;
        }
        results.push_back(source);
      }
      rewriter.replaceOpWithMultiple(op, {ValueRange(results)});
      return success();
    }
    for (auto [plane, type] : llvm::enumerate(convertedTypes)) {
      uint64_t offset = plane * storage->size;
      auto align =
          llvm::commonAlignment(llvm::Align(storage->alignment), offset);
      results.push_back(
          loadAt(rewriter, op.getLoc(), address, offset, type, align.value()));
    }
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
  const LocalStorageLowering *locals;
};

class ManagedBitsDynStoreConversion final
    : public OpConversionPattern<sim::SimManagedBitsDynStoreOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimManagedBitsDynStoreOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 2 ||
        adaptor.getReplacement().size() != 1 || adaptor.getLowBit().size() != 1)
      return failure();
    std::optional<unsigned> inputWidth =
        sim::getPackedWidth(op.getReference().getType().getElementType());
    if (!inputWidth)
      return failure();
    auto replacementType = cast<IntegerType>(op.getReplacement().getType());
    auto lowType = cast<IntegerType>(op.getLowBit().getType());
    Value replacement = adaptor.getReplacement().front();
    Value low = adaptor.getLowBit().front();

    Location location = op.getLoc();
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    auto signedConstant = [&](IntegerType type, int64_t value) {
      return arith::ConstantOp::create(
          rewriter, location, type,
          rewriter.getIntegerAttr(type, APInt(type.getWidth(),
                                              static_cast<uint64_t>(value),
                                              /*isSigned=*/true)));
    };
    auto resizeSigned = [&](Value value, unsigned width) -> Value {
      auto type = cast<IntegerType>(value.getType());
      if (type.getWidth() < width)
        return arith::ExtSIOp::create(rewriter, location,
                                      rewriter.getIntegerType(width), value);
      if (type.getWidth() > width)
        return arith::TruncIOp::create(rewriter, location,
                                       rewriter.getIntegerType(width), value);
      return value;
    };
    auto resizeUnsigned = [&](Value value, unsigned width) -> Value {
      auto type = cast<IntegerType>(value.getType());
      if (type.getWidth() < width)
        return arith::ExtUIOp::create(rewriter, location,
                                      rewriter.getIntegerType(width), value);
      if (type.getWidth() > width)
        return arith::TruncIOp::create(rewriter, location,
                                       rewriter.getIntegerType(width), value);
      return value;
    };
    if (lowType.getWidth() == std::numeric_limits<unsigned>::max())
      return failure();
    unsigned boundBits = std::max(
        2u, llvm::Log2_64_Ceil(static_cast<uint64_t>(std::max(
                                   *inputWidth, replacementType.getWidth())) +
                               1) +
                2);
    unsigned checkWidth = std::max(lowType.getWidth() + 1, boundBits);
    Value checkedLow = resizeSigned(low, checkWidth);
    auto checkType = cast<IntegerType>(checkedLow.getType());
    Value atLeastPartial = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::sge, checkedLow,
        signedConstant(checkType,
                       -static_cast<int64_t>(replacementType.getWidth() - 1)));
    Value belowField = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::slt, checkedLow,
        signedConstant(checkType, *inputWidth));
    Value valid =
        arith::AndIOp::create(rewriter, location, atLeastPartial, belowField);

    Value lowI64 = resizeSigned(checkedLow, 64);
    Value replacementI64 = resizeUnsigned(replacement, 64);
    Value validI32 = arith::ExtUIOp::create(rewriter, location, i32, valid);
    Value object = managedObjectPointer(rewriter, location,
                                        adaptor.getReference().front());
    Value context = managedContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ObjectBitsInsert),
            ValueRange{object, adaptor.getReference()[1],
                       llvmConstant(rewriter, location, i64, *inputWidth),
                       lowI64, validI32, replacementI64,
                       llvmConstant(rewriter, location, i32,
                                    replacementType.getWidth())})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);

    rewriter.eraseOp(op);
    return success();
  }
};

class ManagedStoreConversion final
    : public OpConversionPattern<sim::SimManagedStoreOp> {
public:
  ManagedStoreConversion(const TypeConverter &converter, MLIRContext *context,
                         const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimManagedStoreOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getReference().size() != 2 || adaptor.getValue().empty())
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getValue().getType(), local,
                                                 llvmContext);
    if (failed(storage) ||
        adaptor.getValue().size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();
    Location location = op.getLoc();
    Type i64 = rewriter.getI64Type();
    Value object =
        managedObjectPointer(rewriter, location, adaptor.getReference()[0]);
    Value baseOffset = adaptor.getReference()[1];
    // A plane is an integer, or the address of a wide aggregate's bytes.
    auto storePlane = [&](Value address, unsigned plane, Value value) {
      uint64_t offset = plane * storage->size;
      if (isa<LLVM::LLVMPointerType>(value.getType())) {
        Value target =
            createAddressAt(rewriter, location, address, Value(), offset);
        Value size = llvmConstant(rewriter, location, i64, storage->size);
        LLVM::MemcpyOp::create(rewriter, location, target, value, size, false);
        return;
      }
      storeAt(rewriter, location, address, offset, value,
              llvm::commonAlignment(llvm::Align(storage->alignment), offset)
                  .value());
    };
    if (native::has<native::PrivateClassField>(op)) {
      Value address =
          checkedFieldAddress(rewriter, location, object, baseOffset);
      for (auto [plane, value] : llvm::enumerate(adaptor.getValue()))
        storePlane(address, plane, value);
      rewriter.eraseOp(op);
      return success();
    }
    // The runtime validates a stored handle, honors an active override and
    // notifies the object's watchers. Before a watch or an override first
    // needs the object's writes, it sets the word at
    // TALOS_RT_OBJECT_WRITE_HOOKS_OFFSET for good. Until then a property that
    // holds no managed word needs none of that, and is stored in place.
    Block *resume = nullptr;
    SmallVector<sim::RealFieldSpan, 4> realSpans;
    if (sim::containsRealType(op.getValue().getType()) &&
        !sim::collectRealFieldSpans(op.getValue().getType(), realSpans))
      return failure();
    if (holdsNoManagedWord(op.getValue().getType())) {
      Value address =
          checkedFieldAddress(rewriter, location, object, baseOffset);
      Value hooked = loadWriteHooks(rewriter, location, object);
      Block *head = rewriter.getInsertionBlock();
      resume = rewriter.splitBlock(head, Block::iterator(op));
      Block *direct = rewriter.createBlock(resume);
      Block *write = rewriter.createBlock(resume);
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, location, hooked, write, direct);
      rewriter.setInsertionPointToStart(direct);
      for (auto [plane, value] : llvm::enumerate(adaptor.getValue()))
        storePlane(address, plane, value);
      cf::BranchOp::create(rewriter, location, resume);
      rewriter.setInsertionPointToStart(write);
    } else if (realSpans.empty() &&
               llvm::all_of(adaptor.getValue(), [](Value value) {
                 auto integer = dyn_cast<IntegerType>(value.getType());
                 return integer && integer.getWidth() <= 128;
               })) {
      // A store that leaves every plane's bits as they are changes no value,
      // so it wakes no event control (IEEE 1800-2023 9.4.2) and skips the
      // runtime. Planes wider than 128 bits are compared by the runtime,
      // which keeps wider integers out of the generated code.
      Value address =
          checkedFieldAddress(rewriter, location, object, baseOffset);
      Value unchanged;
      for (auto [plane, value] : llvm::enumerate(adaptor.getValue())) {
        uint64_t offset = plane * storage->size;
        Value old = loadAt(
            rewriter, location, address, offset, value.getType(),
            llvm::commonAlignment(llvm::Align(storage->alignment), offset)
                .value());
        Value same = LLVM::ICmpOp::create(rewriter, location,
                                          LLVM::ICmpPredicate::eq, old, value);
        unchanged =
            unchanged ? LLVM::AndOp::create(rewriter, location, unchanged, same)
                            .getResult()
                      : same;
      }
      Block *head = rewriter.getInsertionBlock();
      resume = rewriter.splitBlock(head, Block::iterator(op));
      Block *write = rewriter.createBlock(resume);
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, location, unchanged, resume, write);
      rewriter.setInsertionPointToStart(write);
    }
    Value context = managedContext(rewriter, op.getLoc());
    SmallVector<Value> inputs;
    for (Value value : adaptor.getValue()) {
      if (isa<LLVM::LLVMPointerType>(value.getType())) {
        inputs.push_back(value);
        continue;
      }
      Value input = entryAlloca(rewriter, op.getLoc(), value.getType(), 1,
                                storage->alignment);
      LLVM::StoreOp::create(rewriter, op.getLoc(), value, input,
                            storage->alignment);
      inputs.push_back(input);
    }
    SmallVector<Value> arguments{
        object, baseOffset, inputs.front(),
        llvmConstant(rewriter, op.getLoc(), i64, storage->size)};
    StringRef callee = getNativeRuntimeSymbol(NativeRuntimeEntry::ObjectWrite);
    if (!realSpans.empty()) {
      callee = getNativeRuntimeSymbol(NativeRuntimeEntry::ObjectWriteReal);
      Value unknown = inputs.size() == 2
                          ? inputs[1]
                          : LLVM::ZeroOp::create(rewriter, location,
                                                 LLVM::LLVMPointerType::get(
                                                     rewriter.getContext()));
      arguments.insert(arguments.end() - 1, unknown);
      Value table = emitRealSpanTableGlobal(op->getParentOfType<ModuleOp>(),
                                            location, realSpans, rewriter);
      arguments.push_back(table);
      arguments.push_back(llvmConstant(
          rewriter, location, rewriter.getI32Type(), realSpans.size()));
    } else if (inputs.size() == 2) {
      callee = getNativeRuntimeSymbol(NativeRuntimeEntry::ObjectWritePlanes);
      arguments.insert(arguments.end() - 1, inputs[1]);
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), callee), arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    if (resume) {
      cf::BranchOp::create(rewriter, location, resume);
      rewriter.setInsertionPointToStart(resume);
    }
    rewriter.eraseOp(op);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

template <typename EnqueueOp>
class ManagedNBAConversion final : public OpConversionPattern<EnqueueOp> {
public:
  using OneToNOpAdaptor =
      typename OpConversionPattern<EnqueueOp>::OneToNOpAdaptor;

  ManagedNBAConversion(const TypeConverter &converter, MLIRContext *context,
                       const llvm::DataLayout &dataLayout)
      : OpConversionPattern<EnqueueOp>(converter, context),
        dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(EnqueueOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    // A reference-path destination names its element without a field offset.
    bool path = isa<sim::ReferencePathType>(op.getDestination().getType());
    if (adaptor.getDestination().size() != (path ? 1u : 2u) ||
        adaptor.getValue().empty())
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getValue().getType(), local,
                                                 llvmContext);
    if (failed(storage) ||
        adaptor.getValue().size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i64 = rewriter.getI64Type();
    auto savePlane = [&](Value value, uint32_t alignment) {
      return getPlaneAddress(rewriter, location, op.getValue().getType(), value,
                             alignment);
    };

    Value value;
    if (isa<sim::ClassHandleType>(op.getValue().getType()))
      value = savePlane(
          managedObjectPointer(rewriter, location, adaptor.getValue().front()),
          storage->alignment);
    else
      value = savePlane(adaptor.getValue().front(), storage->alignment);
    Value unknown = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (storage->fourState)
      unknown = savePlane(adaptor.getValue()[1], storage->alignment);
    Value delay = adaptor.getDelay().empty()
                      ? llvmConstant(rewriter, location, i64, 0)
                      : adaptor.getDelay().front();
    Value context = managedContext(rewriter, location);
    Value object =
        managedObjectPointer(rewriter, location, adaptor.getDestination()[0]);
    Value offset = path ? llvmConstant(rewriter, location, i64, UINT64_MAX)
                        : adaptor.getDestination()[1];
    Value size = llvmConstant(rewriter, location, i64, storage->size);
    if constexpr (!std::is_same_v<EnqueueOp,
                                  sim::SimManagedNBAEnqueueMaskedOp>) {
      SmallVector<sim::RealFieldSpan, 4> realSpans;
      if (sim::containsRealType(op.getValue().getType()) &&
          !sim::collectRealFieldSpans(op.getValue().getType(), realSpans))
        return failure();
      if (!realSpans.empty()) {
        Value spanTable = emitRealSpanTableGlobal(
            op.getOperation()->template getParentOfType<ModuleOp>(), location,
            realSpans, rewriter);
        Value status =
            LLVM::CallOp::create(
                rewriter, location, TypeRange{rewriter.getI32Type()},
                getNativeRuntimeCallee(
                    rewriter.getContext(),
                    NativeRuntimeEntry::SchedulerManagedRealNba),
                ValueRange{
                    context, object, offset, value, unknown, size, delay,
                    spanTable,
                    llvmConstant(rewriter, location, rewriter.getI32Type(),
                                 static_cast<uint32_t>(realSpans.size()))})
                .getResult();
        reportManagedStatus(rewriter, location, context, status);
        rewriter.eraseOp(op);
        return success();
      }
    }
    SmallVector<Value, 8> operands{context, object, offset, value, unknown};
    StringRef callee =
        getNativeRuntimeSymbol(NativeRuntimeEntry::SchedulerManagedNba);
    // A partial update carries the value plane of its mask.
    if constexpr (std::is_same_v<EnqueueOp,
                                 sim::SimManagedNBAEnqueueMaskedOp>) {
      if (adaptor.getMask().empty())
        return failure();
      operands.push_back(
          savePlane(adaptor.getMask().front(), storage->alignment));
      callee =
          getNativeRuntimeSymbol(NativeRuntimeEntry::SchedulerManagedNbaMasked);
    }
    operands.append({size, delay});
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), callee), operands)
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class ContainerEpochConversion final
    : public OpConversionPattern<sim::SimContainerEpochOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerEpochOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (op.use_empty()) {
      rewriter.eraseOp(op);
      return success();
    }
    Location location = op.getLoc();
    Value container = managedObjectPointer(rewriter, location,
                                           adaptor.getContainer().front());
    Value epoch =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI64Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerEpoch),
            ValueRange{container})
            .getResult();
    rewriter.replaceOp(op, epoch);
    return success();
  }
};

class ContainerNotifyOwnerConversion final
    : public OpConversionPattern<sim::SimContainerNotifyOwnerOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerNotifyOwnerOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (native::has<native::PrivateQueue>(op)) {
      rewriter.eraseOp(op);
      return success();
    }
    if (adaptor.getPreviousEpoch().size() != 1)
      return failure();
    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Value owner;
    Value payload;
    Value managed;
    if (isa<sim::RefType>(op.getReference().getType())) {
      if (adaptor.getReference().size() != 1)
        return failure();
      owner = LLVM::ZeroOp::create(rewriter, location, pointer);
      payload = adaptor.getReference().front();
      managed = llvmConstant(rewriter, location, i32, 0);
    } else if (isa<sim::ManagedRefType>(op.getReference().getType())) {
      if (adaptor.getReference().size() != 2)
        return failure();
      owner =
          managedObjectPointer(rewriter, location, adaptor.getReference()[0]);
      payload = adaptor.getReference()[1];
      managed = llvmConstant(rewriter, location, i32, 1);
    } else if (isa<sim::ArgumentRefType>(op.getReference().getType())) {
      if (adaptor.getReference().size() != 1)
        return failure();
      UnpackedArgumentReference unpacked = unpackArgumentReference(
          rewriter, location, adaptor.getReference().front());
      owner = managedObjectPointer(rewriter, location, unpacked.owner);
      payload = unpacked.payload;
      managed = unpacked.managed;
    } else {
      return failure();
    }
    Value context = managedContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerNotifyOwner),
            ValueRange{context,
                       managedObjectPointer(rewriter, location,
                                            adaptor.getContainer().front()),
                       adaptor.getPreviousEpoch().front(), owner, payload,
                       managed})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

} // namespace

void populateManagedReferenceToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const llvm::DataLayout &dataLayout, uint64_t stateBitCount,
    const LocalStorageLowering *locals) {
  MLIRContext *context = patterns.getContext();
  patterns.add<VPIFrameBindConversion>(converter, context);
  patterns.add<ArgumentRefFromRefConversion, ArgumentRefFromManagedConversion,
               ArgumentRefRetypeConversion, ArgumentRefFromPathConversion>(
      converter, context);
  patterns.add<ReferencePathIndexConversion, ReferencePathAssocConversion>(
      converter, context, stateBitCount);
  patterns.add<ReferencePathStringCharacterConversion>(converter, context,
                                                       stateBitCount);
  patterns.add<
      CovergroupOptionReferenceConversion<sim::SimCovergroupOptionReferenceOp>,
      CovergroupOptionReferenceConversion<
          sim::SimCovergroupTypeOptionReferenceOp>>(converter, context,
                                                    stateBitCount);
  patterns.add<ReferencePathAggregateElementConversion<
                   sim::SimReferencePathAggregateElementOp>,
               ReferencePathAggregateElementConversion<
                   sim::SimReferencePathAggregateSliceOp>>(
      converter, context, dataLayout, stateBitCount);
  patterns.add<
      ArgumentRefFrameLifetimeConversion<sim::SimArgumentRefFrameRetainOp>,
      ArgumentRefFrameLifetimeConversion<sim::SimArgumentRefFrameReleaseOp>>(
      converter, context);
  patterns.add<ArgumentRefLoadConversion, ArgumentRefStoreConversion>(
      converter, context, dataLayout, stateBitCount);
  patterns.add<ContainerEpochConversion, ContainerNotifyOwnerConversion>(
      converter, context);
  patterns.add<ManagedBitsDynStoreConversion>(converter, context);
  patterns.add<ManagedLoadConversion>(converter, context, dataLayout, locals);
  populateManagedElementAccessPatterns(patterns, converter, dataLayout, locals);
  patterns.add<ManagedStoreConversion,
               ManagedNBAConversion<sim::SimManagedNBAEnqueueOp>,
               ManagedNBAConversion<sim::SimManagedNBAEnqueueMaskedOp>,
               ManagedNBAConversion<sim::SimReferencePathNBAEnqueueOp>>(
      converter, context, dataLayout);
}

} // namespace talos::detail
