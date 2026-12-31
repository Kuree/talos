//===- SimulationManagedCoverageLowering.cpp - Covergroup patterns ---===//

#include "NativeStateAccess.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "llvm/ADT/BitVector.h"

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/IR/DataLayout.h"

#include <type_traits>

using namespace mlir;

namespace talos::detail {

namespace {

class CovergroupCastConversion final
    : public OpConversionPattern<sim::SimCovergroupCastOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupCastOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    rewriter.replaceOp(op, adaptor.getInput());
    return success();
  }
};

class CovergroupEqualConversion final
    : public OpConversionPattern<sim::SimCovergroupEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupEqualOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLhs().size() != 1 || adaptor.getRhs().size() != 1)
      return failure();
    rewriter.replaceOpWithNewOp<LLVM::ICmpOp>(op, LLVM::ICmpPredicate::eq,
                                              adaptor.getLhs().front(),
                                              adaptor.getRhs().front());
    return success();
  }
};

struct FunctionalValueLayout {
  uint64_t pointerSize = 0;
  uint64_t unknown = 0;
  uint64_t owner = 0;
  uint64_t payload = 0;
  uint64_t kind = 0;
  uint64_t argumentRefKind = 0;
  uint64_t size = 0;
};

FunctionalValueLayout
getFunctionalValueLayout(const llvm::DataLayout &dataLayout) {
  FunctionalValueLayout layout;
  layout.pointerSize = dataLayout.getPointerSize();
  layout.unknown = 24 + layout.pointerSize;
  layout.owner = layout.unknown + layout.pointerSize;
  layout.payload = (layout.owner + layout.pointerSize + 7) & ~uint64_t{7};
  layout.kind = layout.payload + 8;
  layout.argumentRefKind = layout.kind + 4;
  layout.size = (layout.argumentRefKind + 4 + 7) & ~uint64_t{7};
  return layout;
}

void storeCoverageWord(ConversionPatternRewriter &rewriter, Location location,
                       Value base, uint64_t offset, Value value,
                       unsigned alignment = 8) {
  LLVM::StoreOp::create(rewriter, location, value,
                        byteGEP(rewriter, location, base, offset), alignment);
}

LogicalResult emitCoverageValueDescriptor(ConversionPatternRewriter &rewriter,
                                          Location location, Value descriptor,
                                          Type sourceType, ValueRange converted,
                                          uint64_t id,
                                          const FunctionalValueLayout &layout) {
  Type i32 = rewriter.getI32Type();
  Type i64 = rewriter.getI64Type();
  Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
  Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
  Value valuePointer = null, unknownPointer = null, ownerPointer = null;
  Value payload = llvmConstant(rewriter, location, i64, 0);
  Value referenceKind = llvmConstant(rewriter, location, i32, 0);
  uint64_t width = 0, size = 0, kind = 0;
  if (auto argumentRef = dyn_cast<sim::ArgumentRefType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(192))
      return failure();
    std::optional<unsigned> packedWidth =
        sim::getPackedWidth(argumentRef.getElementType());
    Type element = argumentRef.getElementType();
    if (element.isF32())
      packedWidth = 32;
    if (element.isF64() ||
        isa<sim::StringType, sim::DynamicArrayType, sim::QueueType,
            sim::AssocArrayType, sim::ClassHandleType, sim::ChandleType,
            sim::EventType, sim::CovergroupHandleType, sim::ProcessType,
            sim::VirtualInterfaceType, sim::SemaphoreType, sim::MailboxType>(
            element))
      packedWidth = 64;
    if (!packedWidth && sim::isAggregateType(element)) {
      auto span = sim::getProvenanceSpan(element);
      if (span && *span <= UINT32_MAX)
        packedWidth = static_cast<unsigned>(*span);
    }
    if (!packedWidth)
      return failure();
    width = *packedWidth;
    size = (width + 7) / 8;
    kind = TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF;
    Value packed = converted.front();
    Value ownerWord = LLVM::TruncOp::create(rewriter, location, i64, packed);
    ownerPointer = managedObjectPointer(rewriter, location, ownerWord);
    Value shiftedPayload = LLVM::LShrOp::create(
        rewriter, location, packed,
        llvmConstant(rewriter, location, packed.getType(), 64));
    payload = LLVM::TruncOp::create(rewriter, location, i64, shiftedPayload);
    Value shiftedTag = LLVM::LShrOp::create(
        rewriter, location, packed,
        llvmConstant(rewriter, location, packed.getType(), 128));
    referenceKind = LLVM::TruncOp::create(rewriter, location, i32, shiftedTag);
  } else if (isa<sim::SemaphoreType, sim::MailboxType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = isa<sim::MailboxType>(sourceType)
               ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
               : TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE;
    ownerPointer = managedObjectPointer(rewriter, location, converted.front());
  } else if (isa<sim::VirtualInterfaceType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE;
    payload = converted.front();
  } else if (isa<sim::ProcessType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_PROCESS;
    payload = converted.front();
  } else if (isa<sim::CovergroupHandleType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP;
    payload = converted.front();
  } else if (isa<sim::EventType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_EVENT;
    payload = converted.front();
  } else if (isa<sim::ChandleType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_CHANDLE;
    payload = converted.front();
  } else if (isa<sim::ClassHandleType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE;
    ownerPointer = managedObjectPointer(rewriter, location, converted.front());
  } else if (isa<sim::ReferencePathType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE;
    ownerPointer = managedObjectPointer(rewriter, location, converted.front());
  } else if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
                 sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER;
    ownerPointer = managedObjectPointer(rewriter, location, converted.front());
  } else if (isa<sim::StringType>(sourceType)) {
    if (converted.size() != 1 || !converted.front().getType().isInteger(64))
      return failure();
    kind = TALOS_RT_FUNCTIONAL_VALUE_STRING;
    payload = converted.front();
  } else if (isa<Float32Type, Float64Type>(sourceType)) {
    if (converted.size() != 1)
      return failure();
    width = cast<FloatType>(sourceType).getWidth();
    size = width / 8;
    kind = sourceType.isF32() ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
                              : TALOS_RT_FUNCTIONAL_VALUE_REAL;
    valuePointer =
        entryAlloca(rewriter, location, converted.front().getType(), 1, 8);
    LLVM::StoreOp::create(rewriter, location, converted.front(), valuePointer,
                          8);
  } else {
    std::optional<unsigned> packedWidth = sim::getPackedWidth(sourceType);
    if (!packedWidth || converted.empty() || converted.size() > 2)
      return failure();
    width = *packedWidth;
    size = (width + 7) / 8;
    kind = converted.size() == 2 ? TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                                 : TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL;
    valuePointer =
        entryAlloca(rewriter, location, converted.front().getType(), 1, 8);
    LLVM::StoreOp::create(rewriter, location, converted.front(), valuePointer,
                          8);
    if (converted.size() == 2) {
      unknownPointer =
          entryAlloca(rewriter, location, converted[1].getType(), 1, 8);
      LLVM::StoreOp::create(rewriter, location, converted[1], unknownPointer,
                            8);
    }
  }
  storeCoverageWord(rewriter, location, descriptor, 0,
                    llvmConstant(rewriter, location, i64, id));
  storeCoverageWord(rewriter, location, descriptor, 8,
                    llvmConstant(rewriter, location, i64, width));
  storeCoverageWord(rewriter, location, descriptor, 16,
                    llvmConstant(rewriter, location, i64, size));
  storeCoverageWord(rewriter, location, descriptor, 24, valuePointer);
  storeCoverageWord(rewriter, location, descriptor, layout.unknown,
                    unknownPointer, layout.pointerSize);
  storeCoverageWord(rewriter, location, descriptor, layout.owner, ownerPointer,
                    layout.pointerSize);
  storeCoverageWord(rewriter, location, descriptor, layout.payload, payload);
  storeCoverageWord(rewriter, location, descriptor, layout.kind,
                    llvmConstant(rewriter, location, i32, kind), 4);
  storeCoverageWord(rewriter, location, descriptor, layout.argumentRefKind,
                    referenceKind, 4);
  return success();
}

