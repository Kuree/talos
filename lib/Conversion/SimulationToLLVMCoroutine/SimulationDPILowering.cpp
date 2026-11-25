//===- SimulationDPILowering.cpp - Native DPI lowering ----------------===//

#include "SimulationDPILowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/PatternMatch.h"

#include "llvm/ADT/Twine.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::detail {

Value makeDPIPlaneStorage(OpBuilder &builder, Location location, Value value,
                          unsigned alignment) {
  Value address = entryAlloca(builder, location, value.getType(), 1, alignment);
  LLVM::StoreOp::create(builder, location, value, address, alignment);
  return address;
}

namespace {

uint64_t appendHash(uint64_t hash, uint64_t value, unsigned bytes) {
  return talos_stable_hash_append_uint_le(hash, value, bytes);
}

bool isDPIReal(const DPIOperandABI &abi) {
  return abi.category == static_cast<uint32_t>(dpi::ABIKind::ShortReal) ||
         abi.category == static_cast<uint32_t>(dpi::ABIKind::Real);
}

bool isDPIOpenArray(const DPIOperandABI &abi) {
  return abi.category == static_cast<uint32_t>(dpi::ABIKind::OpenArray);
}

bool isDPIAggregate(const DPIOperandABI &abi) {
  return abi.category == static_cast<uint32_t>(dpi::ABIKind::UnpackedAggregate);
}

Type getDPIRealType(MLIRContext *context, const DPIOperandABI &abi) {
  if (abi.category == static_cast<uint32_t>(dpi::ABIKind::ShortReal))
    return Float32Type::get(context);
  if (abi.category == static_cast<uint32_t>(dpi::ABIKind::Real))
    return Float64Type::get(context);
  return {};
}

Value padDPIPlane(OpBuilder &builder, Location location, Value value,
                  uint32_t width) {
  uint64_t paddedWidth = ((uint64_t{width} + 63) / 64) * 64;
  Type paddedType = IntegerType::get(builder.getContext(),
                                     static_cast<unsigned>(paddedWidth));
  if (value.getType() == paddedType)
    return value;
  auto integer = dyn_cast<IntegerType>(value.getType());
  if (!integer || integer.getWidth() != width)
    return {};
  return arith::ExtUIOp::create(builder, location, paddedType, value);
}

Value makeZeroDPIPlaneStorage(OpBuilder &builder, Location location, Type type,
                              unsigned alignment = 8) {
  Value zero = LLVM::ZeroOp::create(builder, location, type);
  return makeDPIPlaneStorage(builder, location, zero, alignment);
}

Value makeDescriptors(OpBuilder &builder, Location location,
                      ArrayRef<DPIOperandABI> abi,
                      ArrayRef<std::pair<Value, Value>> planes) {
  MLIRContext *context = builder.getContext();
  auto pointer = LLVM::LLVMPointerType::get(context);
  if (abi.empty())
    return LLVM::ZeroOp::create(builder, location, pointer);
  auto i8 = builder.getI8Type(), i16 = builder.getI16Type(),
       i32 = builder.getI32Type(), i64 = builder.getI64Type();
  Type descriptorType = LLVM::LLVMStructType::getLiteral(
      context, {i8, i8, i16, i32, pointer, pointer, i64});
  Value base = entryAlloca(builder, location, descriptorType, abi.size(), 8);
  for (auto [index, entry] : llvm::enumerate(abi)) {
    auto [valuePlane, unknownPlane] = planes[index];
    Value address = elementGEP(builder, location, base, descriptorType, index);
    auto storeField = [&](uint32_t field, Value value, unsigned alignment) {
      LLVM::StoreOp::create(
          builder, location, value,
          fieldGEP(builder, location, address, descriptorType, field),
          alignment);
    };
    uint32_t kind =
        isDPIOpenArray(entry)   ? TALOS_RT_DBREG_OPEN_ARRAY
        : isDPIAggregate(entry) ? TALOS_RT_DBREG_AGGREGATE
        : entry.category == static_cast<uint32_t>(dpi::ABIKind::String)
            ? TALOS_RT_DBREG_STRING
        : entry.category == static_cast<uint32_t>(dpi::ABIKind::ShortReal)
            ? TALOS_RT_DBREG_REAL32
        : entry.category == static_cast<uint32_t>(dpi::ABIKind::Real)
            ? TALOS_RT_DBREG_REAL64
        : entry.fourState ? TALOS_RT_DBREG_LOGIC
                          : TALOS_RT_DBREG_BITS;
    storeField(0, llvmConstant(builder, location, i8, kind), 1);
    storeField(1,
               llvmConstant(builder, location, i8,
                            entry.isSigned ? TALOS_RT_DBREG_SIGNED : 0),
               1);
    storeField(2, llvmConstant(builder, location, i16, 0), 2);
    uint32_t descriptorWidth =
        (isDPIOpenArray(entry) || isDPIAggregate(entry)) ? 64 : entry.width;
    storeField(3, llvmConstant(builder, location, i32, descriptorWidth), 4);
    storeField(4, valuePlane, 0);
    storeField(5, unknownPlane, 0);
    storeField(6,
               llvmConstant(builder, location, i64,
                            (uint64_t{descriptorWidth} + 63) / 64),
               8);
  }
  return base;
}

LogicalResult lowerWordCall(sim::SimDPICallOp op, IRRewriter &builder,
                            ArrayRef<DPIOperandABI> abi, unsigned inputs,
                            FlatSymbolRefAttr adapter) {
  Location loc = op.getLoc();
  auto i32 = builder.getI32Type(), i64 = builder.getI64Type();
  auto ptr = LLVM::LLVMPointerType::get(builder.getContext());
  // Each numeric formal owns a value word and, for four-state types, an
  // adjacent unknown word. The converted call exposes these same planes.
  SmallVector<unsigned> widths;
  for (const auto &entry : abi) {
    widths.push_back(entry.width);
    if (entry.fourState)
      widths.push_back(entry.width);
  }
  unsigned inputWords = inputs + llvm::count_if(abi.take_front(inputs),
                                                [](const DPIOperandABI &entry) {
                                                  return entry.fourState;
                                                });
  if (op.getArguments().size() != inputWords ||
      op.getNumResults() != widths.size() - inputWords + 1)
    return op.emitOpError("has inconsistent word-frame arguments or results");
  Value words = entryAlloca(builder, loc, i64, widths.size(), 8);
  for (auto [i, width] : llvm::enumerate(widths)) {
    Value word = i < inputWords
                     ? padDPIPlane(builder, loc, op.getArguments()[i], width)
                     : llvmConstant(builder, loc, i64, 0);
    if (!word)
      return op.emitOpError("has an invalid DPI word operand");
    LLVM::StoreOp::create(builder, loc, word,
                          byteGEP(builder, loc, words, 8 * i), 8);
  }
  auto invoke = LLVM::CallOp::create(
      builder, loc, TypeRange{i32},
      getNativeRuntimeCallee(builder.getContext(),
                             NativeRuntimeEntry::ImportCallWords),
      ValueRange{
          op.getRuntimeContext(),
          llvmConstant(builder, loc, i32, op.getImportId()),
          llvmConstant(builder, loc, i64,
                       dpi::getSignatureHash(op.getAbiSignature(), inputs)),
          LLVM::AddressOfOp::create(builder, loc, ptr, adapter.getValue()),
          words});
  if (schedule::has<schedule::Field::EvalInlineWordImport>(op))
    schedule::set<schedule::Field::EvalInlineWordImport>(invoke,
                                                         builder.getUnitAttr());
  Value status = invoke.getResult();
  SmallVector<Value> results;
  for (unsigned i = inputWords; i < widths.size(); ++i) {
    Value word = LLVM::LoadOp::create(builder, loc, i64,
                                      byteGEP(builder, loc, words, i * 8), 8);
    results.push_back(
        widths[i] == 64
            ? word
            : arith::TruncIOp::create(builder, loc,
                                      builder.getIntegerType(widths[i]), word)
                  .getResult());
  }
  results.push_back(runtime::RTStatusFromBitsOp::create(
      builder, loc, runtime::StatusType::get(builder.getContext()), status));
  builder.replaceOp(op, results);
  return success();
}

LogicalResult lowerNativeDPICall(sim::SimDPICallOp operation,
                                 IRRewriter &rewriter) {
  Location location = operation.getLoc();
  MLIRContext *context = operation.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i8 = rewriter.getI8Type();
  Type i32 = rewriter.getI32Type();
  Type i64 = rewriter.getI64Type();
  Value null = LLVM::ZeroOp::create(rewriter, location, pointer);
  uint64_t logicalInputs =
      operation.getLogicalInputs().value_or(operation.getArguments().size());
  ArrayAttr signature = operation.getAbiSignature();
  if (logicalInputs > signature.size())
    return operation.emitOpError("has an invalid logical operand count");
  uint64_t logicalOutputs = signature.size() - logicalInputs;

  SmallVector<DPIOperandABI> abi;
  abi.reserve(signature.size());
  for (Attribute attribute : signature) {
    FailureOr<DPIOperandABI> parsed = parseDPIOperandABI(attribute, operation);
    if (failed(parsed))
      return failure();
    abi.push_back(*parsed);
  }
  if (auto adapter = dpi::get<dpi::WordAdapter>(operation))
    return lowerWordCall(operation, rewriter, abi, logicalInputs, adapter);
  ArrayAttr openLayouts = operation.getOpenArrayLayoutsAttr();
  if (!openLayouts) {
    SmallVector<Attribute> empty(signature.size(), rewriter.getUnitAttr());
    openLayouts = rewriter.getArrayAttr(empty);
  }
  if (openLayouts.size() != signature.size())
    return operation.emitOpError("has no complete DPI open-array inventory");
  ArrayAttr aggregateLayouts = operation.getAggregateLayoutsAttr();
  if (!aggregateLayouts) {
    SmallVector<Attribute> empty(signature.size(), rewriter.getUnitAttr());
    aggregateLayouts = rewriter.getArrayAttr(empty);
  }
  if (aggregateLayouts.size() != signature.size())
    return operation.emitOpError("has no complete DPI aggregate inventory");

  struct OpenArrayStorage {
    dpi::OpenArrayABIAttr layout;
    Value descriptor;
    Value data;
    Value plan;
    Value unpackedRanges;
    Value flatValue;
    Value flatUnknown;
    uint64_t elementCount = 0;
    uint64_t dataSize = 0;
    uint32_t unpackedDimensions = 0;
    Value recursiveStorage;
    Value shape;
  };
  struct AggregateStorage {
    dpi::AggregateABIAttr layout;
    Value data;
    Value plan;
    Value value;
    Value unknown;
    uint64_t capacity = 0;
  };
  SmallVector<std::optional<OpenArrayStorage>> openInputs(logicalInputs);
  SmallVector<std::optional<AggregateStorage>> aggregateInputs(logicalInputs);

  SmallVector<Value> physicalInputs(operation.getArguments());
  size_t physicalInput = 0;
  SmallVector<std::pair<Value, Value>> inputPlanes;
  inputPlanes.reserve(logicalInputs);
  Value marshallingStatus = llvmConstant(rewriter, location, i32, 0);
  auto preserveFirstStatus = [&](Value next) {
    Value ok = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::eq, marshallingStatus,
        llvmConstant(rewriter, location, i32, 0));
    marshallingStatus = arith::SelectOp::create(rewriter, location, ok, next,
                                                marshallingStatus);
  };
  for (uint64_t index = 0; index != logicalInputs; ++index) {
    if (physicalInput >= physicalInputs.size())
      return operation.emitOpError("is missing a physical DPI input plane");
    Value value = physicalInputs[physicalInput++];
    Value unknown;
    auto openLayout = isDPIOpenArray(abi[index])
                          ? dyn_cast<dpi::OpenArrayABIAttr>(openLayouts[index])
                          : dpi::OpenArrayABIAttr{};
    bool inputFourState =
        openLayout ? openLayout.getTransportFourState() : abi[index].fourState;
    if (inputFourState) {
      if (physicalInput >= physicalInputs.size())
        return operation.emitOpError("is missing a physical DPI unknown plane");
      unknown = physicalInputs[physicalInput++];
    }
    if (isDPIOpenArray(abi[index])) {
      auto layout = openLayout;
      if (!layout)
        return operation.emitOpError("has malformed open-array metadata");
      ArrayRef<int64_t> ranges = layout.getRanges().asArrayRef();
      ArrayRef<int64_t> sourceRanges = layout.getSourceRanges().asArrayRef();
      value =
          padDPIPlane(rewriter, location, value, layout.getTransportWidth());
      if (!value)
        return operation.emitOpError("has malformed open-array value plane");
      if (unknown) {
        unknown = padDPIPlane(rewriter, location, unknown,
                              layout.getTransportWidth());
        if (!unknown)
          return operation.emitOpError(
              "has malformed open-array unknown plane");
      }
      Value valueStorage = makeDPIPlaneStorage(rewriter, location, value);
      Value unknownStorage =
          unknown ? makeDPIPlaneStorage(rewriter, location, unknown) : null;
      auto c32 = [&](uint32_t constant) {
        return llvmConstant(rewriter, location, i32, constant);
      };
      auto c64 = [&](uint64_t constant) {
        return llvmConstant(rewriter, location, i64, constant);
      };
      ArrayRef<int64_t> planWords = layout.getElementLeaves().asArrayRef();
      Value plan = entryAlloca(rewriter, location, i64, planWords.size(), 8);
      for (auto [word, constant] : llvm::enumerate(planWords))
        LLVM::StoreOp::create(
            rewriter, location,
            llvmConstant(rewriter, location, i64,
                         static_cast<uint64_t>(constant)),
            byteGEP(rewriter, location, plan, word * sizeof(uint64_t)), 8);
      if (layout.getStorage() != 0) {
        // Keep runtime-sized buffers off the simulator's thread stack. A
        // single unsized array or queue is the one-level case of this plan.
        const int64_t singleDimension[] = {
            1, 0, 0, 0, 0, layout.getElementWidth(), layout.getFourState(), 0};
        ArrayRef<int64_t> shapeWords = layout.getStorage() == 1
                                           ? ArrayRef<int64_t>(singleDimension)
                                           : layout.getShapePlan().asArrayRef();
        if (shapeWords.empty() ||
            (abi[index].direction ==
                 static_cast<uint32_t>(dpi::ArgumentDirection::Output) &&
             shapeWords.front() != 0))
          return operation.emitOpError(
              "recursive DPI output requires a fixed outer dimension");
        Value shape =
            entryAlloca(rewriter, location, i64, shapeWords.size(), 8);
        for (auto [word, constant] : llvm::enumerate(shapeWords))
          LLVM::StoreOp::create(
              rewriter, location,
              llvmConstant(rewriter, location, i64,
                           static_cast<uint64_t>(constant)),
              byteGEP(rewriter, location, shape, word * sizeof(uint64_t)), 8);
        Type openType = LLVM::LLVMStructType::getLiteral(
            context,
            {i32, i32, i32, i32, i32, i32, i64, pointer, i64, pointer, i64});
        Type storageType =
            LLVM::LLVMStructType::getLiteral(context, {openType, pointer});
        Value prepared = entryAlloca(rewriter, location, storageType, 1, 8);
        LLVM::MemsetOp::create(rewriter, location, prepared,
                               llvmConstant(rewriter, location, i8, 0), c64(72),
                               false);
        Value prepareStatus =
            LLVM::CallOp::create(
                rewriter, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context, NativeRuntimeEntry::DpiOpenArrayPrepareRecursive),
                ValueRange{
                    valueStorage, unknownStorage,
                    c64((layout.getTransportWidth() + 7) / 8),
                    c64(layout.getTransportWidth()),
                    c32(layout.getTransportFourState()),
                    c32(abi[index].direction !=
                        static_cast<uint32_t>(dpi::ArgumentDirection::Input)),
                    c32(static_cast<uint32_t>(layout.getElementKind())),
                    c32(layout.getElementWidth()), c32(layout.getFourState()),
                    c32(static_cast<uint32_t>(layout.getPackedLeft())),
                    c32(static_cast<uint32_t>(layout.getPackedRight())),
                    c64(layout.getElementCSize()),
                    c32(layout.getElementCAlignment()),
                    c64(layout.getElementStringCount()), plan,
                    c64(planWords.size()), shape,
                    c32(static_cast<uint32_t>(ranges.size() / 2)), prepared})
                .getResult();
        preserveFirstStatus(prepareStatus);
        Value descriptor =
            fieldGEP(rewriter, location, prepared, storageType, 0);
        inputPlanes.emplace_back(descriptor, null);
        OpenArrayStorage storage;
        storage.layout = layout;
        storage.descriptor = descriptor;
        storage.plan = plan;
        storage.shape = shape;
        storage.flatValue = valueStorage;
        storage.flatUnknown = unknownStorage;
        storage.recursiveStorage = prepared;
        openInputs[index] = storage;
        continue;
      }
      uint64_t elementCount = 1;
      for (size_t dim = 0; dim != ranges.size(); dim += 2) {
        uint64_t count = std::max(ranges[dim], ranges[dim + 1]) -
                         std::min(ranges[dim], ranges[dim + 1]) + 1;
        if (elementCount > UINT64_MAX / count)
          return operation.emitOpError("open-array extent overflows");
        elementCount *= count;
      }
      uint64_t elementSize = layout.getElementCSize();
      if (!elementSize || elementCount > UINT64_MAX / elementSize ||
          (layout.getElementStringCount() &&
           elementCount > UINT64_MAX / layout.getElementStringCount()))
        return operation.emitOpError(
            "open-array canonical storage is not representable");
      uint64_t dataSize = elementCount * elementSize;
      uint64_t stringCount = elementCount * layout.getElementStringCount();
      if (stringCount > (UINT64_MAX - dataSize) / 8)
        return operation.emitOpError(
            "open-array string scratch storage is not representable");
      uint64_t capacity = dataSize + stringCount * 8;
      uint32_t unpackedDimensions = ranges.size() / 2;
      Value unpackedRanges =
          unpackedDimensions
              ? entryAlloca(rewriter, location, i64, sourceRanges.size(), 8)
              : null;
      for (auto [word, constant] : llvm::enumerate(sourceRanges)) {
        Value bound = llvmConstant(rewriter, location, i64,
                                   static_cast<uint64_t>(constant));
        Value slot = byteGEP(rewriter, location, unpackedRanges,
                             word * sizeof(uint64_t));
        LLVM::StoreOp::create(rewriter, location, bound, slot, 8);
      }
      Value data =
          entryAlloca(rewriter, location, i8, std::max<uint64_t>(capacity, 1),
                      layout.getElementCAlignment());
      if (abi[index].direction !=
          static_cast<uint32_t>(dpi::ArgumentDirection::Output)) {
        Value packStatus =
            LLVM::CallOp::create(
                rewriter, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context, NativeRuntimeEntry::DpiOpenArrayAggregatePack),
                ValueRange{
                    valueStorage, unknownStorage,
                    c64((layout.getTransportWidth() + 7) / 8),
                    c64(layout.getTransportWidth()), c32(layout.getFourState()),
                    c32(layout.getElementWidth()), c64(elementCount), c32(0),
                    unpackedRanges, c32(unpackedDimensions), data,
                    c64(dataSize), c64(capacity), c64(layout.getElementCSize()),
                    c64(layout.getElementStringCount()), plan,
                    c64(planWords.size())})
                .getResult();
        preserveFirstStatus(packStatus);
      } else {
        LLVM::MemsetOp::create(rewriter, location, data,
                               llvmConstant(rewriter, location, i8, 0),
                               c64(capacity), false);
      }

