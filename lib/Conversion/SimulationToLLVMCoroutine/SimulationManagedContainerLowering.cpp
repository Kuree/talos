//===- SimulationManagedContainerLowering.cpp - Container patterns ---===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "SimulationLocalStorageLowering.h"
#include "SimulationPrivateQueues.h"
#include "talos/Analysis/SimulationStorageAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/LLVMContext.h"

#include <cstdint>

using namespace mlir;

namespace talos::detail {

Value zeroNativeValue(OpBuilder &builder, Location location, Type type) {
  if (auto integer = dyn_cast<IntegerType>(type))
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(integer, 0));
  if (auto floating = dyn_cast<FloatType>(type))
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getFloatAttr(floating, 0.0));
  return {};
}

namespace {

FlatSymbolRefAttr getContainerCallee(Operation *op, Value container,
                                     NativeRuntimeEntry ordinaryEntry,
                                     const PrivateQueueAccesses &accesses) {
  if (!isa<sim::QueueType>(container.getType()) ||
      !native::has<native::PrivateQueue>(op))
    return getNativeRuntimeCallee(op->getContext(), ordinaryEntry);
  auto callee = accesses.lookup(op);
  if (!callee)
    op->emitOpError("private queue access has no materialized helper");
  return callee;
}

class ContainerSizeConversion final
    : public OpConversionPattern<sim::SimContainerSizeOp> {
public:
  ContainerSizeConversion(const TypeConverter &converter, MLIRContext *context,
                          const PrivateQueueAccesses &accesses)
      : OpConversionPattern(converter, context), accesses(accesses) {}

  LogicalResult
  matchAndRewrite(sim::SimContainerSizeOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1)
      return failure();
    auto callee = getContainerCallee(op, op.getContainer(),
                                      NativeRuntimeEntry::ContainerSize,
                                      accesses);
    if (!callee)
      return failure();
    rewriter.replaceOp(
        op, LLVM::CallOp::create(
                rewriter, op.getLoc(), TypeRange{rewriter.getI64Type()}, callee,
                managedObjectPointer(rewriter, op.getLoc(),
                                     adaptor.getContainer().front()))
                .getResult());
    return success();
  }

private:
  const PrivateQueueAccesses &accesses;
};

class ContainerCreateLikeConversion final
    : public OpConversionPattern<sim::SimContainerCreateLikeOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerCreateLikeOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getPreferred().size() != 1 ||
        adaptor.getFallback().size() != 1 || adaptor.getSize().size() != 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerCreateLike),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getPreferred().front()),
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getFallback().front()),
                       adaptor.getSize().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), result));
    return success();
  }
};

class ContainerCreateConversion final
    : public OpConversionPattern<sim::SimContainerCreateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerCreateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getSize().size() != 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), i64, value);
    };
    ArrayRef<int64_t> traceOffsets = op.getTraceOffsets();
    Value traceSlots = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!traceOffsets.empty()) {
      std::string name =
          "__talos_element_trace_" + std::to_string(op.getTypeId());
      traceSlots =
          LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer, name);
    }
    auto patternName = native::get<native::ContainerPatternPlanGlobal>(op);
    auto patternSize = native::get<native::ContainerPatternPlanSize>(op);
    if (static_cast<bool>(patternName) != static_cast<bool>(patternSize))
      return failure();
    Value pattern;
    if (patternName) {
      if (patternSize.getValue().getActiveBits() > 64 ||
          patternSize.getValue().getZExtValue() == 0)
        return failure();
      pattern = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                          patternName.getValue());
    }
    SmallVector<Value> arguments{
        lane,
        c32(static_cast<uint32_t>(op.getContainerKind())),
        c64(op.getTypeId()),
        c32(static_cast<uint32_t>(op.getElementKind())),
        c32(static_cast<uint32_t>(op.getElementFlags())),
        c64(op.getValueSize()),
        c64(op.getAlignment()),
        c64(op.getBitWidth()),
        traceSlots,
        c64(traceOffsets.size())};
    if (patternName) {
      arguments.push_back(pattern);
      arguments.push_back(c64(patternSize.getValue().getZExtValue()));
    }
    arguments.push_back(adaptor.getSize().front());
    arguments.push_back(c64(op.getBound()));
    arguments.push_back(output);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            SymbolRefAttr::get(
                rewriter.getContext(),
                patternName
                    ? getNativeRuntimeSymbol(
                          NativeRuntimeEntry::ContainerCreateTypedPattern)
                    : getNativeRuntimeSymbol(
                          NativeRuntimeEntry::ContainerCreateTyped)),
            arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), result));
    return success();
  }
};

class ContainerCloneConversion final
    : public OpConversionPattern<sim::SimContainerCloneOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerCloneOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    bool assigns = op.getCurrent() != nullptr;
    if (adaptor.getInput().size() != 1 ||
        (assigns && adaptor.getCurrent().size() != 1))
      return failure();
    Location loc = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    auto [context, lane] = managedContextAndLane(rewriter, loc);
    Value output = entryAlloca(rewriter, loc, pointer, 1, 8);
    LLVM::StoreOp::create(
        rewriter, loc, LLVM::ZeroOp::create(rewriter, loc, pointer), output, 8);
    Value inputPointer =
        managedObjectPointer(rewriter, loc, adaptor.getInput().front());
    SmallVector<Value> arguments{lane, inputPointer};
    if (assigns) {
      Value currentPointer =
          managedObjectPointer(rewriter, loc, adaptor.getCurrent().front());
      arguments.push_back(currentPointer);
    }
    arguments.push_back(output);
    auto entry = NativeRuntimeEntry::ContainerClone;
    if (assigns)
      entry = op.getOwned() ? NativeRuntimeEntry::ContainerAssignOwned
                            : NativeRuntimeEntry::ContainerCloneChanged;
    auto callee = getNativeRuntimeCallee(rewriter.getContext(), entry);
    Value status = LLVM::CallOp::create(rewriter, loc,
                                        TypeRange{rewriter.getI32Type()},
                                        callee, arguments)
                       .getResult();
    reportManagedStatus(rewriter, loc, context, status);
    Value result = LLVM::LoadOp::create(rewriter, loc, pointer, output, 8);
    Value handle = managedObjectHandle(rewriter, loc, result);
    rewriter.replaceOp(op, handle);
    return success();
  }
};

class ContainerImportFixedConversion final
    : public OpConversionPattern<sim::SimContainerImportFixedOp> {
public:
  ContainerImportFixedConversion(const TypeConverter &converter,
                                 MLIRContext *context,
                                 const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimContainerImportFixedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1 || adaptor.getInput().empty() ||
        adaptor.getInput().size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getInput().getType(), local,
                                                 llvmContext);
    std::optional<unsigned> width = nativeStateWidth(op.getInput().getType());
    if (failed(storage) || !width ||
        adaptor.getInput().size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> planes;
    for (Value value : adaptor.getInput())
      planes.push_back(getPlaneAddress(rewriter, location,
                                       op.getInput().getType(), value,
                                       storage->alignment));
    Value unknown =
        planes.size() == 2
            ? planes[1]
            : Value(LLVM::ZeroOp::create(rewriter, location, pointer));
    auto [context, lane] = managedContextAndLane(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerImportFixed),
            ValueRange{
                lane,
                managedObjectPointer(rewriter, location,
                                     adaptor.getContainer().front()),
                planes.front(), unknown,
                llvmConstant(rewriter, location, i64, storage->size),
                llvmConstant(rewriter, location, i64, *width),
                llvmConstant(rewriter, location, i32, storage->fourState),
                llvmConstant(rewriter, location, i64, op.getElementSpan()),
                llvmConstant(
                    rewriter, location, i64,
                    sim::getAggregateNumElements(op.getInput().getType()))})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(op);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class ContainerExportFixedConversion final
    : public OpConversionPattern<sim::SimContainerExportFixedOp> {
public:
  ContainerExportFixedConversion(const TypeConverter &converter,
                                 MLIRContext *context,
                                 const llvm::DataLayout &dataLayout,
                                 const LocalStorageLowering *locals)
      : OpConversionPattern(converter, context), dataLayout(dataLayout),
        locals(locals) {}

  LogicalResult
  matchAndRewrite(sim::SimContainerExportFixedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1)
      return failure();
    SmallVector<Type> convertedTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               convertedTypes)) ||
        convertedTypes.empty() || convertedTypes.size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    std::optional<unsigned> width = nativeStateWidth(op.getResult().getType());
    if (failed(storage) || !width ||
        convertedTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> planes =
        allocateReadBuffers(rewriter, locals, op.getResult(), 0);
    bool inMemory = !planes.empty();
    if (!inMemory)
      for (Type type : convertedTypes)
        planes.push_back(
            entryAlloca(rewriter, location, type, 1, storage->alignment));
    Value unknown =
        planes.size() == 2
            ? planes[1]
            : Value(LLVM::ZeroOp::create(rewriter, location, pointer));
    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerExportFixed),
            ValueRange{
                managedObjectPointer(rewriter, location,
                                     adaptor.getContainer().front()),
                planes.front(), unknown,
                llvmConstant(rewriter, location, i64, storage->size),
                llvmConstant(rewriter, location, i64, *width),
                llvmConstant(rewriter, location, i32, storage->fourState),
                llvmConstant(rewriter, location, i64, op.getElementSpan()),
                llvmConstant(
                    rewriter, location, i64,
                    sim::getAggregateNumElements(op.getResult().getType()))})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results;
    if (inMemory)
      results = planes;
    else
      for (auto [type, plane] : llvm::zip_equal(convertedTypes, planes))
        results.push_back(LLVM::LoadOp::create(rewriter, location, type, plane,
                                               storage->alignment));
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
  const LocalStorageLowering *locals;
};