class CoveragePointHitConversion final
    : public OpConversionPattern<sim::SimCoveragePointHitOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCoveragePointHitOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getEnabled().size() != 1)
      return failure();
    Value context = managedContext(rewriter, op.getLoc());
    Value enabled =
        LLVM::ZExtOp::create(rewriter, op.getLoc(), rewriter.getI32Type(),
                             adaptor.getEnabled().front());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CoveragePointHit),
            ValueRange{context,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getPoint()),
                       enabled})
            .getResult();
    // Generated eval bodies are admitted only after the point index has been
    // verified against the module inventory, and the context is their first
    // ABI capture. The runtime operation is therefore a nonfailing relaxed
    // atomic increment. Avoid introducing a scheduler-failure edge into the
    // otherwise closed hot body; ordinary coroutine code keeps the defensive
    // status check below.
    auto function = op->getParentOfType<sim::SimFuncOp>();
    if (!function ||
        !::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
            function))
      reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

template <typename Op>
class CoverageControlConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getControl().size() != 1 || adaptor.getMetric().size() != 1 ||
        adaptor.getScope().size() != 1)
      return failure();
    constexpr bool isDefinition =
        std::is_same_v<Op, sim::SimCoverageControlDefinitionOp>;
    if constexpr (isDefinition)
      if (adaptor.getDefinition().size() != 1)
        return failure();

    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value context = managedContext(rewriter, op.getLoc());
    SmallVector<Value> arguments{context, adaptor.getControl().front(),
                                 adaptor.getMetric().front(),
                                 adaptor.getScope().front()};
    StringRef symbol;
    if constexpr (isDefinition) {
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageControlDefinition);
      arguments.push_back(adaptor.getDefinition().front());
    } else {
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageControlInstance);
      arguments.push_back(llvmConstant(rewriter, op.getLoc(),
                                       rewriter.getI64Type(),
                                       op.getCoverageScopeId()));
    }
    arguments.push_back(output);
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), symbol),
                             arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    return success();
  }
};

template <typename Op>
class CoverageQueryConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMetric().size() != 1 || adaptor.getScope().size() != 1)
      return failure();
    constexpr bool isDefinition =
        std::is_same_v<Op, sim::SimCoverageQueryDefinitionOp>;
    if constexpr (isDefinition)
      if (adaptor.getDefinition().size() != 1)
        return failure();

    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value context = managedContext(rewriter, op.getLoc());
    SmallVector<Value> arguments{context, adaptor.getMetric().front(),
                                 adaptor.getScope().front()};
    StringRef symbol;
    if constexpr (isDefinition) {
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageQueryDefinition);
      arguments.push_back(adaptor.getDefinition().front());
    } else {
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageQueryInstance);
      arguments.push_back(llvmConstant(rewriter, op.getLoc(),
                                       rewriter.getI64Type(),
                                       op.getCoverageScopeId()));
    }
    arguments.push_back(
        llvmConstant(rewriter, op.getLoc(), i32, op.getMaximum() ? 1 : 0));
    arguments.push_back(output);
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), symbol),
                             arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    return success();
  }
};

template <typename Op>
class CoverageDatabaseConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMetric().size() != 1 || adaptor.getName().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value context = managedContext(rewriter, op.getLoc());
    StringRef symbol =
        std::is_same_v<Op, sim::SimCoverageSaveOp>
            ? getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageDatabaseSave)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::CoverageDatabaseMerge);
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), symbol),
                             ValueRange{context, adaptor.getMetric().front(),
                                        adaptor.getName().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    return success();
  }
};

class FunctionalCoverageGetConversion final
    : public OpConversionPattern<sim::SimFunctionalCoverageGetOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimFunctionalCoverageGetOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type f64 = rewriter.getF64Type();
    Value output = entryAlloca(rewriter, op.getLoc(), f64, 1, 8);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::FunctionalCoverageGet),
            ValueRange{context, output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), f64, output, 8));
    return success();
  }
};

template <typename Op>
class FunctionalCoverageDatabaseConversion final
    : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getName().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    StringRef symbol;
    if constexpr (std::is_same_v<Op, sim::SimFunctionalCoverageSetDbNameOp>)
      symbol = getNativeRuntimeSymbol(
          NativeRuntimeEntry::FunctionalCoverageSetDbName);
    else
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::FunctionalCoverageLoadDb);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
                       SymbolRefAttr::get(rewriter.getContext(), symbol),
                       ValueRange{context, adaptor.getName().front()})
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupNullConversion final
    : public OpConversionPattern<sim::SimCovergroupNullOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupNullOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOp(
        op, LLVM::ZeroOp::create(rewriter, op.getLoc(), rewriter.getI64Type()));
    return success();
  }
};