      Type rangeType =
          LLVM::LLVMStructType::getLiteral(context, {i32, i32, i64, i32, i32});
      uint32_t dimensions = unpackedDimensions;
      Value rangeStorage =
          dimensions ? entryAlloca(rewriter, location, rangeType, dimensions, 8)
                     : null;
      uint64_t stride = elementSize;
      for (uint64_t dimension = dimensions; dimension-- != 0;) {
        Value address =
            elementGEP(rewriter, location, rangeStorage, rangeType, dimension);
        LLVM::StoreOp::create(
            rewriter, location, c32(ranges[dimension * 2]),
            fieldGEP(rewriter, location, address, rangeType, 0), 4);
        LLVM::StoreOp::create(
            rewriter, location, c32(ranges[dimension * 2 + 1]),
            fieldGEP(rewriter, location, address, rangeType, 1), 4);
        LLVM::StoreOp::create(
            rewriter, location, c64(stride),
            fieldGEP(rewriter, location, address, rangeType, 2), 8);
        LLVM::StoreOp::create(
            rewriter, location, c32(0),
            fieldGEP(rewriter, location, address, rangeType, 3), 4);
        LLVM::StoreOp::create(
            rewriter, location, c32(0),
            fieldGEP(rewriter, location, address, rangeType, 4), 4);
        uint64_t extent =
            static_cast<uint64_t>(
                std::max(ranges[dimension * 2], ranges[dimension * 2 + 1]) -
                std::min(ranges[dimension * 2], ranges[dimension * 2 + 1])) +
            1;
        stride *= extent;
      }
      Type openType = LLVM::LLVMStructType::getLiteral(
          context,
          {i32, i32, i32, i32, i32, i32, i64, pointer, i64, pointer, i64});
      Value descriptor = entryAlloca(rewriter, location, openType, 1, 8);
      auto storeOpen = [&](uint32_t field, Value fieldValue,
                           unsigned alignment) {
        LLVM::StoreOp::create(
            rewriter, location, fieldValue,
            fieldGEP(rewriter, location, descriptor, openType, field),
            alignment);
      };
      uint32_t elementKind = static_cast<uint32_t>(layout.getElementKind());
      bool packed =
          elementKind <= static_cast<uint32_t>(dpi::ABIKind::LogicVector);
      bool cLayout = true;
      uint32_t flags =
          (abi[index].direction != 0 ? TALOS_RT_DPI_OPEN_ARRAY_WRITABLE : 0) |
          (cLayout ? TALOS_RT_DPI_OPEN_ARRAY_C_LAYOUT : 0) |
          (packed ? TALOS_RT_DPI_OPEN_ARRAY_PACKED : 0) |
          (layout.getElementKind() == dpi::ABIKind::Logic ||
                   layout.getElementKind() == dpi::ABIKind::LogicVector
               ? TALOS_RT_DPI_OPEN_ARRAY_FOUR_STATE
               : 0);
      storeOpen(0, c32(TALOS_RT_DPI_OPEN_ARRAY_MAGIC), 4);
      storeOpen(1, c32(flags), 4);
      storeOpen(2, c32(dimensions), 4);
      storeOpen(3, c32(layout.getElementWidth()), 4);
      storeOpen(4, c32(static_cast<uint32_t>(layout.getPackedLeft())), 4);
      storeOpen(5, c32(static_cast<uint32_t>(layout.getPackedRight())), 4);
      storeOpen(6, c64(elementSize), 8);
      storeOpen(7, data, 8);
      storeOpen(8, c64(dataSize), 8);
      storeOpen(9, rangeStorage, 8);
      storeOpen(10, c64(0), 8);
      inputPlanes.emplace_back(descriptor, null);
      OpenArrayStorage storage;
      storage.layout = layout;
      storage.descriptor = descriptor;
      storage.data = data;
      storage.plan = plan;
      storage.unpackedRanges = unpackedRanges;
      storage.elementCount = elementCount;
      storage.dataSize = dataSize;
      storage.unpackedDimensions = unpackedDimensions;
      openInputs[index] = storage;
      continue;
    }
    if (isDPIAggregate(abi[index])) {
      auto layout = dyn_cast<dpi::AggregateABIAttr>(aggregateLayouts[index]);
      if (!layout)
        return operation.emitOpError("has malformed aggregate metadata");
      value = padDPIPlane(rewriter, location, value, abi[index].width);
      if (!value)
        return operation.emitOpError("has malformed aggregate value plane");
      if (unknown) {
        unknown = padDPIPlane(rewriter, location, unknown, abi[index].width);
        if (!unknown)
          return operation.emitOpError("has malformed aggregate unknown plane");
      }
      if (layout.getStringCount() >
          (UINT64_MAX - layout.getCSize()) / uint64_t{8})
        return operation.emitOpError(
            "has unrepresentable aggregate string scratch storage");
      uint64_t capacity =
          layout.getCSize() + layout.getStringCount() * uint64_t{8};
      Value data =
          entryAlloca(rewriter, location, i8, capacity, layout.getCAlignment());
      ArrayRef<int64_t> planWords = layout.getLeaves().asArrayRef();
      Value plan = entryAlloca(rewriter, location, i64, planWords.size(), 8);
      for (auto [word, constant] : llvm::enumerate(planWords))
        LLVM::StoreOp::create(
            rewriter, location,
            llvmConstant(rewriter, location, i64,
                         static_cast<uint64_t>(constant)),
            byteGEP(rewriter, location, plan, word * sizeof(uint64_t)), 8);
      Value valueStorage = makeDPIPlaneStorage(rewriter, location, value);
      Value unknownStorage =
          unknown ? makeDPIPlaneStorage(rewriter, location, unknown) : null;
      auto c32 = [&](uint32_t constant) {
        return llvmConstant(rewriter, location, i32, constant);
      };
      auto c64 = [&](uint64_t constant) {
        return llvmConstant(rewriter, location, i64, constant);
      };
      if (abi[index].direction !=
          static_cast<uint32_t>(dpi::ArgumentDirection::Output)) {
        Value packStatus =
            LLVM::CallOp::create(
                rewriter, location, TypeRange{i32},
                getNativeRuntimeCallee(context,
                                       NativeRuntimeEntry::DpiAggregatePack),
                ValueRange{valueStorage, unknownStorage,
                           c64((uint64_t{abi[index].width} + 7) / 8),
                           c64(abi[index].width), c32(abi[index].fourState),
                           data, c64(layout.getCSize()), c64(capacity), plan,
                           c64(planWords.size())})
                .getResult();
        preserveFirstStatus(packStatus);
      } else {
        LLVM::MemsetOp::create(rewriter, location, data,
                               llvmConstant(rewriter, location, i8, 0),
                               c64(capacity), false);
      }
      inputPlanes.emplace_back(data, null);
      aggregateInputs[index] = AggregateStorage{
          layout, data, plan, valueStorage, unknownStorage, capacity};
      continue;
    }
    if (isDPIReal(abi[index])) {
      Type realType = getDPIRealType(context, abi[index]);
      if (value.getType() != realType || unknown)
        return operation.emitOpError("has a malformed DPI floating input");
      inputPlanes.emplace_back(
          makeDPIPlaneStorage(rewriter, location, value, 8), null);
      continue;
    }
    value = padDPIPlane(rewriter, location, value, abi[index].width);
    if (!value)
      return operation.emitOpError("has a malformed DPI value plane");
    if (unknown) {
      unknown = padDPIPlane(rewriter, location, unknown, abi[index].width);
      if (!unknown)
        return operation.emitOpError("has a malformed DPI unknown plane");
    }
    inputPlanes.emplace_back(
        makeDPIPlaneStorage(rewriter, location, value),
        unknown ? makeDPIPlaneStorage(rewriter, location, unknown) : null);
  }
  if (physicalInput != physicalInputs.size())
    return operation.emitOpError("has excess physical DPI input planes");

  SmallVector<std::pair<Value, Value>> outputPlanes;
  SmallVector<Value> physicalOutputValues;
  outputPlanes.reserve(logicalOutputs);
  SmallVector<int64_t> openOutputSources(logicalOutputs, -1);
  SmallVector<int64_t> aggregateOutputSources(logicalOutputs, -1);
  uint64_t copyOutCursor =
      !operation.getIsTask() && logicalOutputs != 0 &&
              abi[logicalInputs].direction ==
                  static_cast<uint32_t>(dpi::ArgumentDirection::Result)
          ? 1
          : 0;
  for (uint64_t input = 0; input != logicalInputs; ++input) {
    if (abi[input].direction ==
        static_cast<uint32_t>(dpi::ArgumentDirection::Input))
      continue;
    if (copyOutCursor >= logicalOutputs)
      return operation.emitOpError("has malformed DPI copy-out ordering");
    if (isDPIOpenArray(abi[input]))
      openOutputSources[copyOutCursor] = static_cast<int64_t>(input);
    if (isDPIAggregate(abi[input]))
      aggregateOutputSources[copyOutCursor] = static_cast<int64_t>(input);
    ++copyOutCursor;
  }
  for (uint64_t index = logicalInputs; index != abi.size(); ++index) {
    uint64_t outputIndex = index - logicalInputs;
    if (isDPIOpenArray(abi[index])) {
      int64_t source = openOutputSources[outputIndex];
      if (source < 0 || !openInputs[source])
        return operation.emitOpError(
            "open-array copy-out has no matching formal descriptor");
      outputPlanes.emplace_back(openInputs[source]->descriptor, null);
      continue;
    }
    if (isDPIAggregate(abi[index])) {
      int64_t source = aggregateOutputSources[outputIndex];
      if (source < 0 || !aggregateInputs[source])
        return operation.emitOpError(
            "aggregate copy-out has no matching formal storage");
      outputPlanes.emplace_back(aggregateInputs[source]->data, null);
      continue;
    }
    if (isDPIReal(abi[index])) {
      Type realType = getDPIRealType(context, abi[index]);
      outputPlanes.emplace_back(
          makeZeroDPIPlaneStorage(rewriter, location, realType, 8), null);
      continue;
    }
    uint64_t paddedWidth = ((uint64_t{abi[index].width} + 63) / 64) * 64;
    Type valueType =
        IntegerType::get(context, static_cast<unsigned>(paddedWidth));
    Value value = makeZeroDPIPlaneStorage(rewriter, location, valueType);
    Value unknown = abi[index].fourState
                        ? makeZeroDPIPlaneStorage(rewriter, location, valueType)
                        : null;
    outputPlanes.emplace_back(value, unknown);
  }

  Value inputs = makeDescriptors(
      rewriter, location, ArrayRef(abi).take_front(logicalInputs), inputPlanes);
  Value outputs =
      makeDescriptors(rewriter, location,
                      ArrayRef(abi).drop_front(logicalInputs), outputPlanes);

  Type siteType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i64, pointer, i64, i32, i32, i64});
  Value site = entryAlloca(rewriter, location, siteType, 1, 8);
  uint32_t flags = (operation.getIsPure() ? TALOS_RT_IMPORT_PURE : 0u) |
                   (operation.getIsContext() ? TALOS_RT_IMPORT_CONTEXT : 0u) |
                   (operation.getIsTask() ? TALOS_RT_IMPORT_TASK : 0u);
  Value source = null;
  if (operation.getIsContext() && !operation.getSourceFile().empty()) {
    uint64_t fileHash = TALOS_STABLE_HASH_OFFSET_BASIS;
    for (unsigned char byte : operation.getSourceFile().bytes())
      fileHash = appendHash(fileHash, byte, 1);
    std::string base =
        ("__talos_dpi_source_" + Twine(operation.getImportId()) + "_" +
         Twine(operation.getSourceLine()) + "_" +
         Twine(operation.getSourceColumn()) + "_" + Twine(fileHash))
            .str();
    rewriter.setInsertionPoint(operation);
    source = LLVM::AddressOfOp::create(rewriter, location, pointer, base);
  }
  auto storeSiteField = [&](uint32_t field, Value value, unsigned alignment) {
    LLVM::StoreOp::create(rewriter, location, value,
                          fieldGEP(rewriter, location, site, siteType, field),
                          alignment);
  };
  storeSiteField(0, llvmConstant(rewriter, location, i32, TALOS_RT_VERSION), 4);
  storeSiteField(1, llvmConstant(rewriter, location, i32, flags), 4);
  storeSiteField(
      2, llvmConstant(rewriter, location, i32, operation.getImportId()), 4);
  storeSiteField(3, llvmConstant(rewriter, location, i32, 0), 4);
  storeSiteField(
      4,
      llvmConstant(rewriter, location, i64,
                   operation.getIsContext() ? operation.getScopeId() : 0),
      8);
  storeSiteField(5, source, 8);
  storeSiteField(6,
                 llvmConstant(rewriter, location, i64,
                              operation.getIsContext()
                                  ? operation.getSourceFile().size()
                                  : uint64_t{0}),
                 8);
  storeSiteField(
      7,
      llvmConstant(rewriter, location, i32,
                   operation.getIsContext() ? operation.getSourceLine() : 0),
      4);
  storeSiteField(
      8,
      llvmConstant(rewriter, location, i32,
                   operation.getIsContext() ? operation.getSourceColumn() : 0),
      4);
  storeSiteField(
      9,
      llvmConstant(rewriter, location, i64,
                   llvm::any_of(abi, isDPIOpenArray)
                       ? 0
                       : dpi::getSignatureHash(signature, logicalInputs)),
      8);

  Value statusBits =
      LLVM::CallOp::create(
          rewriter, location, TypeRange{i32},
          SymbolRefAttr::get(
              context,
              operation.getIsContext()
                  ? getNativeRuntimeSymbol(
                        NativeRuntimeEntry::ImportCallGuarded)
                  : getNativeRuntimeSymbol(
                        NativeRuntimeEntry::ImportCallNoncontextGuarded)),
          ValueRange{
              marshallingStatus, operation.getRuntimeContext(), site, inputs,
              llvmConstant(rewriter, location, i32, logicalInputs), outputs,
              llvmConstant(rewriter, location, i32, logicalOutputs)})
          .getResult();
  marshallingStatus = statusBits;

  for (uint64_t index = 0; index != logicalOutputs; ++index) {
    const DPIOperandABI &entry = abi[logicalInputs + index];
    if (isDPIOpenArray(entry)) {
      int64_t source = openOutputSources[index];
      if (source < 0 || !openInputs[source])
        return operation.emitOpError(
            "open-array result has no matching canonical storage");
      const OpenArrayStorage &storage = *openInputs[source];
      auto c32 = [&](uint32_t constant) {
        return llvmConstant(rewriter, location, i32, constant);
      };
      auto c64 = [&](uint64_t constant) {
        return llvmConstant(rewriter, location, i64, constant);
      };
      if (storage.recursiveStorage) {
        marshallingStatus =
            LLVM::CallOp::create(
                rewriter, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context, NativeRuntimeEntry::DpiOpenArrayFinishRecursive),
                ValueRange{marshallingStatus, operation.getRuntimeContext(),
                           storage.recursiveStorage, storage.flatValue,
                           storage.flatUnknown,
                           c64((storage.layout.getTransportWidth() + 7) / 8),
                           c64(storage.layout.getTransportWidth()),
                           c32(storage.layout.getTransportFourState()),
                           c32(storage.layout.getElementWidth()),
                           c32(storage.layout.getFourState()),
                           c64(storage.layout.getElementCSize()), storage.plan,
                           c64(storage.layout.getElementLeaves().size()),
                           storage.shape,
                           c32(static_cast<uint32_t>(
                               storage.layout.getRanges().size() / 2))})
                .getResult();
        uint64_t paddedWidth =
            ((storage.layout.getTransportWidth() + 63) / 64) * 64;
        Type paddedType =
            IntegerType::get(context, static_cast<unsigned>(paddedWidth));
        Type resultType = IntegerType::get(
            context, static_cast<unsigned>(storage.layout.getTransportWidth()));
        auto loadPlane = [&](Value address) -> Value {
          Value loaded =
              LLVM::LoadOp::create(rewriter, location, paddedType, address, 8);
          if (paddedType != resultType)
            loaded =
                arith::TruncIOp::create(rewriter, location, resultType, loaded);
          return loaded;
        };
        physicalOutputValues.push_back(loadPlane(storage.flatValue));
        if (storage.layout.getTransportFourState())
          physicalOutputValues.push_back(loadPlane(storage.flatUnknown));
        continue;
      }
      uint64_t paddedWidth =
          ((storage.layout.getTransportWidth() + 63) / 64) * 64;
      Type paddedType =
          IntegerType::get(context, static_cast<unsigned>(paddedWidth));
      Value valueStorage =
          makeZeroDPIPlaneStorage(rewriter, location, paddedType);
      Value unknownStorage =
          storage.layout.getFourState()
              ? makeZeroDPIPlaneStorage(rewriter, location, paddedType)
              : null;
      Value unpackStatus =
          LLVM::CallOp::create(
              rewriter, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::DpiOpenArrayAggregateUnpack),
              ValueRange{
                  operation.getRuntimeContext(), storage.data,
                  c64(storage.dataSize), c64(storage.layout.getElementCSize()),
                  storage.plan, c64(storage.layout.getElementLeaves().size()),
                  c64(storage.elementCount), c32(0), storage.unpackedRanges,
                  c32(storage.unpackedDimensions), valueStorage, unknownStorage,
                  c64((storage.layout.getTransportWidth() + 7) / 8),
                  c64(storage.layout.getTransportWidth()),
                  c32(storage.layout.getFourState()),
                  c32(storage.layout.getElementWidth())})
              .getResult();
      preserveFirstStatus(unpackStatus);
      Type resultType = IntegerType::get(
          context, static_cast<unsigned>(storage.layout.getTransportWidth()));
      auto loadPlane = [&](Value address) -> Value {
        Value loaded =
            LLVM::LoadOp::create(rewriter, location, paddedType, address, 8);
        if (paddedType != resultType)
          loaded =
              arith::TruncIOp::create(rewriter, location, resultType, loaded);
        return loaded;
      };
      physicalOutputValues.push_back(loadPlane(valueStorage));
      if (storage.layout.getFourState())
        physicalOutputValues.push_back(loadPlane(unknownStorage));
      continue;
    }
    if (isDPIAggregate(entry)) {
      int64_t source = aggregateOutputSources[index];
      if (source < 0 || !aggregateInputs[source])
        return operation.emitOpError(
            "aggregate result has no matching C storage");
      const AggregateStorage &storage = *aggregateInputs[source];
      uint64_t paddedWidth = ((uint64_t{entry.width} + 63) / 64) * 64;
      Type paddedType =
          IntegerType::get(context, static_cast<unsigned>(paddedWidth));
      Value valueStorage =
          makeZeroDPIPlaneStorage(rewriter, location, paddedType);
      Value unknownStorage =
          entry.fourState
              ? makeZeroDPIPlaneStorage(rewriter, location, paddedType)
              : null;
      auto c32 = [&](uint32_t constant) {
        return llvmConstant(rewriter, location, i32, constant);
      };
      auto c64 = [&](uint64_t constant) {
        return llvmConstant(rewriter, location, i64, constant);
      };
      Value unpackStatus =
          LLVM::CallOp::create(
              rewriter, location, TypeRange{i32},
              getNativeRuntimeCallee(context,
                                     NativeRuntimeEntry::DpiAggregateUnpack),
              ValueRange{operation.getRuntimeContext(), storage.data,
                         c64(storage.layout.getCSize()), storage.plan,
                         c64(storage.layout.getLeaves().size()), valueStorage,
                         unknownStorage, c64((uint64_t{entry.width} + 7) / 8),
                         c64(entry.width), c32(entry.fourState)})
              .getResult();
      preserveFirstStatus(unpackStatus);
      Type resultType = IntegerType::get(context, entry.width);
      auto loadPlane = [&](Value address) -> Value {
        Value loaded =
            LLVM::LoadOp::create(rewriter, location, paddedType, address, 8);
        if (paddedType != resultType)
          loaded =
              arith::TruncIOp::create(rewriter, location, resultType, loaded);
        return loaded;
      };
      physicalOutputValues.push_back(loadPlane(valueStorage));
      if (entry.fourState)
        physicalOutputValues.push_back(loadPlane(unknownStorage));
      continue;
    }
    if (isDPIReal(entry)) {
      Type resultType = getDPIRealType(context, entry);
      physicalOutputValues.push_back(
          LLVM::LoadOp::create(rewriter, location, resultType,
                               outputPlanes[index].first, entry.width / 8));
      continue;
    }
    uint64_t paddedWidth = ((uint64_t{entry.width} + 63) / 64) * 64;
    Type paddedType =
        IntegerType::get(context, static_cast<unsigned>(paddedWidth));
    Type resultType = IntegerType::get(context, entry.width);
    auto loadPlane = [&](Value address) -> Value {
      Value value =
          LLVM::LoadOp::create(rewriter, location, paddedType, address, 8);
      if (paddedType != resultType)
        value = arith::TruncIOp::create(rewriter, location, resultType, value);
      return value;
    };
    physicalOutputValues.push_back(loadPlane(outputPlanes[index].first));
    if (entry.fourState)
      physicalOutputValues.push_back(loadPlane(outputPlanes[index].second));
  }
  for (const std::optional<OpenArrayStorage> &storage : openInputs)
    if (storage && storage->recursiveStorage)
      LLVM::CallOp::create(
          rewriter, location, TypeRange{},
          getNativeRuntimeCallee(
              context, NativeRuntimeEntry::DpiOpenArrayReleaseRecursive),
          storage->recursiveStorage);
  Value status = runtime::RTStatusFromBitsOp::create(
      rewriter, location, runtime::StatusType::get(context), marshallingStatus);
  physicalOutputValues.push_back(status);
  if (physicalOutputValues.size() != operation.getNumResults())
    return operation.emitOpError("has inconsistent physical DPI results");
  rewriter.replaceOp(operation, physicalOutputValues);

  return success();
}