class ContainerExportBitstreamConversion final
    : public OpConversionPattern<sim::SimContainerExportBitstreamOp> {
public:
  ContainerExportBitstreamConversion(const TypeConverter &converter,
                                     MLIRContext *context,
                                     const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimContainerExportBitstreamOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1)
      return failure();
    SmallVector<Type> convertedTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               convertedTypes)) ||
        convertedTypes.empty() || convertedTypes.size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    Type containerType = op.getContainer().getType();
    Type element = sim::getContainerElement(containerType);
    FailureOr<analysis::SimulationStorageProperties> elementStorage =
        analysis::getSimulationStorageProperties(element, local, llvmContext);
    std::optional<unsigned> elementWidth =
        sim::getPackedWidth(sim::getPackedScalarType(element));
    std::optional<unsigned> width =
        sim::getPackedWidth(sim::getPackedScalarType(op.getResult().getType()));
    if (failed(storage) || failed(elementStorage) || !elementWidth || !width ||
        *elementWidth == 0 || *width % *elementWidth != 0 ||
        convertedTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*storage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> planes;
    for (Type type : convertedTypes)
      planes.push_back(
          entryAlloca(rewriter, location, type, 1, storage->alignment));
    Value unknown =
        planes.size() == 2
            ? planes[1]
            : Value(LLVM::ZeroOp::create(rewriter, location, pointer));
    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ContainerExportBitstream),
            ValueRange{
                managedObjectPointer(rewriter, location,
                                     adaptor.getContainer().front()),
                planes.front(), unknown,
                llvmConstant(rewriter, location, i64, storage->size),
                llvmConstant(rewriter, location, i64, *width),
                llvmConstant(rewriter, location, i32, storage->fourState),
                llvmConstant(rewriter, location, i64, *elementWidth),
                llvmConstant(rewriter, location, i64, *width / *elementWidth),
                llvmConstant(rewriter, location, i64, elementStorage->size),
                llvmConstant(rewriter, location, i32,
                             elementStorage->fourState)})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results;
    for (auto [type, plane] : llvm::zip_equal(convertedTypes, planes))
      results.push_back(LLVM::LoadOp::create(rewriter, location, type, plane,
                                             storage->alignment));
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class RecursiveExportBitstreamConversion final
    : public OpConversionPattern<sim::SimRecursiveExportBitstreamOp> {
public:
  RecursiveExportBitstreamConversion(const TypeConverter &converter,
                                     MLIRContext *context,
                                     const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimRecursiveExportBitstreamOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Type> resultTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               resultTypes)) ||
        adaptor.getInput().empty() || adaptor.getInput().size() > 2 ||
        resultTypes.empty() || resultTypes.size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> inputStorage =
        analysis::getSimulationStorageProperties(op.getInput().getType(), local,
                                                 llvmContext);
    FailureOr<analysis::SimulationStorageProperties> outputStorage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    std::optional<unsigned> outputWidth =
        sim::getPackedWidth(op.getResult().getType());
    if (failed(inputStorage) || failed(outputStorage) || !outputWidth ||
        op.getPlan().size() < TALOS_RT_RECURSIVE_BITSTREAM_PLAN_HEADER_WORDS ||
        adaptor.getInput().size() !=
            analysis::getSimulationPhysicalStorageCount(*inputStorage) ||
        resultTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*outputStorage))
      return failure();
    uint64_t inputWidth = static_cast<uint64_t>(op.getPlan()[2]);

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> inputs;
    for (Value input : adaptor.getInput()) {
      Value storage = entryAlloca(rewriter, location, input.getType(), 1,
                                  inputStorage->alignment);
      LLVM::StoreOp::create(rewriter, location, input, storage,
                            inputStorage->alignment);
      inputs.push_back(storage);
    }
    SmallVector<Value> outputs;
    for (Type type : resultTypes)
      outputs.push_back(
          entryAlloca(rewriter, location, type, 1, outputStorage->alignment));
    Value matched = entryAlloca(rewriter, location, i32, 1, 4);
    Value watch = entryAlloca(rewriter, location, i64, 1, 8);
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, location, i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, location, i64, value);
    };
    auto [context, lane] = managedContextAndLane(rewriter, location);
    (void)lane;
    Value status;
    if (auto site = op.getClassSiteIdAttr()) {
      status = LLVM::CallOp::create(
                   rewriter, location, TypeRange{i32},
                   getNativeRuntimeCallee(
                       rewriter.getContext(),
                       NativeRuntimeEntry::V2RecursiveExportBitstream),
                   ValueRange{context, c64(site.getValue().getZExtValue()),
                              inputs[0], inputs.size() == 2 ? inputs[1] : null,
                              c64(inputStorage->size), c64(inputWidth),
                              c32(inputStorage->fourState), outputs[0],
                              outputs.size() == 2 ? outputs[1] : null,
                              c64(outputStorage->size), c64(*outputWidth),
                              c32(outputStorage->fourState),
                              c32(op.getObserve() ? 1 : 0), matched, watch})
                   .getResult();
    } else {
      StringAttr globalName =
          native::get<native::AggregateBitstreamPlanGlobal>(op);
      if (!globalName)
        return op.emitOpError(
            "recursive bit-stream plan was not prepared before conversion");
      Value plan = LLVM::AddressOfOp::create(rewriter, location, pointer,
                                             globalName.getValue());
      status = LLVM::CallOp::create(
                   rewriter, location, TypeRange{i32},
                   getNativeRuntimeCallee(
                       rewriter.getContext(),
                       NativeRuntimeEntry::RecursiveExportBitstream),
                   ValueRange{context, inputs[0],
                              inputs.size() == 2 ? inputs[1] : null,
                              c64(inputStorage->size), c64(inputWidth),
                              c32(inputStorage->fourState), outputs[0],
                              outputs.size() == 2 ? outputs[1] : null,
                              c64(outputStorage->size), c64(*outputWidth),
                              c32(outputStorage->fourState), plan,
                              c64(op.getPlan().size() * sizeof(int64_t)),
                              c32(op.getObserve() ? 1 : 0), matched, watch})
                   .getResult();
    }
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results;
    for (auto [type, storage] : llvm::zip_equal(resultTypes, outputs))
      results.push_back(LLVM::LoadOp::create(rewriter, location, type, storage,
                                             outputStorage->alignment));
    Value matched32 = LLVM::LoadOp::create(rewriter, location, i32, matched, 4);
    Value matched1 = LLVM::TruncOp::create(rewriter, location,
                                           rewriter.getI1Type(), matched32);
    Value watchValue = LLVM::LoadOp::create(rewriter, location, i64, watch, 8);
    rewriter.replaceOpWithMultiple(
        op, SmallVector<ValueRange>{ValueRange(results), ValueRange{matched1},
                                    ValueRange{watchValue}});
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class AggregateExportBitstreamConversion final
    : public OpConversionPattern<sim::SimAggregateExportBitstreamOp> {
public:
  AggregateExportBitstreamConversion(const TypeConverter &converter,
                                     MLIRContext *context,
                                     const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimAggregateExportBitstreamOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Type> resultTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               resultTypes)) ||
        adaptor.getInput().empty() || adaptor.getInput().size() > 2 ||
        resultTypes.empty() || resultTypes.size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> inputStorage =
        analysis::getSimulationStorageProperties(op.getInput().getType(), local,
                                                 llvmContext);
    FailureOr<analysis::SimulationStorageProperties> outputStorage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    std::optional<uint64_t> inputWidth =
        sim::getProvenanceSpan(op.getInput().getType());
    std::optional<unsigned> outputWidth =
        sim::getPackedWidth(op.getResult().getType());
    if (failed(inputStorage) || failed(outputStorage) || !inputWidth ||
        !outputWidth ||
        adaptor.getInput().size() !=
            analysis::getSimulationPhysicalStorageCount(*inputStorage) ||
        resultTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*outputStorage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> inputs;
    for (Value input : adaptor.getInput()) {
      Value storage = entryAlloca(rewriter, location, input.getType(), 1,
                                  inputStorage->alignment);
      LLVM::StoreOp::create(rewriter, location, input, storage,
                            inputStorage->alignment);
      inputs.push_back(storage);
    }
    SmallVector<Value> outputs;
    for (Type type : resultTypes)
      outputs.push_back(
          entryAlloca(rewriter, location, type, 1, outputStorage->alignment));
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);

    StringAttr globalName =
        native::get<native::AggregateBitstreamPlanGlobal>(op);
    if (!globalName)
      return op.emitOpError(
          "aggregate bit-stream plan was not prepared before conversion");
    Value plan = LLVM::AddressOfOp::create(rewriter, location, pointer,
                                           globalName.getValue());
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, location, i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, location, i64, value);
    };
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::AggregateExportBitstream),
            ValueRange{inputs[0], inputs.size() == 2 ? inputs[1] : null,
                       c64(inputStorage->size), c64(*inputWidth),
                       c32(inputStorage->fourState), outputs[0],
                       outputs.size() == 2 ? outputs[1] : null,
                       c64(outputStorage->size), c64(*outputWidth),
                       c32(outputStorage->fourState), plan,
                       c64(op.getPlan().size() * sizeof(int64_t))})
            .getResult();
    Value contextAddress = LLVM::AddressOfOp::create(
        rewriter, location, pointer, "__talos_current_context");
    Value context =
        LLVM::LoadOp::create(rewriter, location, pointer, contextAddress, 8);
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results;
    for (auto [type, storage] : llvm::zip_equal(resultTypes, outputs))
      results.push_back(LLVM::LoadOp::create(rewriter, location, type, storage,
                                             outputStorage->alignment));
    rewriter.replaceOpWithMultiple(op, SmallVector<ValueRange>{results});
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class AggregateImportBitstreamConversion final
    : public OpConversionPattern<sim::SimAggregateImportBitstreamOp> {
public:
  AggregateImportBitstreamConversion(const TypeConverter &converter,
                                     MLIRContext *context,
                                     const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimAggregateImportBitstreamOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Type> resultTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               resultTypes)) ||
        adaptor.getInput().empty() || adaptor.getInput().size() > 2 ||
        resultTypes.empty() || resultTypes.size() > 2)
      return failure();
    llvm::DataLayout local(dataLayout.getStringRepresentation());
    llvm::LLVMContext llvmContext;
    FailureOr<analysis::SimulationStorageProperties> inputStorage =
        analysis::getSimulationStorageProperties(op.getInput().getType(), local,
                                                 llvmContext);
    FailureOr<analysis::SimulationStorageProperties> outputStorage =
        analysis::getSimulationStorageProperties(op.getResult().getType(),
                                                 local, llvmContext);
    std::optional<unsigned> inputWidth =
        sim::getPackedWidth(op.getInput().getType());
    std::optional<uint64_t> outputWidth =
        sim::getProvenanceSpan(op.getResult().getType());
    if (failed(inputStorage) || failed(outputStorage) || !inputWidth ||
        !outputWidth ||
        adaptor.getInput().size() !=
            analysis::getSimulationPhysicalStorageCount(*inputStorage) ||
        resultTypes.size() !=
            analysis::getSimulationPhysicalStorageCount(*outputStorage))
      return failure();

    Location location = op.getLoc();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> inputs;
    for (Value input : adaptor.getInput()) {
      Value storage = entryAlloca(rewriter, location, input.getType(), 1,
                                  inputStorage->alignment);
      LLVM::StoreOp::create(rewriter, location, input, storage,
                            inputStorage->alignment);
      inputs.push_back(storage);
    }
    SmallVector<Value> outputs;
    for (Type type : resultTypes)
      outputs.push_back(
          entryAlloca(rewriter, location, type, 1, outputStorage->alignment));
    Value null = LLVM::ZeroOp::create(rewriter, location, pointer);

    StringAttr globalName =
        native::get<native::AggregateBitstreamPlanGlobal>(op);
    if (!globalName)
      return op.emitOpError(
          "aggregate bit-stream plan was not prepared before conversion");
    Value plan = LLVM::AddressOfOp::create(rewriter, location, pointer,
                                           globalName.getValue());
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, location, i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, location, i64, value);
    };
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::AggregateImportBitstream),
            ValueRange{inputs[0], inputs.size() == 2 ? inputs[1] : null,
                       c64(inputStorage->size), c64(*inputWidth),
                       c32(inputStorage->fourState), outputs[0],
                       outputs.size() == 2 ? outputs[1] : null,
                       c64(outputStorage->size), c64(*outputWidth),
                       c32(outputStorage->fourState), plan,
                       c64(op.getPlan().size() * sizeof(int64_t))})
            .getResult();
    Value contextAddress = LLVM::AddressOfOp::create(
        rewriter, location, pointer, "__talos_current_context");
    Value context =
        LLVM::LoadOp::create(rewriter, location, pointer, contextAddress, 8);
    reportManagedStatus(rewriter, location, context, status);
    SmallVector<Value> results;
    for (auto [type, storage] : llvm::zip_equal(resultTypes, outputs))
      results.push_back(LLVM::LoadOp::create(rewriter, location, type, storage,
                                             outputStorage->alignment));
    rewriter.replaceOpWithMultiple(op, SmallVector<ValueRange>{results});
    return success();
  }