class CovergroupPrepareConversion final
    : public OpConversionPattern<sim::SimCovergroupPrepareOp> {
public:
  CovergroupPrepareConversion(
      TypeConverter &converter, MLIRContext *context,
      FunctionalValueLayout layout,
      const DenseMap<Operation *, IntegerAttr> &schemaTypes)
      : OpConversionPattern(converter, context), layout(layout),
        schemaTypes(schemaTypes) {}
  LogicalResult
  matchAndRewrite(sim::SimCovergroupPrepareOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto schemaType = schemaTypes.lookup(op);
    if (!schemaType)
      return op.emitOpError("covergroup has no prepared schema type");
    if (adaptor.getPayloads().size() != op.getPayloads().size())
      return failure();
    uint64_t count = op.getExpressionIds().size();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value expressions =
        count ? entryAlloca(rewriter, op.getLoc(), rewriter.getI8Type(),
                            count * layout.size, 8)
              : LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    for (uint64_t index = 0; index != count; ++index)
      if (failed(emitCoverageValueDescriptor(
              rewriter, op.getLoc(),
              byteGEP(rewriter, op.getLoc(), expressions, index * layout.size),
              op.getPayloads()[index].getType(), adaptor.getPayloads()[index],
              static_cast<uint64_t>(op.getExpressionIds()[index]), layout)))
        return failure();
    Value output = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          output, 8);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupPrepare),
            ValueRange{context,
                       llvmConstant(rewriter, op.getLoc(), i64,
                                    schemaType.getValue().getZExtValue()),
                       expressions,
                       llvmConstant(rewriter, op.getLoc(), i64, count), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i64, output, 8));
    return success();
  }

private:
  FunctionalValueLayout layout;
  const DenseMap<Operation *, IntegerAttr> &schemaTypes;
};

class CovergroupCandidatesConversion final
    : public OpConversionPattern<sim::SimCovergroupCandidatesOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupCandidatesOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupCandidates),
            ValueRange{context, adaptor.getToken().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getSelector()),
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getQueue().front()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(), op.getMaximum())})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupBindWithConversion final
    : public OpConversionPattern<sim::SimCovergroupBindWithOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupBindWithOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupBindWith),
            ValueRange{context, adaptor.getToken().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getSelector()),
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getQueue().front())})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupReleasePreparationConversion final
    : public OpConversionPattern<sim::SimCovergroupReleasePreparationOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupReleasePreparationOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
                       getNativeRuntimeCallee(
                           rewriter.getContext(),
                           NativeRuntimeEntry::CovergroupReleasePreparation),
                       ValueRange{context, adaptor.getToken().front()})
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupCreateConversion final
    : public OpConversionPattern<sim::SimCovergroupCreateOp> {
public:
  CovergroupCreateConversion(
      TypeConverter &converter, MLIRContext *context,
      FunctionalValueLayout layout,
      const DenseMap<Operation *, IntegerAttr> &schemaTypes)
      : OpConversionPattern(converter, context), layout(layout),
        schemaTypes(schemaTypes) {}
  LogicalResult
  matchAndRewrite(sim::SimCovergroupCreateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto schemaType = schemaTypes.lookup(op);
    if (!schemaType)
      return op.emitOpError("covergroup has no prepared schema type");
    if (adaptor.getPayloads().size() != op.getPayloads().size())
      return failure();
    uint64_t formalCount = op.getArgumentCount();
    uint64_t expressionCount = op.getExpressionIds().size();
    Type i8 = rewriter.getI8Type();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value null = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    Value formals = formalCount ? entryAlloca(rewriter, op.getLoc(), i8,
                                              formalCount * layout.size, 8)
                                : null;
    Value expressions = expressionCount
                            ? entryAlloca(rewriter, op.getLoc(), i8,
                                          expressionCount * layout.size, 8)
                            : null;
    for (uint64_t index = 0; index != formalCount; ++index)
      if (failed(emitCoverageValueDescriptor(
              rewriter, op.getLoc(),
              byteGEP(rewriter, op.getLoc(), formals, index * layout.size),
              op.getPayloads()[index].getType(), adaptor.getPayloads()[index],
              static_cast<uint64_t>(op.getFormalIds()[index]), layout)))
        return failure();
    for (uint64_t index = 0; index != expressionCount; ++index) {
      uint64_t payloadIndex = formalCount + index;
      if (failed(emitCoverageValueDescriptor(
              rewriter, op.getLoc(),
              byteGEP(rewriter, op.getLoc(), expressions, index * layout.size),
              op.getPayloads()[payloadIndex].getType(),
              adaptor.getPayloads()[payloadIndex],
              static_cast<uint64_t>(op.getExpressionIds()[index]), layout)))
        return failure();
    }
    Value output = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupCreate),
            ValueRange{
                context,
                llvmConstant(rewriter, op.getLoc(), i64,
                             schemaType.getValue().getZExtValue()),
                formals, llvmConstant(rewriter, op.getLoc(), i64, formalCount),
                expressions,
                llvmConstant(rewriter, op.getLoc(), i64, expressionCount),
                output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i64, output, 8));
    return success();
  }

private:
  FunctionalValueLayout layout;
  const DenseMap<Operation *, IntegerAttr> &schemaTypes;
};

template <typename Op, bool Enabled>
class CovergroupControlConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupSetEnabled),
            ValueRange{context, adaptor.getHandle().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(), Enabled)})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupEnabledConversion final
    : public OpConversionPattern<sim::SimCovergroupSampleEnabledOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSampleEnabledOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupSampleEnabled),
            ValueRange{context, adaptor.getHandle().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value enabled = LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4);
    rewriter.replaceOp(op,
                       LLVM::TruncOp::create(rewriter, op.getLoc(),
                                             rewriter.getI1Type(), enabled));
    return success();
  }
};

FailureOr<Value>
serializeCovergroupSamplerCaptures(Operation *operation,
                                   Operation::operand_range captures,
                                   ConversionPatternRewriter &rewriter) {
  if (captures.size() > UINT32_MAX)
    return operation->emitError(
        "sampler observer capture count exceeds v1 ABI");

  Location location = operation->getLoc();
  Type i8 = rewriter.getI8Type();
  Type i64 = rewriter.getI64Type();
  Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
  Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
  constexpr uint64_t captureSize = sizeof(talos_rt_computed_capture_v1);
  static_assert(captureSize % sizeof(uint64_t) == 0);
  Value records =
      captures.empty()
          ? null
          : entryAlloca(rewriter, location, i8, captures.size() * captureSize,
                        alignof(talos_rt_computed_capture_v1));

  for (auto [index, capture] : llvm::enumerate(captures)) {
    Value record = byteGEP(rewriter, location, records, index * captureSize);
    auto integer = dyn_cast<IntegerType>(capture.getType());
    if (!integer || (integer.getWidth() != 64 && integer.getWidth() != 192))
      return operation->emitError(
          "sampler capture is neither a stable handle nor argument ref");
    LLVM::StoreOp::create(rewriter, location, capture, record, 8);
    uint64_t firstZeroWord = integer.getWidth() == 192 ? 3 : 1;
    for (uint64_t word = firstZeroWord; word != captureSize / sizeof(uint64_t);
         ++word)
      LLVM::StoreOp::create(
          rewriter, location, llvmConstant(rewriter, location, i64, 0),
          byteGEP(rewriter, location, record, word * sizeof(uint64_t)), 8);
  }
  return records;
}