LLVM::LLVMFuncOp makeWordAdapter(SymbolTable &symbols, LLVM::LLVMFuncOp thunk,
                                 uint32_t id, ArrayRef<DPIOperandABI> abi,
                                 unsigned inputs, bool specialize) {
  OpBuilder builder(thunk.getContext());
  std::string name = ("__talos_dpi_words_" + Twine(id)).str();
  Location loc = thunk.getLoc();
  auto ptr = LLVM::LLVMPointerType::get(builder.getContext());
  auto i32 = builder.getI32Type();
  auto type = LLVM::LLVMFunctionType::get(i32, {ptr, ptr, ptr, ptr});
  auto fn = LLVM::LLVMFuncOp::create(builder, loc, name, type,
                                     LLVM::Linkage::Internal);
  symbols.insert(fn);
  Block *entry = fn.addEntryBlock(builder);
  Value actual = entry->getArgument(1);
  Block *compiled = nullptr;
  SmallVector<Block *, 2> routes;
  if (specialize) {
    // Only the thunk generated from this import has a known, cloneable body.
    // Existing callback definitions or declarations use the public ABI.
    compiled = fn.addBlock();
    Block *replacement = fn.addBlock();
    builder.setInsertionPointToStart(entry);
    Value matches =
        LLVM::ICmpOp::create(builder, loc, LLVM::ICmpPredicate::eq, actual,
                             LLVM::AddressOfOp::create(builder, loc, thunk));
    LLVM::CondBrOp::create(builder, loc, matches, compiled, replacement);
    routes.assign({compiled, replacement});
  } else {
    routes.push_back(entry);
  }
  // Keep descriptors local to each route so LLVM can eliminate them when
  // specializing the compiled C binding.
  for (Block *block : routes) {
    builder.setInsertionPointToStart(block);
    SmallVector<std::pair<Value, Value>> planes;
    Value null = LLVM::ZeroOp::create(builder, loc, ptr);
    unsigned wordIndex = 0;
    auto nextWord = [&] {
      return byteGEP(builder, loc, entry->getArgument(3), 8 * wordIndex++);
    };
    for (const auto &formal : abi) {
      Value value = nextWord();
      planes.emplace_back(value, formal.fourState ? nextWord() : null);
    }
    Value in = makeDescriptors(builder, loc, abi.take_front(inputs),
                               ArrayRef(planes).take_front(inputs));
    Value out = makeDescriptors(builder, loc, abi.drop_front(inputs),
                                ArrayRef(planes).drop_front(inputs));
    SmallVector<Value> args{
        entry->getArgument(0),
        llvmConstant(builder, loc, i32, id),
        in,
        llvmConstant(builder, loc, i32, inputs),
        out,
        llvmConstant(builder, loc, i32, abi.size() - inputs),
        entry->getArgument(2)};
    if (block == compiled) {
      // The normal thunk can be emitted in a different object partition.
      // Specialize its body with the known descriptors before partitioning.
      IRMapping mapping;
      for (auto [argument, value] : llvm::zip_equal(thunk.getArguments(), args))
        mapping.map(argument, value);
      thunk.getBody().cloneInto(&fn.getBody(), mapping);
      LLVM::BrOp::create(builder, loc, ValueRange{},
                         mapping.lookup(&thunk.getBody().front()));
    } else {
      args.insert(args.begin(), actual);
      auto call =
          LLVM::CallOp::create(builder, loc, thunk.getFunctionType(), args);
      LLVM::ReturnOp::create(builder, loc, call.getResults());
    }
  }
  return fn;
}

} // namespace