private:
  const llvm::DataLayout &dataLayout;
};

class ContainerEqualConversion final
    : public OpConversionPattern<sim::SimContainerEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerEqualOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLeft().size() != 1 || adaptor.getRight().size() != 1)
      return failure();
    Value left =
        managedObjectPointer(rewriter, op.getLoc(), adaptor.getLeft().front());
    Value right =
        managedObjectPointer(rewriter, op.getLoc(), adaptor.getRight().front());
    Value caseEquality = llvmConstant(
        rewriter, op.getLoc(), rewriter.getI32Type(), op.getCaseEquality());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        op, TypeRange{rewriter.getI32Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ContainerEqual),
        ValueRange{left, right, caseEquality});
    return success();
  }
};

class ContainerSwapConversion final
    : public OpConversionPattern<sim::SimContainerSwapOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerSwapOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1 || adaptor.getLeft().size() != 1 ||
        adaptor.getRight().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerSwap),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getContainer().front()),
                       adaptor.getLeft().front(), adaptor.getRight().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class ContainerDeleteConversion final
    : public OpConversionPattern<sim::SimContainerDeleteOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimContainerDeleteOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ContainerDelete),
            managedObjectPointer(rewriter, op.getLoc(),
                                 adaptor.getContainer().front()))
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class QueueDeleteConversion final
    : public OpConversionPattern<sim::SimQueueDeleteOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimQueueDeleteOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getQueue().size() != 1 || adaptor.getIndex().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::QueueDeleteIndex),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getQueue().front()),
                       adaptor.getIndex().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class QueueInsertConversion final
    : public OpConversionPattern<sim::SimQueueInsertOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimQueueInsertOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getQueue().size() != 1 || adaptor.getIndex().size() != 1 ||
        adaptor.getValue().empty() || adaptor.getValue().size() > 2)
      return failure();
    SmallVector<Value> storage;
    for (Value value : adaptor.getValue())
      storage.push_back(getPlaneAddress(rewriter, op.getLoc(),
                                        op.getValue().getType(), value, 8));
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::QueueInsert),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getQueue().front()),
                       adaptor.getIndex().front(), storage.front(), unknown})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class MailboxCreateConversion final
    : public OpConversionPattern<sim::SimMailboxCreateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimMailboxCreateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getBound().size() != 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), i64, value);
    };
    ArrayRef<int64_t> traceOffsets = op.getTraceOffsets();
    Value traceSlots = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!traceOffsets.empty()) {
      std::string name =
          "__talos_mailbox_element_trace_" + std::to_string(op.getTypeId());
      traceSlots =
          LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer, name);
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::MailboxCreateTyped),
            ValueRange{lane, c64(op.getTypeId()),
                       c32(static_cast<uint32_t>(op.getElementKind())),
                       c32(static_cast<uint32_t>(op.getElementFlags())),
                       c64(op.getValueSize()), c64(op.getAlignment()),
                       c64(op.getBitWidth()), traceSlots,
                       c64(traceOffsets.size()), adaptor.getBound().front(),
                       output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), result));
    return success();
  }
};

class MailboxNumConversion final
    : public OpConversionPattern<sim::SimMailboxNumOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimMailboxNumOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMailbox().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value count = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i32, 0), count,
                          4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::MailboxNum),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getMailbox().front()),
                       count})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, count, 4));
    return success();
  }
};

class SemaphoreCreateConversion final
    : public OpConversionPattern<sim::SimSemaphoreCreateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSemaphoreCreateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getKeys().size() != 1)
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SemaphoreCreate),
            ValueRange{lane, adaptor.getKeys().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), result));
    return success();
  }
};

class SemaphorePutConversion final
    : public OpConversionPattern<sim::SimSemaphorePutOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSemaphorePutOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getSemaphore().size() != 1 || adaptor.getKeys().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SemaphorePut),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getSemaphore().front()),
                       adaptor.getKeys().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class SemaphoreTryGetConversion final
    : public OpConversionPattern<sim::SimSemaphoreTryGetOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSemaphoreTryGetOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getSemaphore().size() != 1 || adaptor.getKeys().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value successStorage = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i32, 0),
                          successStorage, 4);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SemaphoreTryGet),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getSemaphore().front()),
                       adaptor.getKeys().front(), successStorage})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value loaded =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, successStorage, 4);
    rewriter.replaceOp(op, LLVM::TruncOp::create(rewriter, op.getLoc(),
                                                 rewriter.getI1Type(), loaded));
    return success();
  }
};

class MailboxTryPutConversion final
    : public OpConversionPattern<sim::SimMailboxTryPutOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimMailboxTryPutOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMailbox().size() != 1 || adaptor.getValue().empty() ||
        adaptor.getValue().size() > 2)
      return failure();
    SmallVector<Value> storage;
    for (Value value : adaptor.getValue())
      storage.push_back(getPlaneAddress(rewriter, op.getLoc(),
                                        op.getValue().getType(), value, 8));
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
    Type i32 = rewriter.getI32Type();
    Value successStorage = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i32, 0),
                          successStorage, 4);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::MailboxTryPut),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getMailbox().front()),
                       storage.front(), unknown, successStorage})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value loaded =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, successStorage, 4);
    rewriter.replaceOp(op, LLVM::TruncOp::create(rewriter, op.getLoc(),
                                                 rewriter.getI1Type(), loaded));
    return success();
  }
};

template <typename Op, bool Remove>
class MailboxTryReadConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMailbox().size() != 1)
      return failure();
    SmallVector<Type> types;
    if (failed(this->getTypeConverter()->convertType(op.getValue().getType(),
                                                     types)) ||
        types.empty() || types.size() > 2)
      return failure();
    SmallVector<Value> storage;
    for (Type type : types) {
      Value zero = zeroNativeValue(rewriter, op.getLoc(), type);
      if (!zero)
        return failure();
      Value slot = entryAlloca(rewriter, op.getLoc(), type, 1, 8);
      LLVM::StoreOp::create(rewriter, op.getLoc(), zero, slot, 8);
      storage.push_back(slot);
    }
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
    Type i32 = rewriter.getI32Type();
    Value present = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i32, 0), present,
                          4);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            SymbolRefAttr::get(
                rewriter.getContext(),
                Remove
                    ? getNativeRuntimeSymbol(NativeRuntimeEntry::MailboxTryGet)
                    : getNativeRuntimeSymbol(
                          NativeRuntimeEntry::MailboxTryPeek)),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getMailbox().front()),
                       storage.front(), unknown, present})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value loaded = LLVM::LoadOp::create(rewriter, op.getLoc(), i32, present, 4);
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back({LLVM::TruncOp::create(
        rewriter, op.getLoc(), rewriter.getI1Type(), loaded)});
    SmallVector<Value> values;
    for (auto [type, slot] : llvm::zip_equal(types, storage))
      values.push_back(
          LLVM::LoadOp::create(rewriter, op.getLoc(), type, slot, 8));
    replacements.push_back(std::move(values));
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }
};

class RandomInitializationEnterConversion final
    : public OpConversionPattern<sim::SimRandomInitializationEnterOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomInitializationEnterOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    rewriter.replaceOp(op, emitRandomInitializationEnter(
                               rewriter, op.getLoc(),
                               adaptor.getExecutionContext().front(), op.getScope()));
    return success();
  }
};

class RandomInitializationLeaveConversion final
    : public OpConversionPattern<sim::SimRandomInitializationLeaveOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomInitializationLeaveOp op,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getActivation().size() != 1)
      return failure();
    emitRandomInitializationLeave(rewriter, op.getLoc(),
                                  adaptor.getExecutionContext().front(),
                                  adaptor.getActivation().front());
    rewriter.eraseOp(op);
    return success();
  }
};