template <typename Op>
class ExactEventRegisterConversion final : public OpConversionPattern<Op> {
public:
  using Base = OpConversionPattern<Op>;
  using Base::Base;
  using OneToNOpAdaptor = typename Base::OneToNOpAdaptor;

  LogicalResult
  matchAndRewrite(Op op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    constexpr bool snapshot =
        std::is_same_v<Op, sim::SimEventSnapshotRegisterOp>;
    ArrayRef<ValueRange> eventValues;
    if constexpr (snapshot)
      eventValues = adaptor.getArguments().take_front(op.getValues().size());
    else
      eventValues = adaptor.getValues();
    const uint64_t primaryCount = op.getPrimaries().size();
    if (eventValues.size() != op.getValues().size())
      return failure();
    if constexpr (!snapshot)
      if (adaptor.getHandle().size() != 1)
        return failure();
    for (uint64_t index = 0; index != primaryCount; ++index) {
      if (eventValues[index].size() != 1)
        return failure();
      ValueRange initial = eventValues[primaryCount + index];
      if (initial.empty() || initial.size() > 2)
        return failure();
    }
    for (uint64_t index = primaryCount * 2; index != eventValues.size();
         ++index)
      if (eventValues[index].size() != 1)
        return failure();

    Value convertedSampler = eventValues.back().front();
    Operation *binding = getConvertedObserverBinding(convertedSampler);
    auto observerID =
        binding ? ::talos::schedule::get<
                      ::talos::schedule::Field::NativeObserverId>(binding)
                : IntegerAttr{};
    if (!binding || !observerID ||
        !getConvertedObserverDependencies(binding).empty())
      return failure();
    Operation::operand_range captures = getConvertedObserverCaptures(binding);
    if (captures.size() > UINT32_MAX)
      return op.emitOpError("sampler observer capture count exceeds v1 ABI");

    Location location = op.getLoc();
    Type i8 = rewriter.getI8Type();
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    FailureOr<Value> captureRecords =
        serializeCovergroupSamplerCaptures(op, captures, rewriter);
    if (failed(captureRecords))
      return failure();

    SmallVector<Operation *> eventBindings;
    SmallVector<ValueRange> initialPlanes;
    eventBindings.reserve(primaryCount + op.getConditions().size());
    initialPlanes.reserve(primaryCount);
    for (uint64_t index = 0; index != primaryCount; ++index) {
      Operation *primary =
          getConvertedObserverBinding(eventValues[index].front());
      if (!primary)
        return op.emitOpError(
            "primary token has malformed converted observer metadata");
      eventBindings.push_back(primary);
      initialPlanes.push_back(eventValues[primaryCount + index]);
    }
    for (uint64_t index = 0; index != op.getConditions().size(); ++index) {
      Operation *condition = getConvertedObserverBinding(
          eventValues[primaryCount * 2 + index].front());
      if (!condition)
        return op.emitOpError(
            "condition token has malformed converted observer metadata");
      eventBindings.push_back(condition);
    }
    uint64_t observerCount = eventBindings.size();
    uint64_t eventCaptureCount = 0;
    uint64_t dependencyCount = 0;
    uint64_t previousLimbs = 0;
    for (auto [index, eventBinding] : llvm::enumerate(eventBindings)) {
      uint64_t captures = getConvertedObserverCaptureCount(eventBinding);
      uint64_t dependencies =
          getConvertedObserverDependencies(eventBinding).size();
      if (captures > UINT32_MAX - eventCaptureCount ||
          dependencies > UINT32_MAX - dependencyCount)
        return eventBinding->emitOpError(
            "converted observer inventory exceeds v1 count fields");
      eventCaptureCount += captures;
      dependencyCount += dependencies;
      if (index < primaryCount) {
        auto width = ::talos::schedule::get<
            ::talos::schedule::Field::NativeObserverWidth>(eventBinding);
        if (!width || width.getValue().isNegative() ||
            width.getValue().isZero() || width.getValue().getActiveBits() > 32)
          return eventBinding->emitOpError("missing converted observer width");
        uint64_t limbs = (width.getValue().getZExtValue() + uint64_t{63}) / 64;
        if (limbs > UINT32_MAX - previousLimbs)
          return eventBinding->emitOpError(
              "computed observer history exceeds v1 limb count");
        previousLimbs += limbs;
      }
    }
    auto addProduct = [&](uint64_t &size, uint64_t count,
                          uint64_t stride) -> LogicalResult {
      if (count > (UINT64_MAX - size) / stride)
        return op.emitOpError("computed event record size overflow");
      size += count * stride;
      return success();
    };
    uint64_t recordSize = sizeof(talos_rt_computed_wait_record_v1);
    if (failed(addProduct(recordSize, observerCount,
                          sizeof(talos_rt_computed_observer_v1))) ||
        failed(addProduct(recordSize, eventCaptureCount,
                          sizeof(talos_rt_computed_capture_v1))) ||
        failed(addProduct(recordSize, dependencyCount,
                          sizeof(talos_rt_computed_dependency_v1))) ||
        failed(addProduct(recordSize, primaryCount,
                          sizeof(talos_rt_computed_clause_v1))) ||
        failed(addProduct(recordSize, previousLimbs, sizeof(uint64_t) * 2)))
      return failure();
    if (recordSize > UINT32_MAX)
      return op.emitOpError("computed event record exceeds v1 offset fields");
    Value record = entryAlloca(rewriter, location, i8, recordSize,
                               alignof(talos_rt_computed_wait_record_v1));
    SmallVector<Operation *> serializedBindings;
    if (failed(serializeComputedObserverRecord(
            op, eventBindings, initialPlanes, op.getEdges(),
            op.getConditionIndices(), record, recordSize, rewriter,
            serializedBindings)))
      return failure();

    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    SmallVector<Value> arguments{
        context, record, llvmConstant(rewriter, location, i64, recordSize)};
    if constexpr (snapshot) {
      if (op.getTargets().size() >
          UINT32_MAX / sizeof(talos_rt_event_snapshot_target_v1))
        return op.emitOpError(
            "snapshot target record span exceeds v1 addressable limits");
      Value targets = entryAlloca(rewriter, location, i8,
                                  op.getTargets().size() *
                                      sizeof(talos_rt_event_snapshot_target_v1),
                                  8);
      llvm::BitVector cancelled(op.getTargets().size());
      if (auto indices = op.getCancelIndicesAttr())
        for (int32_t index : indices.asArrayRef())
          cancelled.set(index);
      for (auto [index, target] : llvm::enumerate(op.getTargets())) {
        ValueRange lowered =
            adaptor.getArguments()[op.getValues().size() + index];
        Type type = cast<sim::RefType>(target.getType()).getElementType();
        auto width = sim::getPackedWidth(type);
        if (lowered.size() != 1 || !width || *width > UINT32_MAX)
          return failure();
        Value address = byteGEP(rewriter, location, targets, index * 16);
        LLVM::StoreOp::create(rewriter, location, lowered.front(), address, 8);
        LLVM::StoreOp::create(rewriter, location,
                              llvmConstant(rewriter, location, i32, *width),
                              byteGEP(rewriter, location, address, 8), 4);
        uint32_t flags = sim::containsFourStateLeaf(type)
                             ? TALOS_RT_EVENT_SNAPSHOT_FOUR_STATE
                             : 0;
        if (cancelled.test(index))
          flags |= TALOS_RT_EVENT_SNAPSHOT_CANCEL_NBA;
        LLVM::StoreOp::create(rewriter, location,
                              llvmConstant(rewriter, location, i32, flags),
                              byteGEP(rewriter, location, address, 12), 4);
      }
      arguments.append(
          {llvmConstant(rewriter, location, i64,
                        observerID.getValue().getZExtValue()),
           *captureRecords,
           llvmConstant(rewriter, location, i32, captures.size()), targets,
           llvmConstant(rewriter, location, i32, op.getTargets().size())});
    } else {
      arguments.append(
          {llvmConstant(rewriter, location, i32, op.getStrobe() ? 1 : 0),
           llvmConstant(rewriter, location, i64,
                        observerID.getValue().getZExtValue()),
           *captureRecords,
           llvmConstant(rewriter, location, i32, captures.size())});
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            SymbolRefAttr::get(
                rewriter.getContext(),
                snapshot
                    ? getNativeRuntimeSymbol(
                          NativeRuntimeEntry::EventSnapshotRegister)
                    : getNativeRuntimeSymbol(
                          NativeRuntimeEntry::CovergroupClockEventRegister)),
            arguments)
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    for (Operation *eventBinding : serializedBindings)
      if (eventBinding->use_empty())
        rewriter.eraseOp(eventBinding);
    if (binding->use_empty())
      rewriter.eraseOp(binding);
    return success();
  }
};