LogicalResult materializeDPIWordAdapters(ModuleOp module,
                                         ArrayRef<sim::SimDPICallOp> sites,
                                         const DenseSet<uint32_t> &generated) {
  for (auto site : sites)
    dpi::remove<dpi::WordAdapter>(site);
  if (sites.empty() || !native::has<native::ClosedExecutable>(module))
    return success();

  SymbolTable symbols(module);
  DenseMap<uint32_t, FlatSymbolRefAttr> adapters;
  for (auto site : sites) {
    auto signature = site.getAbiSignature();
    if (site.getIsContext() || site.getIsTask() ||
        !dpi::isWordSignature(signature))
      continue;
    auto [it, added] = adapters.try_emplace(site.getImportId());
    if (added) {
      auto thunk = symbols.lookup<LLVM::LLVMFuncOp>(
          ("__talos_dpi_thunk_" + Twine(site.getImportId())).str());
      if (!thunk)
        return site.emitOpError("is missing its native DPI thunk");
      SmallVector<DPIOperandABI> abi;
      for (Attribute attr : signature) {
        auto parsed = parseDPIOperandABI(attr, site);
        if (failed(parsed))
          return failure();
        abi.push_back(*parsed);
      }
      auto fn = makeWordAdapter(
          symbols, thunk, site.getImportId(), abi,
          site.getLogicalInputs().value_or(site.getArguments().size()),
          generated.contains(site.getImportId()));
      dpi::set<dpi::CIdentifier>(fn, site.getCIdentifierAttr());
      dpi::set<dpi::ABISignature>(fn, signature);
      dpi::set<dpi::LogicalInputs>(
          fn, IntegerAttr::get(IntegerType::get(module.getContext(), 32),
                               site.getLogicalInputs().value_or(
                                   site.getArguments().size())));
      it->second = FlatSymbolRefAttr::get(fn.getSymNameAttr());
    }
    dpi::set<dpi::WordAdapter>(site, it->second);
  }
  if (!adapters.empty())
    declareNativeRuntime(module, NativeRuntimeEntry::ImportCallWords);
  return success();
}

LogicalResult lowerNativeDPICalls(Operation *root) {
  SmallVector<sim::SimDPICallOp> calls;
  root->walk([&](sim::SimDPICallOp call) { calls.push_back(call); });
  IRRewriter rewriter(root->getContext());
  for (sim::SimDPICallOp call : calls) {
    rewriter.setInsertionPoint(call);
    if (failed(lowerNativeDPICall(call, rewriter)))
      return failure();
  }
  return success();
}

} // namespace talos::detail