template <typename OpType, NativeRuntimeEntry Entry>
class SourceRandomConversion final : public OpConversionPattern<OpType> {
public:
  using OpConversionPattern<OpType>::OpConversionPattern;
  using Adaptor = typename OpConversionPattern<OpType>::OneToNOpAdaptor;
  LogicalResult
  matchAndRewrite(OpType op, Adaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Location loc = op.getLoc();
    Value context = adaptor.getExecutionContext().front();
    Type i64 = rewriter.getI64Type();
    if constexpr (Entry == NativeRuntimeEntry::RandomSourceEnter) {
      if (op.getResult().hasOneUse()) {
        Operation *next = op->getNextNode();
        Operation *after = next ? next->getNextNode() : nullptr;
        auto leave = dyn_cast_or_null<sim::SimRandomSourceLeaveOp>(after);
        if (leave && leave.getActivation() == op.getResult() &&
            leave.getExecutionContext() == op.getExecutionContext()) {
          Value source = llvmConstant(rewriter, loc, i64, op.getSource());
          if (auto draw = dyn_cast<sim::SimRandomNextOp>(next);
              draw && draw.getExecutionContext() == op.getExecutionContext()) {
            Value output = entryAlloca(rewriter, draw.getLoc(), i64, 1, 8);
            Value status =
                LLVM::CallOp::create(rewriter, draw.getLoc(),
                                     TypeRange{rewriter.getI32Type()},
                                     getNativeRuntimeCallee(
                                         rewriter.getContext(),
                                         NativeRuntimeEntry::RandomSourceNext),
                                     ValueRange{context, source, output})
                    .getResult();
            reportManagedStatus(rewriter, draw.getLoc(), context, status);
            Value loaded =
                LLVM::LoadOp::create(rewriter, draw.getLoc(), i64, output, 8);
            rewriter.replaceOp(draw, loaded);
            rewriter.eraseOp(leave);
            rewriter.eraseOp(op);
            return success();
          }
          if (auto draw = dyn_cast<sim::SimRandomBoundedOp>(next);
              draw && draw.getExecutionContext() == op.getExecutionContext()) {
            Value bound = rewriter.getRemappedValue(draw.getBound());
            if (!bound)
              bound = draw.getBound();
            Value output = entryAlloca(rewriter, draw.getLoc(), i64, 1, 8);
            Value status =
                LLVM::CallOp::create(
                    rewriter, draw.getLoc(), TypeRange{rewriter.getI32Type()},
                    getNativeRuntimeCallee(
                        rewriter.getContext(),
                        NativeRuntimeEntry::RandomSourceBounded),
                    ValueRange{context, source, bound, output})
                    .getResult();
            reportManagedStatus(rewriter, draw.getLoc(), context, status);
            Value loaded =
                LLVM::LoadOp::create(rewriter, draw.getLoc(), i64, output, 8);
            rewriter.replaceOp(draw, loaded);
            rewriter.eraseOp(leave);
            rewriter.eraseOp(op);
            return success();
          }
          if (auto seedOp = dyn_cast<sim::SimRandomSeedOp>(next);
              seedOp &&
              seedOp.getExecutionContext() == op.getExecutionContext()) {
            Value seed = rewriter.getRemappedValue(seedOp.getSeed());
            if (!seed)
              seed = seedOp.getSeed();
            Value status =
                LLVM::CallOp::create(rewriter, seedOp.getLoc(),
                                     TypeRange{rewriter.getI32Type()},
                                     getNativeRuntimeCallee(
                                         rewriter.getContext(),
                                         NativeRuntimeEntry::RandomSourceSeed),
                                     ValueRange{context, source, seed})
                    .getResult();
            reportManagedStatus(rewriter, seedOp.getLoc(), context, status);
            rewriter.eraseOp(seedOp);
            rewriter.eraseOp(leave);
            rewriter.eraseOp(op);
            return success();
          }
        }
      }
    }
    SmallVector<Value, 3> operands{context};
    if constexpr (Entry == NativeRuntimeEntry::RandomSourceLeave) {
      if (adaptor.getActivation().size() != 1)
        return failure();
      operands.push_back(adaptor.getActivation().front());
    } else {
      operands.push_back(llvmConstant(rewriter, loc, i64, op.getSource()));
    }
    Value output;
    if constexpr (Entry == NativeRuntimeEntry::RandomSourceEnter) {
      output = entryAlloca(rewriter, loc, i64, 1, 8);
      operands.push_back(output);
    }
    auto callee = getNativeRuntimeCallee(rewriter.getContext(), Entry);
    Value status = LLVM::CallOp::create(rewriter, loc,
                                        TypeRange{rewriter.getI32Type()},
                                        callee, operands)
                       .getResult();
    reportManagedStatus(rewriter, loc, context, status);
    if constexpr (Entry == NativeRuntimeEntry::RandomSourceEnter)
      rewriter.replaceOp(
          op, LLVM::LoadOp::create(rewriter, loc, i64, output, 8));
    else
      rewriter.eraseOp(op);
    return success();
  }
};

class RandomNextConversion final
    : public OpConversionPattern<sim::SimRandomNextOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomNextOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Value context = adaptor.getExecutionContext().front();
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::RandomNext),
                       ValueRange{context, output})
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(op,
                       LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI64Type(), output, 8));
    return success();
  }
};

class LegacyRandomConversion final
    : public OpConversionPattern<sim::SimLegacyRandomOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimLegacyRandomOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value context = adaptor.getExecutionContext().front();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::RandomLegacy),
                       ValueRange{context, output})
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    return success();
  }
};

class RandomStateConversion final
    : public OpConversionPattern<sim::SimRandomStateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomStateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    Value context = adaptor.getExecutionContext().front();
    Type i64 = rewriter.getI64Type();
    Value snapshot = entryAlloca(rewriter, op.getLoc(), i64, 2, 8);
    Value incrementAddress = byteGEP(rewriter, op.getLoc(), snapshot, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomGetState),
            ValueRange{context, snapshot})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value state = LLVM::LoadOp::create(rewriter, op.getLoc(), i64, snapshot, 8);
    Value increment =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, incrementAddress, 8);
    rewriter.replaceOp(op, ValueRange{state, increment});
    return success();
  }
};

class RandomSetStateConversion final
    : public OpConversionPattern<sim::SimRandomSetStateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomSetStateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getState().size() != 1 ||
        adaptor.getIncrement().size() != 1)
      return failure();
    Value context = adaptor.getExecutionContext().front();
    Type i64 = rewriter.getI64Type();
    Value snapshot = entryAlloca(rewriter, op.getLoc(), i64, 2, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getState().front(),
                          snapshot, 8);
    Value incrementAddress = byteGEP(rewriter, op.getLoc(), snapshot, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getIncrement().front(),
                          incrementAddress, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomSetState),
            ValueRange{context, snapshot})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class SampledReadConversion final
    : public OpConversionPattern<sim::SimSampledReadOp> {
  const DenseMap<Operation *, uint64_t> &offsets;
  const LocalStorageLowering *locals;

  /// Reads a value that lives in memory. It stays in the snapshot, which no
  /// process changes before the next time step, if its place there is known.
  void readIntoMemory(sim::SimSampledReadOp op, Value context, Value source,
                      unsigned width,
                      ConversionPatternRewriter &rewriter) const {
    Location loc = op.getLoc();
    Type i64 = rewriter.getI64Type(),
         pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    SmallVector<Value> buffers = allocateAggregate(rewriter, op.getResult());
    // The runtime writes both planes, also for a two-state value.
    Value unknown =
        buffers.size() == 2
            ? buffers[1]
            : allocatePlaneBuffer(rewriter, loc, (width + 7) / 8,
                                  getLastMemoryUser(op.getResult()));
    auto read = [&] {
      Value status =
          LLVM::CallOp::create(
              rewriter, loc, TypeRange{rewriter.getI32Type()},
              getNativeRuntimeSymbol(NativeRuntimeEntry::SampledRead),
              ValueRange{context, source,
                         llvmConstant(rewriter, loc, i64, width), buffers[0],
                         unknown})
              .getResult();
      reportManagedStatus(rewriter, loc, context, status);
    };
    auto found = offsets.find(op);
    if (found == offsets.end() || found->second % 8) {
      read();
      rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{buffers});
      return;
    }
    SmallVector<Value> planes;
    Value present;
    Value null = LLVM::ZeroOp::create(rewriter, loc, pointer);
    for (unsigned selector = 0; selector != buffers.size(); ++selector) {
      Value index =
          llvmConstant(rewriter, loc, rewriter.getI32Type(), selector);
      Value base = LLVM::CallOp::create(
                       rewriter, loc, TypeRange{pointer},
                       getNativeRuntimeSymbol(NativeRuntimeEntry::SampledPlane),
                       ValueRange{context, index})
                       .getResult();
      Value bound = LLVM::ICmpOp::create(rewriter, loc, LLVM::ICmpPredicate::ne,
                                         base, null);
      present =
          present
              ? LLVM::AndOp::create(rewriter, loc, present, bound).getResult()
              : bound;
      planes.push_back(byteGEP(rewriter, loc, base, found->second / 8));
    }
    Block *head = rewriter.getInsertionBlock();
    Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Block *slow = rewriter.createBlock(head->getParent(), join->getIterator());
    rewriter.setInsertionPointToEnd(head);
    cf::CondBranchOp::create(rewriter, loc, present, join, planes, slow,
                             ValueRange{});
    rewriter.setInsertionPointToEnd(slow);
    read();
    cf::BranchOp::create(rewriter, loc, join, buffers);
    SmallVector<Value> results;
    for (unsigned plane = 0; plane != buffers.size(); ++plane)
      results.push_back(join->addArgument(pointer, loc));
    rewriter.setInsertionPoint(op);
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{results});
  }