class EventSnapshotMaskConversion final
    : public OpConversionPattern<sim::SimEventSnapshotMaskOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimEventSnapshotMaskOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Type i64 = rewriter.getI64Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i64, 0), output,
                          8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::EventSnapshotMask),
            ValueRange{adaptor.getExecutionContext().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), adaptor.getExecutionContext().front(),
                        status);
    rewriter.replaceOpWithNewOp<LLVM::LoadOp>(op, i64, output, 8);
    return success();
  }
};

class EventSnapshotFlushConversion final
    : public OpConversionPattern<sim::SimEventSnapshotFlushOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimEventSnapshotFlushOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::EventSnapshotFlush),
            ValueRange{adaptor.getExecutionContext().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), adaptor.getExecutionContext().front(),
                        status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupBlockEventRegisterConversion final
    : public OpConversionPattern<sim::SimCovergroupBlockEventRegisterOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimCovergroupBlockEventRegisterOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1 || adaptor.getSampler().size() != 1)
      return failure();
    if (op.getReceiver() && adaptor.getReceiver().size() != 1)
      return failure();

    Operation *binding =
        getConvertedObserverBinding(adaptor.getSampler().front());
    auto observerID =
        binding ? ::talos::schedule::get<
                      ::talos::schedule::Field::NativeObserverId>(binding)
                : IntegerAttr{};
    if (!binding || !observerID ||
        !getConvertedObserverDependencies(binding).empty())
      return failure();
    Operation::operand_range captures = getConvertedObserverCaptures(binding);
    FailureOr<Value> captureRecords =
        serializeCovergroupSamplerCaptures(op, captures, rewriter);
    if (failed(captureRecords))
      return failure();

    ArrayRef<int64_t> targetIDs = op.getTargetIds();
    ArrayRef<int32_t> eventKinds = op.getEventKinds();
    if (targetIDs.empty() || targetIDs.size() != eventKinds.size() ||
        targetIDs.size() > UINT32_MAX)
      return op.emitOpError("block-event inventory exceeds v1 ABI");

    Location location = op.getLoc();
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
    Value targetRecords = entryAlloca(rewriter, location, i64, targetIDs.size(),
                                      alignof(uint64_t));
    Value kindRecords = entryAlloca(rewriter, location, i32, eventKinds.size(),
                                    alignof(uint32_t));
    for (auto [index, targetID] : llvm::enumerate(targetIDs))
      LLVM::StoreOp::create(
          rewriter, location,
          llvmConstant(rewriter, location, i64,
                       static_cast<uint64_t>(targetID)),
          byteGEP(rewriter, location, targetRecords, index * sizeof(uint64_t)),
          alignof(uint64_t));
    for (auto [index, eventKind] : llvm::enumerate(eventKinds))
      LLVM::StoreOp::create(
          rewriter, location,
          llvmConstant(rewriter, location, i32,
                       static_cast<uint32_t>(eventKind)),
          byteGEP(rewriter, location, kindRecords, index * sizeof(uint32_t)),
          alignof(uint32_t));

    Value receiver = null;
    if (op.getReceiver())
      receiver = managedObjectPointer(rewriter, location,
                                      adaptor.getReceiver().front());
    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupBlockEventRegister),
            ValueRange{context, adaptor.getHandle().front(), receiver,
                       llvmConstant(rewriter, location, i64,
                                    observerID.getValue().getZExtValue()),
                       *captureRecords,
                       llvmConstant(rewriter, location, i32,
                                    static_cast<uint32_t>(captures.size())),
                       targetRecords, kindRecords,
                       llvmConstant(rewriter, location, i32,
                                    static_cast<uint32_t>(targetIDs.size()))})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    if (binding->use_empty())
      rewriter.eraseOp(binding);
    return success();
  }
};