public:
  SampledReadConversion(TypeConverter &converter, MLIRContext *context,
                        const DenseMap<Operation *, uint64_t> &offsets,
                        const LocalStorageLowering *locals)
      : OpConversionPattern(converter, context), offsets(offsets),
        locals(locals) {}
  LogicalResult
  matchAndRewrite(sim::SimSampledReadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getSource().size() != 1)
      return failure();
    if (locals && locals->isMemoryValue(op.getResult())) {
      readIntoMemory(op, adaptor.getExecutionContext().front(),
                     adaptor.getSource().front(),
                     *sim::getSampledValueWidth(op.getResult().getType()),
                     rewriter);
      return success();
    }
    SmallVector<Type> types;
    if (failed(
            getTypeConverter()->convertType(op.getResult().getType(), types)) ||
        types.empty() || types.size() > 2)
      return failure();
    // A real variable's snapshot holds its IEEE 754 bit pattern.
    auto real = dyn_cast<FloatType>(types.front());
    auto plane = real ? rewriter.getIntegerType(real.getWidth())
                      : dyn_cast<IntegerType>(types.front());
    if (!plane || (types.size() == 2 && (real || types[1] != plane)))
      return failure();
    Location loc = op.getLoc();
    Value ctx = adaptor.getExecutionContext().front();
    Type i64 = rewriter.getI64Type(),
         pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    bool fourState = types.size() == 2;
    unsigned width = plane.getWidth();
    auto genericRead = [&]() {
      Value value = entryAlloca(rewriter, loc, plane, 1, 1);
      Value unknown = entryAlloca(rewriter, loc, plane, 1, 1);
      Value status =
          LLVM::CallOp::create(
              rewriter, loc, TypeRange{rewriter.getI32Type()},
              getNativeRuntimeSymbol(NativeRuntimeEntry::SampledRead),
              ValueRange{ctx, adaptor.getSource().front(),
                         llvmConstant(rewriter, loc, i64, width), value,
                         unknown})
              .getResult();
      reportManagedStatus(rewriter, loc, ctx, status);
      SmallVector<Value> results{
          LLVM::LoadOp::create(rewriter, loc, plane, value, 1)};
      if (fourState)
        results.push_back(
            LLVM::LoadOp::create(rewriter, loc, plane, unknown, 1));
      return results;
    };
    auto found = offsets.find(op);
    bool oneWord = found != offsets.end() && width <= 64 - found->second % 64;
    SmallVector<Value> results;
    if (found == offsets.end()) {
      results = genericRead();
    } else {
      uint64_t bit = found->second;
      Value word = llvmConstant(rewriter, loc, i64, bit / 64);
      auto extract = [&](Value value, unsigned shift) -> Value {
        if (shift)
          value = LLVM::LShrOp::create(
              rewriter, loc, value,
              llvmConstant(rewriter, loc, value.getType(), shift));
        return value.getType() == plane
                   ? value
                   : LLVM::TruncOp::create(rewriter, loc, plane, value)
                         .getResult();
      };
      auto checkedWords = [&]() {
        SmallVector<Value> values;
        for (unsigned selector = 0; selector != types.size(); ++selector) {
          Value index =
              llvmConstant(rewriter, loc, rewriter.getI32Type(), selector);
          Value value =
              LLVM::CallOp::create(
                  rewriter, loc, TypeRange{i64},
                  getNativeRuntimeSymbol(NativeRuntimeEntry::SampledWord),
                  ValueRange{ctx, word, index})
                  .getResult();
          values.push_back(extract(value, bit % 64));
        }
        return values;
      };
      // Both planes belong to the same Preponed snapshot (1800-2023
      // 16.5.1). Select the view once for this read, including a wide or
      // unaligned slice. Missing planes take the checked path at this site.
      SmallVector<Value> bases;
      Value present;
      Value null = LLVM::ZeroOp::create(rewriter, loc, pointer);
      for (unsigned selector = 0; selector != types.size(); ++selector) {
        Value index =
            llvmConstant(rewriter, loc, rewriter.getI32Type(), selector);
        Value base =
            LLVM::CallOp::create(
                rewriter, loc, TypeRange{pointer},
                getNativeRuntimeSymbol(NativeRuntimeEntry::SampledPlane),
                ValueRange{ctx, index})
                .getResult();
        bases.push_back(base);
        Value bound = LLVM::ICmpOp::create(
            rewriter, loc, LLVM::ICmpPredicate::ne, base, null);
        present = present ? LLVM::AndOp::create(rewriter, loc, present, bound)
                                .getResult()
                          : bound;
      }
      Block *head = rewriter.getInsertionBlock();
      Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Region *region = head->getParent();
      Block *fast = rewriter.createBlock(region, join->getIterator());
      Block *slow = rewriter.createBlock(region, join->getIterator());
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, loc, present, fast, slow);

      rewriter.setInsertionPointToEnd(fast);
      SmallVector<Value> direct;
      for (Value base : bases) {
        Value source;
        Type span;
        unsigned shift;
        if (oneWord) {
          span = i64;
          shift = bit % 64;
          source = LLVM::GEPOp::create(rewriter, loc, pointer, i64, base,
                                       ValueRange{word});
        } else {
          shift = bit % 8;
          span = rewriter.getIntegerType(((shift + width + 7) / 8) * 8);
          source = byteGEP(rewriter, loc, base, bit / 8);
        }
        Value value = LLVM::LoadOp::create(rewriter, loc, span, source,
                                           oneWord ? 8 : 1);
        direct.push_back(extract(value, shift));
      }
      cf::BranchOp::create(rewriter, loc, join, direct);
      rewriter.setInsertionPointToEnd(slow);
      cf::BranchOp::create(rewriter, loc, join,
                           oneWord ? checkedWords() : genericRead());
      for (unsigned i = 0; i != types.size(); ++i)
        results.push_back(join->addArgument(plane, loc));
      rewriter.setInsertionPoint(op);
    }
    if (real)
      results[0] = LLVM::BitcastOp::create(rewriter, loc, real, results[0]);
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{results});
    return success();
  }
};

class SampledHistoryConversion final
    : public OpConversionPattern<sim::SimSampledHistoryOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSampledHistoryOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getCurrent().empty() ||
        adaptor.getCurrent().size() > 2 || adaptor.getGate().size() != 1)
      return failure();
    SmallVector<Type> resultTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               resultTypes)) ||
        resultTypes.empty() || resultTypes.size() > 2)
      return failure();
    auto plane = dyn_cast<IntegerType>(resultTypes.front());
    if (!plane || adaptor.getCurrent().front().getType() != plane ||
        (adaptor.getCurrent().size() == 2 &&
         adaptor.getCurrent()[1].getType() != plane) ||
        (resultTypes.size() == 2 && resultTypes[1] != plane))
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value null = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    Value currentValue = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getCurrent().front(),
                          currentValue, 1);
    Value currentUnknown = null;
    if (resultTypes.size() == 2) {
      currentUnknown = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
      Value unknown = adaptor.getCurrent().size() == 2
                          ? adaptor.getCurrent()[1]
                          : llvmConstant(rewriter, op.getLoc(), plane, 0);
      LLVM::StoreOp::create(rewriter, op.getLoc(), unknown, currentUnknown, 1);
    }
    Value outputValue = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    Value outputUnknown = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), value);
    };
    Value gate =
        LLVM::ZExtOp::create(rewriter, op.getLoc(), rewriter.getI32Type(),
                             adaptor.getGate().front());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SampledHistory),
            ValueRange{adaptor.getExecutionContext().front(), c64(op.getId()),
                       c64(plane.getWidth()), c64(op.getDepth()),
                       c32(resultTypes.size() == 2), gate, currentValue,
                       currentUnknown, outputValue, outputUnknown})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), adaptor.getExecutionContext().front(),
                        status);
    SmallVector<Value> results{
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, outputValue, 1)};
    if (resultTypes.size() == 2)
      results.push_back(
          LLVM::LoadOp::create(rewriter, op.getLoc(), plane, outputUnknown, 1));
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{results});
    return success();
  }
};

class ClockedSampleUpdateConversion final
    : public OpConversionPattern<sim::SimClockedSampleUpdateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimClockedSampleUpdateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getCurrent().empty() ||
        adaptor.getCurrent().size() > 2 || adaptor.getGate().size() != 1)
      return failure();
    auto plane = dyn_cast<IntegerType>(adaptor.getCurrent().front().getType());
    if (!plane || (adaptor.getCurrent().size() == 2 &&
                   adaptor.getCurrent()[1].getType() != plane))
      return failure();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value null = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    Value currentValue = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getCurrent().front(),
                          currentValue, 1);
    Value currentUnknown = null;
    if (adaptor.getCurrent().size() == 2) {
      currentUnknown = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
      LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getCurrent()[1],
                            currentUnknown, 1);
    }
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), value);
    };
    Value gate =
        LLVM::ZExtOp::create(rewriter, op.getLoc(), rewriter.getI32Type(),
                             adaptor.getGate().front());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ClockedSampleUpdate),
            ValueRange{adaptor.getExecutionContext().front(), c64(op.getId()),
                       c64(plane.getWidth()), c64(op.getDepth()),
                       c32(adaptor.getCurrent().size() == 2), gate,
                       currentValue, currentUnknown})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), adaptor.getExecutionContext().front(),
                        status);
    rewriter.eraseOp(op);
    return success();
  }
};

class ClockedSampleReadConversion final
    : public OpConversionPattern<sim::SimClockedSampleReadOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimClockedSampleReadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1)
      return failure();
    SmallVector<Type> resultTypes;
    if (failed(getTypeConverter()->convertType(op.getResult().getType(),
                                               resultTypes)) ||
        resultTypes.empty() || resultTypes.size() > 2)
      return failure();
    auto plane = dyn_cast<IntegerType>(resultTypes.front());
    if (!plane || (resultTypes.size() == 2 && resultTypes[1] != plane))
      return failure();
    Value outputValue = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    Value outputUnknown = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), value);
    };
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ClockedSampleRead),
            ValueRange{adaptor.getExecutionContext().front(), c64(op.getId()),
                       c64(plane.getWidth()), c64(op.getDepth()),
                       c64(op.getAge() | (op.getStrictlyPrior()
                                              ? TALOS_RT_SAMPLE_STRICTLY_PRIOR
                                              : 0)),
                       c32(resultTypes.size() == 2), outputValue,
                       outputUnknown})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), adaptor.getExecutionContext().front(),
                        status);
    SmallVector<Value> results{
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, outputValue, 1)};
    if (resultTypes.size() == 2)
      results.push_back(
          LLVM::LoadOp::create(rewriter, op.getLoc(), plane, outputUnknown, 1));
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{results});
    return success();
  }
};

class RandomSeedConversion final
    : public OpConversionPattern<sim::SimRandomSeedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomSeedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getSeed().size() != 1)
      return failure();
    Value context = adaptor.getExecutionContext().front();
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::RandomSeed),
                       ValueRange{context, adaptor.getSeed().front()})
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class RandomBoundedConversion final
    : public OpConversionPattern<sim::SimRandomBoundedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomBoundedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getBound().size() != 1)
      return failure();
    Value context = adaptor.getExecutionContext().front();
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomBounded),
            ValueRange{context, adaptor.getBound().front(), output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(op,
                       LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI64Type(), output, 8));
    return success();
  }
};

class RandomDistributionConversion final
    : public OpConversionPattern<sim::SimRandomDistributionOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomDistributionOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getSeed().size() != 1 ||
        adaptor.getFirst().size() != 1 || adaptor.getSecond().size() != 1)
      return failure();
    Type i32 = rewriter.getI32Type();
    Value context = adaptor.getExecutionContext().front();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value nextSeed = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomDistribution),
            ValueRange{
                context,
                llvmConstant(rewriter, op.getLoc(), i32,
                             static_cast<uint32_t>(op.getDistribution())),
                adaptor.getSeed().front(), adaptor.getFirst().front(),
                adaptor.getSecond().front(), output, nextSeed})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, ValueRange{
                LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4),
                LLVM::LoadOp::create(rewriter, op.getLoc(), i32, nextSeed, 4)});
    return success();
  }
};

class StochasticQueueConversion final
    : public OpConversionPattern<sim::SimStochasticQueueOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStochasticQueueOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getId().size() != 2 ||
        adaptor.getFirst().size() != 2 || adaptor.getSecond().size() != 2)
      return failure();
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Value context = adaptor.getExecutionContext().front();
    Value primaryValue = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value primaryUnknown = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value secondaryValue = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value secondaryUnknown = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value queueStatus = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value runtimeStatus =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StochasticQueue),
            ValueRange{
                context,
                llvmConstant(rewriter, op.getLoc(), i32,
                             static_cast<uint32_t>(op.getAction())),
                adaptor.getId()[0], adaptor.getId()[1], adaptor.getFirst()[0],
                adaptor.getFirst()[1], adaptor.getSecond()[0],
                adaptor.getSecond()[1],
                llvmConstant(rewriter, op.getLoc(), i64, op.getUnitScale()),
                primaryValue, primaryUnknown, secondaryValue, secondaryUnknown,
                queueStatus})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, runtimeStatus);
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back(
        {LLVM::LoadOp::create(rewriter, op.getLoc(), i64, primaryValue, 8),
         LLVM::LoadOp::create(rewriter, op.getLoc(), i64, primaryUnknown, 8)});
    replacements.push_back(
        {LLVM::LoadOp::create(rewriter, op.getLoc(), i64, secondaryValue, 8),
         LLVM::LoadOp::create(rewriter, op.getLoc(), i64, secondaryUnknown,
                              8)});
    replacements.push_back(
        {LLVM::LoadOp::create(rewriter, op.getLoc(), i32, queueStatus, 4)});
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }
};

class RandomCycleNextConversion final
    : public OpConversionPattern<sim::SimRandomCycleNextOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomCycleNextOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getKey().size() != 1 || adaptor.getPosition().size() != 1 ||
        op.getWidth() == 0 || op.getWidth() > 32)
      return failure();
    Type i64 = rewriter.getI64Type();
    Value nextPosition = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value value = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomCycleNext),
            ValueRange{adaptor.getKey().front(), adaptor.getPosition().front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI32Type(), op.getWidth()),
                       nextPosition, value})
            .getResult();
    Type statusType = runtime::StatusType::get(rewriter.getContext());
    Value runtimeStatus = runtime::RTStatusFromBitsOp::create(
        rewriter, op.getLoc(), statusType, status);
    sim::SimStatusCheckOp::create(rewriter, op.getLoc(), runtimeStatus);
    rewriter.replaceOp(
        op,
        ValueRange{
            LLVM::LoadOp::create(rewriter, op.getLoc(), i64, nextPosition, 8),
            LLVM::LoadOp::create(rewriter, op.getLoc(), i64, value, 8)});
    return success();
  }
};

class RandomRealToRankConversion final
    : public OpConversionPattern<sim::SimRandomRealToRankOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomRealToRankOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getValue().size() != 1)
      return failure();
    auto rankType = cast<IntegerType>(op.getRank().getType());
    uint64_t count = (rankType.getWidth() + 63) / 64;
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Value words = entryAlloca(rewriter, op.getLoc(), i64, count, 8);
    Value zero = llvmConstant(rewriter, op.getLoc(), i64, 0);
    for (uint64_t index = 0; index != count; ++index)
      LLVM::StoreOp::create(rewriter, op.getLoc(), zero,
                            byteGEP(rewriter, op.getLoc(), words, index * 8),
                            8);
    StringRef name =
        op.getValue().getType().isF32()
            ? getNativeRuntimeSymbol(NativeRuntimeEntry::RandomReal32ToRank)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::RandomReal64ToRank);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            SymbolRefAttr::get(rewriter.getContext(), name),
            ValueRange{adaptor.getValue().front(), words,
                       llvmConstant(rewriter, op.getLoc(), i64, count)})
            .getResult();
    // Nonfinite source state has no numeric coordinate. Preserve a zero
    // placeholder, report false, and let its frozen IEEE payload remain state.
    Value nonfinite = LLVM::ICmpOp::create(
        rewriter, op.getLoc(), LLVM::ICmpPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, TALOS_RT_INVALID_ARGUMENT));
    Value checked = LLVM::SelectOp::create(
        rewriter, op.getLoc(), nonfinite,
        llvmConstant(rewriter, op.getLoc(), i32, TALOS_RT_OK), status);
    Value runtimeStatus = runtime::RTStatusFromBitsOp::create(
        rewriter, op.getLoc(), runtime::StatusType::get(rewriter.getContext()),
        checked);
    sim::SimStatusCheckOp::create(rewriter, op.getLoc(), runtimeStatus);
    Value rank = llvmConstant(rewriter, op.getLoc(), rankType, 0);
    for (uint64_t index = 0; index != count; ++index) {
      Value word = LLVM::LoadOp::create(
          rewriter, op.getLoc(), i64,
          byteGEP(rewriter, op.getLoc(), words, index * 8), 8);
      word = LLVM::ZExtOp::create(rewriter, op.getLoc(), rankType, word);
      if (index)
        word = arith::ShLIOp::create(
            rewriter, op.getLoc(), word,
            llvmConstant(rewriter, op.getLoc(), rankType, index * 64));
      rank = arith::OrIOp::create(rewriter, op.getLoc(), rank, word);
    }
    Value finite = LLVM::ICmpOp::create(
        rewriter, op.getLoc(), LLVM::ICmpPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, TALOS_RT_OK));
    rewriter.replaceOp(op, ValueRange{rank, finite});
    return success();
  }
};

class RandomRealFromRankConversion final
    : public OpConversionPattern<sim::SimRandomRealFromRankOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomRealFromRankOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getRank().size() != 1)
      return failure();
    Value rank = adaptor.getRank().front();
    auto rankType = dyn_cast<IntegerType>(rank.getType());
    if (!rankType)
      return failure();
    uint64_t count = (rankType.getWidth() + 63) / 64;
    Type i64 = rewriter.getI64Type();
    Value words = entryAlloca(rewriter, op.getLoc(), i64, count, 8);
    for (uint64_t index = 0; index != count; ++index) {
      Value word = rank;
      if (index)
        word = arith::ShRUIOp::create(
            rewriter, op.getLoc(), word,
            llvmConstant(rewriter, op.getLoc(), rankType, index * 64));
      word = LLVM::TruncOp::create(rewriter, op.getLoc(), i64, word);
      LLVM::StoreOp::create(rewriter, op.getLoc(), word,
                            byteGEP(rewriter, op.getLoc(), words, index * 8),
                            8);
    }
    Type valueType = op.getValue().getType();
    Value output = entryAlloca(rewriter, op.getLoc(), valueType, 1, 8);
    StringRef name =
        valueType.isF32()
            ? getNativeRuntimeSymbol(NativeRuntimeEntry::RandomReal32FromRank)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::RandomReal64FromRank);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), name),
            ValueRange{words, llvmConstant(rewriter, op.getLoc(), i64, count),
                       output})
            .getResult();
    Value runtimeStatus = runtime::RTStatusFromBitsOp::create(
        rewriter, op.getLoc(), runtime::StatusType::get(rewriter.getContext()),
        status);
    sim::SimStatusCheckOp::create(rewriter, op.getLoc(), runtimeStatus);
    Value value =
        LLVM::LoadOp::create(rewriter, op.getLoc(), valueType, output, 8);
    rewriter.replaceOp(op, value);
    return success();
  }
};