class ProceduralPathRegisterConversion final
    : public OpConversionPattern<sim::SimProceduralPathRegisterOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProceduralPathRegisterOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 ||
        adaptor.getDestination().size() != 1 ||
        adaptor.getInputs().size() != op.getInputs().size())
      return failure();
    if (op.getCondition() && adaptor.getCondition().size() != 1)
      return failure();

    Location location = op.getLoc();
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);

    Operation *binding = nullptr;
    uint64_t conditionObserverID = 0;
    Value captureRecords = null;
    uint32_t captureCount = 0;
    if (op.getCondition()) {
      binding = getConvertedObserverBinding(adaptor.getCondition().front());
      auto observerID =
          binding ? ::talos::schedule::get<
                        ::talos::schedule::Field::NativeObserverId>(binding)
                  : IntegerAttr{};
      if (!binding || !observerID ||
          !getConvertedObserverDependencies(binding).empty())
        return failure();
      conditionObserverID = observerID.getValue().getZExtValue();
      Operation::operand_range captures = getConvertedObserverCaptures(binding);
      FailureOr<Value> serialized =
          serializeCovergroupSamplerCaptures(op, captures, rewriter);
      if (failed(serialized))
        return failure();
      captureRecords = *serialized;
      captureCount = static_cast<uint32_t>(captures.size());
    }

    size_t inputCount = op.getInputs().size();
    Value inputHandles =
        entryAlloca(rewriter, location, i64, inputCount, alignof(uint64_t));
    Value inputLows =
        entryAlloca(rewriter, location, i64, inputCount, alignof(uint64_t));
    Value inputWidths =
        entryAlloca(rewriter, location, i64, inputCount, alignof(uint64_t));
    // The LSB of an ascending or descending selection normally shares
    // its physical offset with the low end of the range (30.4.3).
    Value inputLsbs = op.getInputLsbs() == op.getInputLows()
                          ? inputLows
                          : entryAlloca(rewriter, location, i64, inputCount,
                                        alignof(uint64_t));
    for (size_t i = 0; i != inputCount; ++i) {
      if (adaptor.getInputs()[i].size() != 1)
        return failure();
      LLVM::StoreOp::create(
          rewriter, location, adaptor.getInputs()[i].front(),
          byteGEP(rewriter, location, inputHandles, i * sizeof(uint64_t)),
          alignof(uint64_t));
      LLVM::StoreOp::create(
          rewriter, location,
          llvmConstant(rewriter, location, i64,
                       static_cast<uint64_t>(op.getInputLows()[i])),
          byteGEP(rewriter, location, inputLows, i * sizeof(uint64_t)),
          alignof(uint64_t));
      LLVM::StoreOp::create(
          rewriter, location,
          llvmConstant(rewriter, location, i64,
                       static_cast<uint64_t>(op.getInputWidths()[i])),
          byteGEP(rewriter, location, inputWidths, i * sizeof(uint64_t)),
          alignof(uint64_t));
      if (inputLsbs != inputLows)
        LLVM::StoreOp::create(
            rewriter, location,
            llvmConstant(rewriter, location, i64,
                         static_cast<uint64_t>(op.getInputLsbs()[i])),
            byteGEP(rewriter, location, inputLsbs, i * sizeof(uint64_t)),
            alignof(uint64_t));
    }

    // Registration only reads these tables. The default pulse limits
    // equal the transition delays (30.7), so they can use the same array.
    auto delayTable = [&](ArrayRef<int64_t> values) {
      Value table = entryAlloca(rewriter, location, i64, 12, alignof(uint64_t));
      auto type = VectorType::get({12}, i64);
      auto data = DenseElementsAttr::get(type, values);
      Value vector = LLVM::ConstantOp::create(rewriter, location, type, data);
      LLVM::StoreOp::create(rewriter, location, vector, table,
                            alignof(uint64_t));
      return table;
    };
    Value delaysArr = delayTable(op.getDelays());
    Value rejectArr = op.getPulseReject() == op.getDelays()
                          ? delaysArr
                          : delayTable(op.getPulseReject());
    Value errorArr = op.getPulseError() == op.getPulseReject() ? rejectArr
                     : op.getPulseError() == op.getDelays()
                         ? delaysArr
                         : delayTable(op.getPulseError());

    uint32_t flags =
        (isa<sim::NetType>(op.getDestination().getType()) ? TALOS_RT_PATH_NET
                                                          : 0) |
        (op.getFull() ? TALOS_RT_PROCEDURAL_PATH_FULL : 0) |
        (op.getEdgeSensitive() ? TALOS_RT_PROCEDURAL_PATH_EDGE_SENSITIVE : 0) |
        ((static_cast<uint32_t>(op.getEdgeIdentifier()) & 3u)
         << TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT) |
        ((static_cast<uint32_t>(op.getConditionKind()) & 3u)
         << TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT) |
        (op.getPulseOnDetect() ? TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT : 0) |
        (op.getPulseShowCancelled()
             ? TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED
             : 0);

    // Fills a table of 64-bit words.
    auto storeWord = [&](Value table, size_t index, Value word) {
      LLVM::StoreOp::create(
          rewriter, location, word,
          byteGEP(rewriter, location, table, index * sizeof(uint64_t)),
          alignof(uint64_t));
    };
    Value sources = null, modules = null;
    size_t sourceCount = op.getSources().size();
    size_t moduleCount = op.getModules().size();
    if (sourceCount != 0) {
      constexpr size_t words =
          sizeof(talos_rt_path_source_v1) / sizeof(uint64_t);
      sources = entryAlloca(rewriter, location, i64, sourceCount * words,
                            alignof(uint64_t));
      for (auto [i, source] : llvm::enumerate(adaptor.getSources())) {
        if (source.size() != 1)
          return failure();
        storeWord(sources, i * words, source.front());
        for (size_t part = 0; part != 4; ++part) {
          Value word = llvmConstant(
              rewriter, location, i64,
              static_cast<uint64_t>(op.getSourceRuns()[i * 4 + part]));
          storeWord(sources, i * words + 1 + part, word);
        }
      }
    }
    if (moduleCount != 0) {
      modules = entryAlloca(rewriter, location, i64, moduleCount,
                            alignof(uint64_t));
      for (auto [i, module] : llvm::enumerate(op.getModules())) {
        Value word = llvmConstant(rewriter, location, i64,
                                  static_cast<uint64_t>(module));
        storeWord(modules, i, word);
      }
    }

    Value context = adaptor.getExecutionContext().front();
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::SchedulerProceduralPathRegister),
            ValueRange{
                context,
                adaptor.getDestination().front(),
                llvmConstant(rewriter, location, i64,
                             static_cast<uint64_t>(op.getOutputRootWidth())),
                llvmConstant(rewriter, location, i64,
                             static_cast<uint64_t>(op.getSiteId())),
                llvmConstant(rewriter, location, i64,
                             static_cast<uint64_t>(op.getOutputLow())),
                llvmConstant(rewriter, location, i64,
                             static_cast<uint64_t>(op.getOutputWidth())),
                llvmConstant(rewriter, location, i32, flags),
                llvmConstant(rewriter, location, i32,
                             static_cast<uint32_t>(op.getConditionGroup())),
                llvmConstant(rewriter, location, i64, conditionObserverID),
                captureRecords,
                llvmConstant(rewriter, location, i32, captureCount),
                llvmConstant(rewriter, location, i32, 1),
                llvmConstant(rewriter, location, i32,
                             static_cast<uint32_t>(inputCount)),
                inputHandles,
                inputLows,
                inputWidths,
                inputLsbs,
                delaysArr,
                rejectArr,
                errorArr,
                llvmConstant(rewriter, location, i32, sourceCount),
                sources,
                llvmConstant(rewriter, location, i32, moduleCount),
                modules})
            .getResult();
    LLVM::CallOp::create(
        rewriter, location, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::SchedulerFail),
        ValueRange{context, status});
    rewriter.eraseOp(op);
    if (binding && binding->use_empty())
      rewriter.eraseOp(binding);
    return success();
  }
};