class RandomSolveConversion final
    : public OpConversionPattern<sim::SimRandomSolveOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimRandomSolveOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getStart().size() != 1 ||
        adaptor.getMutableMask().size() != 1 ||
        adaptor.getConstraintMask().size() != 1 ||
        adaptor.getMaxAttempts().size() != 1 ||
        adaptor.getRngState().size() != 1 ||
        adaptor.getRngIncrement().size() != 1)
      return failure();
    SmallVector<Value> captures = flatten(adaptor.getCaptures());
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    StringRef program = op.getProgram();
    std::string name =
        "__talos_random_program_" + llvm::utohexstr(llvm::hash_value(program));
    Value programAddress =
        LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer, name);

    Value captureAddress = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!captures.empty()) {
      captureAddress =
          entryAlloca(rewriter, op.getLoc(), i64, captures.size(), 8);
      for (auto [index, capture] : llvm::enumerate(captures))
        LLVM::StoreOp::create(
            rewriter, op.getLoc(), capture,
            byteGEP(rewriter, op.getLoc(), captureAddress, index * 8), 8);
    }
    Value assignment = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value successStorage = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value nextRngState = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value context = adaptor.getExecutionContext().front();
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), i64, value);
    };
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::RandomSolveModesState),
            ValueRange{
                context, programAddress, c64(program.size()),
                adaptor.getStart().front(), adaptor.getMutableMask().front(),
                adaptor.getConstraintMask().front(),
                adaptor.getMaxAttempts().front(), adaptor.getRngState().front(),
                adaptor.getRngIncrement().front(), captureAddress,
                c64(captures.size()), assignment, successStorage, nextRngState})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, assignment, 8);
    Value successValue = LLVM::TruncOp::create(
        rewriter, op.getLoc(), rewriter.getI1Type(),
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, successStorage, 4));
    Value nextState =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, nextRngState, 8);
    rewriter.replaceOp(op, ValueRange{result, successValue, nextState});
    return success();
  }
};

template <typename Op>
class RandomPlanWideConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 || adaptor.getStart().size() != 1 ||
        adaptor.getMutableMask().size() != 1 ||
        adaptor.getConstraintMask().size() != 1 ||
        adaptor.getRngState().size() != 1 ||
        adaptor.getRngIncrement().size() != 1)
      return failure();
    if constexpr (!std::is_same_v<Op, sim::SimRandomCycleSampleOp>) {
      if (adaptor.getMaxAttempts().size() != 1)
        return failure();
    } else {
      if (adaptor.getKey().size() != 1 || adaptor.getPosition().size() != 1 ||
          adaptor.getDomain().size() != 1 ||
          adaptor.getFieldOffset().size() != 1 ||
          adaptor.getFieldWidth().size() != 1)
        return failure();
    }
    auto assignmentType =
        dyn_cast<IntegerType>(adaptor.getStart().front().getType());
    if (!assignmentType ||
        adaptor.getMutableMask().front().getType() != assignmentType)
      return failure();
    SmallVector<Value> captures = flatten(adaptor.getCaptures());
    if (captures.size() != op.getCaptures().size())
      return failure();
    for (Value capture : captures)
      if (!isa<IntegerType>(capture.getType()))
        return failure();

    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    StringRef program = op.getProgram();
    std::string name =
        "__talos_random_program_" + llvm::utohexstr(llvm::hash_value(program));
    Value programAddress =
        LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer, name);
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), i64, value);
    };

    uint64_t assignmentWords =
        (static_cast<uint64_t>(assignmentType.getWidth()) + 63) / 64;
    Value startAddress =
        entryAlloca(rewriter, op.getLoc(), i64, assignmentWords, 8);
    Value mutableAddress =
        entryAlloca(rewriter, op.getLoc(), i64, assignmentWords, 8);
    auto storeWords = [&](Value value, Value address, uint64_t firstWord) {
      auto type = cast<IntegerType>(value.getType());
      uint64_t words = (static_cast<uint64_t>(type.getWidth()) + 63) / 64;
      for (uint64_t index = 0; index != words; ++index) {
        Value word = value;
        if (index != 0)
          word = arith::ShRUIOp::create(
              rewriter, op.getLoc(), word,
              llvmConstant(rewriter, op.getLoc(), type, index * 64));
        if (type.getWidth() > 64)
          word = LLVM::TruncOp::create(rewriter, op.getLoc(), i64, word);
        else if (type.getWidth() < 64)
          word = LLVM::ZExtOp::create(rewriter, op.getLoc(), i64, word);
        LLVM::StoreOp::create(rewriter, op.getLoc(), word,
                              byteGEP(rewriter, op.getLoc(), address,
                                      (firstWord + index) * sizeof(uint64_t)),
                              8);
      }
      return words;
    };
    storeWords(adaptor.getStart().front(), startAddress, 0);
    storeWords(adaptor.getMutableMask().front(), mutableAddress, 0);

    uint64_t captureWordCount = 0;
    Value captureWidthsAddress =
        LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!captures.empty())
      captureWidthsAddress =
          entryAlloca(rewriter, op.getLoc(), i32, captures.size(), 4);
    for (Value capture : captures)
      captureWordCount +=
          (static_cast<uint64_t>(
               cast<IntegerType>(capture.getType()).getWidth()) +
           63) /
          64;
    Value captureAddress = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (captureWordCount != 0) {
      captureAddress =
          entryAlloca(rewriter, op.getLoc(), i64, captureWordCount, 8);
      uint64_t firstWord = 0;
      for (auto [index, capture] : llvm::enumerate(captures)) {
        auto captureType = cast<IntegerType>(capture.getType());
        LLVM::StoreOp::create(
            rewriter, op.getLoc(),
            llvmConstant(rewriter, op.getLoc(), i32, captureType.getWidth()),
            byteGEP(rewriter, op.getLoc(), captureWidthsAddress,
                    index * sizeof(uint32_t)),
            4);
        firstWord += storeWords(capture, captureAddress, firstWord);
      }
    }

    Value assignmentAddress =
        entryAlloca(rewriter, op.getLoc(), i64, assignmentWords, 8);
    Value successStorage = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value nextRngState = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value context = adaptor.getExecutionContext().front();
    SmallVector<Value> arguments{context,
                                 programAddress,
                                 c64(program.size()),
                                 startAddress,
                                 mutableAddress,
                                 c64(assignmentWords),
                                 adaptor.getConstraintMask().front()};
    if constexpr (!std::is_same_v<Op, sim::SimRandomCycleSampleOp>)
      arguments.push_back(adaptor.getMaxAttempts().front());
    arguments.append(
        {adaptor.getRngState().front(), adaptor.getRngIncrement().front()});
    Value nextKey, nextPosition, nextDomain;
    StringRef functionName =
        getNativeRuntimeSymbol(NativeRuntimeEntry::RandomSolveWideModesState);
    if constexpr (std::is_same_v<Op, sim::SimRandomCycleSampleOp>) {
      functionName =
          getNativeRuntimeSymbol(NativeRuntimeEntry::RandomCycleSample);
      arguments.append({adaptor.getKey().front(), adaptor.getPosition().front(),
                        adaptor.getDomain().front(),
                        adaptor.getFieldOffset().front(),
                        adaptor.getFieldWidth().front()});
      nextKey = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
      nextPosition = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
      nextDomain = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    }
    arguments.append({captureAddress, c64(captureWordCount),
                      captureWidthsAddress, c64(captures.size()),
                      assignmentAddress, successStorage, nextRngState});
    Value remainingAddress, completeStorage;
    if constexpr (std::is_same_v<Op, sim::SimRandomFunctionStageOp>) {
      functionName =
          getNativeRuntimeSymbol(NativeRuntimeEntry::RandomFunctionStage);
      remainingAddress =
          entryAlloca(rewriter, op.getLoc(), i64, assignmentWords, 8);
      completeStorage = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
      arguments.append({remainingAddress, completeStorage});
    }
    if constexpr (std::is_same_v<Op, sim::SimRandomCycleSampleOp>)
      arguments.append({nextKey, nextPosition, nextDomain});
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            SymbolRefAttr::get(rewriter.getContext(), functionName), arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);

    auto loadWords = [&](Value address) -> Value {
      Value result =
          arith::ConstantOp::create(rewriter, op.getLoc(), assignmentType,
                                    rewriter.getIntegerAttr(assignmentType, 0));
      for (uint64_t index = 0; index != assignmentWords; ++index) {
        Value word = LLVM::LoadOp::create(
            rewriter, op.getLoc(), i64,
            byteGEP(rewriter, op.getLoc(), address, index * sizeof(uint64_t)),
            8);
        if (assignmentType.getWidth() > 64)
          word =
              LLVM::ZExtOp::create(rewriter, op.getLoc(), assignmentType, word);
        else if (assignmentType.getWidth() < 64)
          word = LLVM::TruncOp::create(rewriter, op.getLoc(), assignmentType,
                                       word);
        if (index != 0)
          word = arith::ShLIOp::create(
              rewriter, op.getLoc(), word,
              llvmConstant(rewriter, op.getLoc(), assignmentType, index * 64));
        result = arith::OrIOp::create(rewriter, op.getLoc(), result, word);
      }
      return result;
    };
    Value result = loadWords(assignmentAddress);
    Value successValue = LLVM::TruncOp::create(
        rewriter, op.getLoc(), rewriter.getI1Type(),
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, successStorage, 4));
    Value nextState =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, nextRngState, 8);
    SmallVector<Value> results{result, successValue, nextState};
    if constexpr (std::is_same_v<Op, sim::SimRandomFunctionStageOp>) {
      Value completeValue = LLVM::TruncOp::create(
          rewriter, op.getLoc(), rewriter.getI1Type(),
          LLVM::LoadOp::create(rewriter, op.getLoc(), i32, completeStorage, 4));
      results.append({loadWords(remainingAddress), completeValue});
    }
    if constexpr (std::is_same_v<Op, sim::SimRandomCycleSampleOp>)
      for (Value address : {nextKey, nextPosition, nextDomain})
        results.push_back(
            LLVM::LoadOp::create(rewriter, op.getLoc(), i64, address, 8));
    rewriter.replaceOp(op, results);
    return success();
  }
};

using RandomSolveWideConversion =
    RandomPlanWideConversion<sim::SimRandomSolveWideOp>;
using RandomFunctionStageConversion =
    RandomPlanWideConversion<sim::SimRandomFunctionStageOp>;
using RandomCycleSampleConversion =
    RandomPlanWideConversion<sim::SimRandomCycleSampleOp>;

template <typename Op>
class ContainerReadConversion final : public OpConversionPattern<Op> {
public:
  ContainerReadConversion(const TypeConverter &converter, MLIRContext *context,
                          const PrivateQueueAccesses &accesses,
                          const LocalStorageLowering *locals)
      : OpConversionPattern<Op>(converter, context), accesses(accesses),
        locals(locals) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1 || adaptor.getIndex().size() != 1)
      return failure();
    SmallVector<Type> types;
    if (failed(this->getTypeConverter()->convertType(op.getResult().getType(),
                                                     types)) ||
        types.empty() || types.size() > 2)
      return failure();
    SmallVector<Value> storage =
        allocateReadBuffers(rewriter, locals, op.getResult(), 0xff);
    bool inMemory = !storage.empty();
    SmallVector<uint64_t> byteSizes(
        storage.size(),
        llvm::divideCeil(nativeStateWidth(op.getResult().getType()).value_or(0),
                         8u));
    for (auto [index, type] :
         llvm::enumerate(inMemory ? ArrayRef<Type>() : ArrayRef(types))) {
      Value initial = zeroNativeValue(rewriter, op.getLoc(), type);
      uint64_t byteSize = 0;
      if (auto integer = dyn_cast<IntegerType>(type)) {
        byteSize = (integer.getWidth() + 7) / 8;
        if (index == 1 || isa<sim::EventType>(op.getResult().getType()))
          initial = arith::ConstantOp::create(
              rewriter, op.getLoc(), type,
              rewriter.getIntegerAttr(integer,
                                      APInt::getAllOnes(integer.getWidth())));
      } else if (auto floating = dyn_cast<FloatType>(type)) {
        byteSize = floating.getWidth() / 8;
      }
      if (!initial || byteSize == 0)
        return failure();
      Value slot = entryAlloca(rewriter, op.getLoc(), type, 1, 8);
      LLVM::StoreOp::create(rewriter, op.getLoc(), initial, slot, 8);
      storage.push_back(slot);
      byteSizes.push_back(byteSize);
    }
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
    constexpr NativeRuntimeEntry ordinaryEntry =
        std::is_same_v<Op, sim::SimQueuePopOp>
            ? NativeRuntimeEntry::QueueReadDeleteChecked
            : NativeRuntimeEntry::ContainerReadChecked;
    auto callee = getContainerCallee(op, op.getContainer(), ordinaryEntry,
                                      accesses);
    if (!callee)
      return failure();
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()}, callee,
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getContainer().front()),
                       adaptor.getIndex().front(), storage.front(),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), byteSizes.front()),
                       unknown,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(),
                                    storage.size() == 2 ? byteSizes[1] : 0)})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), Value{}, status);
    SmallVector<Value> values;
    if (inMemory)
      values = storage;
    else
      for (auto [type, slot] : llvm::zip_equal(types, storage))
        values.push_back(
            LLVM::LoadOp::create(rewriter, op.getLoc(), type, slot, 8));
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back(std::move(values));
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }

private:
  const PrivateQueueAccesses &accesses;
  const LocalStorageLowering *locals;
};

template <typename Op>
class ContainerWriteConversion final : public OpConversionPattern<Op> {
public:
  ContainerWriteConversion(const TypeConverter &converter, MLIRContext *context,
                           const PrivateQueueAccesses &accesses)
      : OpConversionPattern<Op>(converter, context), accesses(accesses) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getContainer().size() != 1 || adaptor.getValue().empty() ||
        adaptor.getValue().size() > 2)
      return failure();
    Location loc = op.getLoc();
    SmallVector<Value> storage;
    for (Value value : adaptor.getValue())
      storage.push_back(
          getPlaneAddress(rewriter, loc, op.getValue().getType(), value, 8));
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, loc, pointer));
    auto [context, lane] = managedContextAndLane(rewriter, loc);
    Value container =
        managedObjectPointer(rewriter, loc, adaptor.getContainer().front());
    FlatSymbolRefAttr callee;
    SmallVector<Value> arguments{lane, container};
    if constexpr (std::is_same_v<Op, sim::SimQueuePushBackOp>) {
      callee = getContainerCallee(op, op.getContainer(),
                                  NativeRuntimeEntry::QueuePush, accesses);
      if (!callee)
        return failure();
      Value front = llvmConstant(rewriter, loc, rewriter.getI32Type(), 0);
      arguments.append({front, storage.front(), unknown});
    } else {
      if (adaptor.getIndex().size() != 1)
        return failure();
      callee = getNativeRuntimeCallee(
          rewriter.getContext(), NativeRuntimeEntry::ContainerWriteElement);
      Value index = adaptor.getIndex().front();
      Value nullKey = LLVM::ZeroOp::create(rewriter, loc, pointer);
      Type i32 = rewriter.getI32Type();
      Type i64 = rewriter.getI64Type();
      uint32_t staticFlags =
          op.getOwned() ? TALOS_RT_CONTAINER_WRITE_OWNED : 0u;
      Value planeSize = llvmConstant(rewriter, loc, i64, 0);
      Value flags = llvmConstant(rewriter, loc, i32, staticFlags);
      arguments.append(
          {index, nullKey, storage.front(), unknown, planeSize, flags});
    }
    Value status = LLVM::CallOp::create(rewriter, loc,
                                        TypeRange{rewriter.getI32Type()},
                                        callee, arguments)
                       .getResult();
    reportManagedStatus(rewriter, loc, context, status);
    rewriter.eraseOp(op);
    return success();
  }

private:
  const PrivateQueueAccesses &accesses;
};

template <typename Op>
class BoxCastConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op, typename Op::Adaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOp(op, adaptor.getInput());
    return success();
  }
};

class BoxBindTypeConversion final
    : public OpConversionPattern<sim::SimBoxBindTypeOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimBoxBindTypeOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto id = native::get<native::BoxTypeId>(op);
    if (!id || adaptor.getInput().size() != 1)
      return rewriter.notifyMatchFailure(op,
                                         "missing verified box descriptor ID");
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::BoxBindType),
            ValueRange{context,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getInput().front()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), id.getInt())})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class BoxIsTypeConversion final
    : public OpConversionPattern<sim::SimBoxIsTypeOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimBoxIsTypeOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    Value result =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::BoxIsType),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getInput().front()),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), op.getTypeId())})
            .getResult();
    rewriter.replaceOp(op,
                       arith::TruncIOp::create(rewriter, op.getLoc(),
                                               rewriter.getI1Type(), result));
    return success();
  }
};

} // namespace

void populateManagedContainerToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const llvm::DataLayout &dataLayout,
    const DenseMap<Operation *, uint64_t> &sampledOffsets,
    const PrivateQueueAccesses &privateQueueAccesses,
    const LocalStorageLowering *locals) {
  MLIRContext *context = patterns.getContext();
  patterns.add<
      ContainerCreateLikeConversion, ContainerCreateConversion,
      ContainerCloneConversion, ContainerEqualConversion,
      ContainerSwapConversion, ContainerDeleteConversion, QueueDeleteConversion,
      QueueInsertConversion, MailboxCreateConversion, MailboxNumConversion,
      MailboxTryPutConversion, SemaphoreCreateConversion,
      SemaphorePutConversion, SemaphoreTryGetConversion,
      MailboxTryReadConversion<sim::SimMailboxTryPeekOp, false>,
      MailboxTryReadConversion<sim::SimMailboxTryGetOp, true>,
      BoxCastConversion<sim::SimBoxPackOp>,
      BoxCastConversion<sim::SimBoxCastOp>, BoxIsTypeConversion,
      BoxBindTypeConversion, RandomInitializationEnterConversion,
      RandomInitializationLeaveConversion,
      SourceRandomConversion<sim::SimRandomReserveSourceOp,
                             NativeRuntimeEntry::RandomReserveSource>,
      SourceRandomConversion<sim::SimRandomSourceEnterOp,
                             NativeRuntimeEntry::RandomSourceEnter>,
      SourceRandomConversion<sim::SimRandomSourceLeaveOp,
                             NativeRuntimeEntry::RandomSourceLeave>,
      RandomNextConversion, LegacyRandomConversion, RandomStateConversion,
      RandomSetStateConversion, RandomSeedConversion, RandomBoundedConversion,
      RandomDistributionConversion, StochasticQueueConversion,
      RandomCycleNextConversion, RandomSolveConversion>(converter, context);
  patterns.add<ContainerReadConversion<sim::SimContainerReadOp>,
               ContainerReadConversion<sim::SimQueuePopOp>>(
      converter, context, privateQueueAccesses, locals);
  patterns.add<ContainerSizeConversion,
               ContainerWriteConversion<sim::SimContainerWriteOp>,
               ContainerWriteConversion<sim::SimQueuePushBackOp>>(
      converter, context, privateQueueAccesses);
  patterns.add<ContainerImportFixedConversion>(converter, context, dataLayout);
  patterns.add<ContainerExportFixedConversion>(converter, context, dataLayout,
                                               locals);
  patterns.add<
      ContainerExportBitstreamConversion, RecursiveExportBitstreamConversion,
      AggregateExportBitstreamConversion, AggregateImportBitstreamConversion>(
      converter, context, dataLayout);
  patterns.add<RandomSolveWideConversion, RandomFunctionStageConversion,
               RandomCycleSampleConversion, RandomRealToRankConversion,
               RandomRealFromRankConversion, SampledHistoryConversion,
               ClockedSampleUpdateConversion, ClockedSampleReadConversion>(
      converter, context);
  patterns.add<SampledReadConversion>(converter, context, sampledOffsets,
                                      locals);
  populateManagedAssociativeToLLVMConversionPatterns(patterns, converter,
                                                     locals);
}

Value emitRandomInitializationEnter(OpBuilder &builder, Location location,
                                    Value context, uint64_t scope) {
  Type i64 = builder.getI64Type();
  Value output = entryAlloca(builder, location, i64, 1, 8);
  Value status =
      LLVM::CallOp::create(
          builder, location, TypeRange{builder.getI32Type()},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::RandomInitializationEnter),
          ValueRange{context, llvmConstant(builder, location, i64, scope),
                     output})
          .getResult();
  reportManagedStatus(builder, location, context, status);
  return LLVM::LoadOp::create(builder, location, i64, output, 8);
}

void emitRandomInitializationLeave(OpBuilder &builder, Location location,
                                   Value context, Value activation) {
  Value status =
      LLVM::CallOp::create(
          builder, location, TypeRange{builder.getI32Type()},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::RandomInitializationLeave),
          ValueRange{context, activation})
          .getResult();
  reportManagedStatus(builder, location, context, status);
}

} // namespace talos::detail