class CovergroupBlockEventFireConversion final
    : public OpConversionPattern<sim::SimCovergroupBlockEventFireOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimCovergroupBlockEventFireOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (op.getReceiver() && adaptor.getReceiver().size() != 1)
      return failure();
    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value receiver = LLVM::ZeroOp::create(rewriter, location, pointer);
    if (op.getReceiver())
      receiver = managedObjectPointer(rewriter, location,
                                      adaptor.getReceiver().front());
    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupBlockEventFire),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    op.getTargetId()),
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getEventKind())),
                       receiver})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupSetNameConversion final
    : public OpConversionPattern<sim::SimCovergroupSetNameOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSetNameOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1 || adaptor.getName().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupSetName),
            ValueRange{context, adaptor.getHandle().front(),
                       adaptor.getName().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupSetIntegerOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupSetIntegerOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSetIntegerOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1 || adaptor.getValue().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupSetIntegerOption),
            ValueRange{context, adaptor.getHandle().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       adaptor.getValue().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupGetIntegerOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupGetIntegerOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupGetIntegerOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1)
      return failure();
    Value value =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupGetIntegerOption),
            ValueRange{context, adaptor.getHandle().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       value})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(op,
                       LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI64Type(), value, 8));
    return success();
  }
};

class CovergroupGetStringOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupGetStringOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupGetStringOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1)
      return failure();
    Value value =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupGetStringOption),
            ValueRange{lane, adaptor.getHandle().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       value})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(op,
                       LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI64Type(), value, 8));
    return success();
  }
};

class CovergroupSetStringOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupSetStringOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSetStringOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1 || adaptor.getValue().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupSetStringOption),
            ValueRange{context, adaptor.getHandle().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       adaptor.getValue().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupSetTypeIntegerOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupSetTypeIntegerOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSetTypeIntegerOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getValue().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupSetTypeIntegerOption),
            ValueRange{context,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getTypeId()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       adaptor.getValue().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupSetTypeStringOptionConversion final
    : public OpConversionPattern<sim::SimCovergroupSetTypeStringOptionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSetTypeStringOptionOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getValue().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::CovergroupSetTypeStringOption),
            ValueRange{context,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getTypeId()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getItem()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(),
                                    static_cast<uint32_t>(op.getOption())),
                       adaptor.getValue().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class CovergroupSampleConversion final
    : public OpConversionPattern<sim::SimCovergroupSampleOp> {
public:
  CovergroupSampleConversion(TypeConverter &converter, MLIRContext *context,
                             FunctionalValueLayout layout)
      : OpConversionPattern(converter, context), layout(layout) {}
  LogicalResult
  matchAndRewrite(sim::SimCovergroupSampleOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1 ||
        adaptor.getValues().size() != op.getValues().size())
      return failure();
    uint64_t count = op.getValues().size();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value descriptors =
        count ? entryAlloca(rewriter, op.getLoc(), rewriter.getI8Type(),
                            count * layout.size, 8)
              : LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    for (uint64_t index = 0; index != count; ++index)
      if (failed(emitCoverageValueDescriptor(
              rewriter, op.getLoc(),
              byteGEP(rewriter, op.getLoc(), descriptors, index * layout.size),
              op.getValues()[index].getType(), adaptor.getValues()[index],
              static_cast<uint64_t>(op.getExpressionIds()[index]), layout)))
        return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupSample),
            ValueRange{context, adaptor.getHandle().front(), descriptors,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), count)})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }

private:
  FunctionalValueLayout layout;
};

class CovergroupFormalReadConversion final
    : public OpConversionPattern<sim::SimCovergroupFormalReadOp> {
public:
  CovergroupFormalReadConversion(const TypeConverter &converter,
                                 MLIRContext *context, uint64_t stateBitCount)
      : OpConversionPattern(converter, context), stateBitCount(stateBitCount) {}
  LogicalResult
  matchAndRewrite(sim::SimCovergroupFormalReadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getHandle().size() != 1)
      return failure();
    SmallVector<Type> convertedTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               convertedTypes)) ||
        convertedTypes.empty() || convertedTypes.size() > 2)
      return failure();
    std::optional<unsigned> width =
        sim::getPackedWidth(op.getResult().getType());
    bool string = isa<sim::StringType>(op.getResult().getType());
    bool classHandle = isa<sim::ClassHandleType>(op.getResult().getType());
    bool semaphore = isa<sim::SemaphoreType>(op.getResult().getType());
    bool mailbox = isa<sim::MailboxType>(op.getResult().getType());
    bool chandle = isa<sim::ChandleType>(op.getResult().getType());
    bool process = isa<sim::ProcessType>(op.getResult().getType());
    bool virtualInterface =
        isa<sim::VirtualInterfaceType>(op.getResult().getType());
    bool event = isa<sim::EventType>(op.getResult().getType());
    bool covergroup = isa<sim::CovergroupHandleType>(op.getResult().getType());
    bool container =
        isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
            op.getResult().getType());
    bool reference = isa<sim::ArgumentRefType>(op.getResult().getType());
    uint64_t bitWidth = reference                          ? 192
                        : op.getResult().getType().isF32() ? 32
                        : op.getResult().getType().isF64() || string ||
                                container || classHandle || chandle ||
                                process || event || covergroup ||
                                virtualInterface || semaphore || mailbox
                            ? 64
                            : width.value_or(0);
    if (!bitWidth)
      return failure();
    uint64_t size = (bitWidth + 7) / 8;
    Value value = entryAlloca(rewriter, op.getLoc(), convertedTypes[0], 1, 8);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (convertedTypes.size() == 2)
      unknown = entryAlloca(rewriter, op.getLoc(), convertedTypes[1], 1, 8);
    uint64_t kind =
        reference          ? TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF
        : virtualInterface ? TALOS_RT_FUNCTIONAL_VALUE_VIRTUAL_INTERFACE
        : classHandle      ? TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE
        : semaphore        ? TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE
        : mailbox          ? TALOS_RT_FUNCTIONAL_VALUE_MAILBOX
        : chandle          ? TALOS_RT_FUNCTIONAL_VALUE_CHANDLE
        : process          ? TALOS_RT_FUNCTIONAL_VALUE_PROCESS
        : event            ? TALOS_RT_FUNCTIONAL_VALUE_EVENT
        : covergroup       ? TALOS_RT_FUNCTIONAL_VALUE_COVERGROUP
        : string           ? TALOS_RT_FUNCTIONAL_VALUE_STRING
        : container        ? TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER
        : op.getResult().getType().isF32() ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
        : op.getResult().getType().isF64() ? TALOS_RT_FUNCTIONAL_VALUE_REAL
        : convertedTypes.size() == 2 ? TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                                     : TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL;
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::CovergroupFormalRead),
            ValueRange{
                context, adaptor.getHandle().front(),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                             op.getFormalId()),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(),
                             kind),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                             bitWidth),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                             size),
                detail::createStatePlaneAddress(rewriter, op.getLoc(),
                                                schedule::StatePlane::Value),
                detail::createStatePlaneAddress(rewriter, op.getLoc(),
                                                schedule::StatePlane::Unknown),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                             stateBitCount),
                value, unknown})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> results;
    results.push_back(LLVM::LoadOp::create(rewriter, op.getLoc(),
                                           convertedTypes[0], value, 8));
    if (convertedTypes.size() == 2)
      results.push_back(LLVM::LoadOp::create(rewriter, op.getLoc(),
                                             convertedTypes[1], unknown, 8));
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back(std::move(results));
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }

private:
  uint64_t stateBitCount;
};

template <typename Op, bool IsType>
class CovergroupQueryConversion final : public OpConversionPattern<Op> {
public:
  CovergroupQueryConversion(
      TypeConverter &converter, MLIRContext *context,
      const DenseMap<Operation *, IntegerAttr> &schemaTypes)
      : OpConversionPattern<Op>(converter, context), schemaTypes(schemaTypes) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type f64 = rewriter.getF64Type();
    Type i32 = rewriter.getI32Type();
    Value percentage = entryAlloca(rewriter, op.getLoc(), f64, 1, 8);
    Value covered = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value total = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value key;
    StringRef symbol;
    SmallVector<Value> arguments{context};
    if constexpr (IsType) {
      auto schemaType = schemaTypes.lookup(op);
      if (!schemaType)
        return op.emitOpError("covergroup has no prepared schema type");
      key = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                         schemaType.getValue().getZExtValue());
      symbol = getNativeRuntimeSymbol(NativeRuntimeEntry::CovergroupTypeQuery);
      arguments.push_back(key);
    } else {
      if (adaptor.getHandle().size() != 1)
        return failure();
      key = adaptor.getHandle().front();
      symbol =
          getNativeRuntimeSymbol(NativeRuntimeEntry::CovergroupInstanceQuery);
      arguments.push_back(key);
    }
    arguments.push_back(llvmConstant(rewriter, op.getLoc(),
                                     rewriter.getI64Type(), op.getItem()));
    arguments.append({percentage, covered, total});
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), symbol),
                             arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, ValueRange{
                LLVM::LoadOp::create(rewriter, op.getLoc(), f64, percentage, 8),
                LLVM::LoadOp::create(rewriter, op.getLoc(), i32, covered, 4),
                LLVM::LoadOp::create(rewriter, op.getLoc(), i32, total, 4)});
    return success();
  }

private:
  const DenseMap<Operation *, IntegerAttr> &schemaTypes;
};

} // namespace

void populateManagedCoverageToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const llvm::DataLayout &dataLayout, uint64_t stateBitCount,
    const DenseMap<Operation *, IntegerAttr> &schemaTypes) {
  MLIRContext *context = patterns.getContext();
  FunctionalValueLayout layout = getFunctionalValueLayout(dataLayout);
  patterns.add<CovergroupCreateConversion, CovergroupPrepareConversion>(
      converter, context, layout, schemaTypes);
  patterns.add<CovergroupSampleConversion>(converter, context, layout);
  patterns.add<CovergroupFormalReadConversion>(converter, context,
                                               stateBitCount);
  patterns.add<
      CovergroupQueryConversion<sim::SimCovergroupInstanceQueryOp, false>,
      CovergroupQueryConversion<sim::SimCovergroupTypeQueryOp, true>>(
      converter, context, schemaTypes);
  patterns.add<
      CoveragePointHitConversion,
      CoverageControlConversion<sim::SimCoverageControlDefinitionOp>,
      CoverageControlConversion<sim::SimCoverageControlInstanceOp>,
      CoverageQueryConversion<sim::SimCoverageQueryDefinitionOp>,
      CoverageQueryConversion<sim::SimCoverageQueryInstanceOp>,
      CoverageDatabaseConversion<sim::SimCoverageSaveOp>,
      CoverageDatabaseConversion<sim::SimCoverageMergeOp>,
      CovergroupCandidatesConversion, CovergroupBindWithConversion,
      CovergroupReleasePreparationConversion, CovergroupNullConversion,
      CovergroupCastConversion, CovergroupEqualConversion,
      FunctionalCoverageGetConversion,
      FunctionalCoverageDatabaseConversion<
          sim::SimFunctionalCoverageSetDbNameOp>,
      FunctionalCoverageDatabaseConversion<sim::SimFunctionalCoverageLoadDbOp>,
      CovergroupEnabledConversion,
      ExactEventRegisterConversion<sim::SimCovergroupClockEventRegisterOp>,
      ExactEventRegisterConversion<sim::SimEventSnapshotRegisterOp>,
      EventSnapshotMaskConversion, EventSnapshotFlushConversion,
      CovergroupBlockEventRegisterConversion,
      ProceduralPathRegisterConversion,
      CovergroupBlockEventFireConversion, CovergroupSetNameConversion,
      CovergroupSetIntegerOptionConversion,
      CovergroupGetIntegerOptionConversion, CovergroupGetStringOptionConversion,
      CovergroupSetStringOptionConversion,
      CovergroupSetTypeIntegerOptionConversion,
      CovergroupSetTypeStringOptionConversion,
      CovergroupControlConversion<sim::SimCovergroupStartOp, true>,
      CovergroupControlConversion<sim::SimCovergroupStopOp, false>>(converter,
                                                                    context);
}

} // namespace talos::detail
