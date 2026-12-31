//===- SimulationManagedAssociativeLowering.cpp - Assoc patterns -----===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "SimulationLocalStorageLowering.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

using namespace mlir;

namespace talos::detail {

namespace {

enum class AssocKeyField : uint32_t {
  Kind,
  Reserved,
  Width,
  Value,
  Unknown,
  String,
};

Type assocKeyType(MLIRContext *context) {
  Type i32 = IntegerType::get(context, 32);
  Type i64 = IntegerType::get(context, 64);
  // The two C unions are represented by their widest member. This preserves
  // their eight-byte size and alignment while opaque pointers still allow a
  // pointer value to be stored in either union slot.
  return LLVM::LLVMStructType::getLiteral(context,
                                          {i32, i32, i64, i64, i64, i64});
}

Value assocKeyFieldGEP(OpBuilder &builder, Location location, Value key,
                       AssocKeyField field) {
  return fieldGEP(builder, location, key, assocKeyType(builder.getContext()),
                  static_cast<uint32_t>(field));
}

} // namespace

std::string getArrayUniqueKeyPlanGlobalName(uint64_t typeID) {
  return "__talos_array_unique_key_plan_" + std::to_string(typeID);
}

std::string getElementPatternGlobalName(uint64_t typeID) {
  return "__talos_element_pattern_" + std::to_string(typeID);
}

std::string getAssocKeyPlanGlobalName(uint64_t typeID) {
  return "__talos_assoc_key_plan_" + std::to_string(typeID);
}

Value makeNativeAssocKey(OpBuilder &builder, Location location,
                         sim::AssocArrayType array, ValueRange values) {
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  Value storage =
      entryAlloca(builder, location, assocKeyType(builder.getContext()), 1, 8);
  auto store32 = [&](AssocKeyField field, uint32_t value) {
    LLVM::StoreOp::create(
        builder, location, llvmConstant(builder, location, i32, value),
        assocKeyFieldGEP(builder, location, storage, field), 4);
  };
  auto store64 = [&](AssocKeyField field, Value value) {
    LLVM::StoreOp::create(
        builder, location, castIntegerWidth(builder, location, value, i64),
        assocKeyFieldGEP(builder, location, storage, field), 8);
  };
  auto storePointer = [&](AssocKeyField field, Value value) {
    LLVM::StoreOp::create(builder, location, value,
                          assocKeyFieldGEP(builder, location, storage, field),
                          8);
  };
  sim::AssocKeyLayout layout = *sim::getAssocKeyLayout(array);
  bool stringKey = layout.kind == sim::AssocKeyKind::String;
  bool objectKey = layout.kind == sim::AssocKeyKind::Class ||
                   layout.kind == sim::AssocKeyKind::Process ||
                   layout.kind == sim::AssocKeyKind::Wildcard;
  bool elementKey = layout.kind == sim::AssocKeyKind::Element;
  uint32_t keyKind = static_cast<uint32_t>(layout.kind);
  uint64_t keyWidth = layout.width;
  store32(AssocKeyField::Kind, keyKind);
  store32(AssocKeyField::Reserved, 0);
  LLVM::StoreOp::create(
      builder, location, llvmConstant(builder, location, i64, keyWidth),
      assocKeyFieldGEP(builder, location, storage, AssocKeyField::Width), 8);
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Value null = LLVM::ZeroOp::create(builder, location, pointer);
  if (stringKey) {
    storePointer(AssocKeyField::Value, null);
    storePointer(AssocKeyField::Unknown, null);
    store64(AssocKeyField::String, values.front());
  } else if (objectKey) {
    store64(AssocKeyField::Value, values.front());
    storePointer(AssocKeyField::Unknown, null);
    LLVM::StoreOp::create(
        builder, location, llvmConstant(builder, location, i64, 0),
        assocKeyFieldGEP(builder, location, storage, AssocKeyField::String), 8);
  } else {
    // An element key always travels as its planes, whatever its width.
    if (keyWidth <= 64 && !elementKey) {
      store64(AssocKeyField::Value, values.front());
      if (values.size() == 2)
        store64(AssocKeyField::Unknown, values[1]);
      else
        LLVM::StoreOp::create(builder, location,
                              llvmConstant(builder, location, i64, 0),
                              assocKeyFieldGEP(builder, location, storage,
                                               AssocKeyField::Unknown),
                              8);
    } else {
      Value valueSlot =
          entryAlloca(builder, location, values.front().getType(), 1, 8);
      LLVM::StoreOp::create(builder, location, values.front(), valueSlot, 8);
      storePointer(AssocKeyField::Value, valueSlot);
      if (values.size() == 2) {
        Value unknownSlot =
            entryAlloca(builder, location, values[1].getType(), 1, 8);
        LLVM::StoreOp::create(builder, location, values[1], unknownSlot, 8);
        storePointer(AssocKeyField::Unknown, unknownSlot);
      } else {
        storePointer(AssocKeyField::Unknown, null);
      }
    }
    LLVM::StoreOp::create(
        builder, location, llvmConstant(builder, location, i64, 0),
        assocKeyFieldGEP(builder, location, storage, AssocKeyField::String), 8);
  }
  return storage;
}

uint64_t getStoredValueSize(Type type) {
  if (auto width = sim::getPackedWidth(type))
    return (*width + 7) / 8;
  if (sim::isManagedHandleType(type))
    return sizeof(talos_rt_managed_word_v1);
  if (isa<sim::EventType>(type))
    return sizeof(uint64_t);
  if (auto floating = dyn_cast<FloatType>(type))
    return floating.getWidth() / 8;
  // An element is stored with its tag when it is a tagged union, as the
  // array's element descriptor sizes it.
  if (auto span = sim::getElementStorageSpan(type))
    return (*span + 7) / 8;
  return 0;
}

namespace {

static SmallVector<Value> makeNativeValueStorage(OpBuilder &builder,
                                                 Location location,
                                                 ValueRange values) {
  SmallVector<Value> storage;
  for (Value value : values) {
    Value slot = entryAlloca(builder, location, value.getType(), 1, 8);
    LLVM::StoreOp::create(builder, location, value, slot, 8);
    storage.push_back(slot);
  }
  return storage;
}

static Value makeNativeAssocTrace(OpBuilder &builder, Location location,
                                  uint64_t typeID, ArrayRef<int64_t> offsets) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  if (offsets.empty())
    return LLVM::ZeroOp::create(builder, location, pointer);
  std::string name = "__talos_element_trace_" + std::to_string(typeID);
  return LLVM::AddressOfOp::create(builder, location, pointer, name);
}

class ArrayUniqueKeyConversion final
    : public OpConversionPattern<sim::SimArrayUniqueKeyOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimArrayUniqueKeyOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    ValueRange input = adaptor.getInput();
    auto descriptor = sim::getElementDescriptor(op.getInput().getType());
    auto plan = sim::getArrayUniqueKeyPlan(op.getInput().getType());
    if (input.empty() || input.size() > 2 || !descriptor || !plan)
      return failure();
    Location loc = op.getLoc();
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    auto [context, lane] = managedContextAndLane(rewriter, loc);
    auto storage = makeNativeValueStorage(rewriter, loc, input);
    Value unknown = LLVM::ZeroOp::create(rewriter, loc, pointer);
    if (input.size() == 2)
      unknown = storage[1];
    Value key = entryAlloca(rewriter, loc, i64, 1, 8);
    Value matchable = entryAlloca(rewriter, loc, i32, 1, 4);
    Value noKey = LLVM::ZeroOp::create(rewriter, loc, i64);
    Value notMatchable = LLVM::ZeroOp::create(rewriter, loc, i32);
    LLVM::StoreOp::create(rewriter, loc, noKey, key, 8);
    LLVM::StoreOp::create(rewriter, loc, notMatchable, matchable, 4);
    auto programName = getArrayUniqueKeyPlanGlobalName(descriptor->typeID);
    Value program = LLVM::AddressOfOp::create(rewriter, loc, pointer, programName);
    Value valueSize = llvmConstant(rewriter, loc, i64, descriptor->valueSize);
    Value planSize =
        llvmConstant(rewriter, loc, i64, plan->size() * sizeof(uint64_t));
    auto callee = getNativeRuntimeCallee(rewriter.getContext(),
                                        NativeRuntimeEntry::ArrayUniqueKey);
    Value status = LLVM::CallOp::create(
                       rewriter, loc, TypeRange{i32}, callee,
                       ValueRange{lane, storage[0], unknown, valueSize, program,
                                  planSize, key, matchable})
                       .getResult();
    reportManagedStatus(rewriter, loc, context, status);
    Value loadedKey = LLVM::LoadOp::create(rewriter, loc, i64, key, 8);
    Value loadedFlag = LLVM::LoadOp::create(rewriter, loc, i32, matchable, 4);
    Value valid = LLVM::TruncOp::create(rewriter, loc, rewriter.getI1Type(),
                                        loadedFlag);
    rewriter.replaceOp(op, ValueRange{loadedKey, valid});
    return success();
  }
};

class AssocCreateConversion final
    : public OpConversionPattern<sim::SimAssocCreateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocCreateOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), pointer, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                          output, 8);
    Value trace = makeNativeAssocTrace(rewriter, op.getLoc(), op.getTypeId(),
                                       op.getTraceOffsets());
    if (!trace)
      return failure();
    auto c32 = [&](uint32_t value) {
      return llvmConstant(rewriter, op.getLoc(), i32, value);
    };
    auto c64 = [&](uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), i64, value);
    };
    SmallVector<Value> arguments{
        lane,
        c64(op.getTypeId()),
        c32(static_cast<uint32_t>(op.getElementKind())),
        c32(static_cast<uint32_t>(op.getElementFlags())),
        c64(op.getValueSize()),
        c64(op.getAlignment()),
        c64(op.getBitWidth()),
        trace,
        c64(op.getTraceOffsets().size())};
    StringRef callee =
        getNativeRuntimeSymbol(NativeRuntimeEntry::AssocCreateTyped);
    if (op.getKeyKind() == sim::AssocKeyKind::Element) {
      // The key's element descriptor and equality plan follow; their globals
      // are reserved before conversion.
      Type key = op.getResult().getType().getKeyType();
      std::optional<sim::ElementDescriptor> descriptor =
          sim::getElementDescriptor(key);
      std::optional<SmallVector<uint64_t>> plan = sim::getAssocKeyPlan(key);
      if (!descriptor || !plan)
        return failure();
      Value keyTrace = makeNativeAssocTrace(
          rewriter, op.getLoc(), descriptor->typeID, descriptor->traceOffsets);
      Value keyPlan = LLVM::AddressOfOp::create(
          rewriter, op.getLoc(), pointer,
          getAssocKeyPlanGlobalName(descriptor->typeID));
      arguments.append({c64(descriptor->typeID),
                        c32(static_cast<uint32_t>(descriptor->kind)),
                        c32(static_cast<uint32_t>(descriptor->flags)),
                        c64(descriptor->valueSize), c64(descriptor->alignment),
                        c64(descriptor->bitWidth), keyTrace,
                        c64(descriptor->traceOffsets.size()), keyPlan,
                        c64(plan->size() * sizeof(uint64_t))});
      callee =
          getNativeRuntimeSymbol(NativeRuntimeEntry::AssocCreateElementKeyed);
    } else {
      arguments.append(
          {c32(static_cast<uint32_t>(op.getKeyKind())), c64(op.getKeyWidth())});
    }
    arguments.push_back(output);
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), callee),
                             arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    // %p prints elements and element keys that are fixed arrays by the plan of
    // their type (IEEE 1800-2023 21.2.1.6).
    auto attachPattern = [&](Type element, uint64_t typeID) -> LogicalResult {
      std::optional<SmallVector<uint64_t>> plan =
          sim::getFixedArrayPatternPlan(element);
      if (!plan)
        return failure();
      if (plan->empty())
        return success();
      Value pattern = LLVM::AddressOfOp::create(
          rewriter, op.getLoc(), pointer, getElementPatternGlobalName(typeID));
      SmallVector<Value> operands{lane, c64(typeID), pattern,
                                  c64(plan->size() * sizeof(uint64_t))};
      Value attached =
          LLVM::CallOp::create(
              rewriter, op.getLoc(), TypeRange{i32},
              SymbolRefAttr::get(
                  rewriter.getContext(),
                  getNativeRuntimeSymbol(
                      NativeRuntimeEntry::ElementTypeAttachPattern)),
              operands)
              .getResult();
      reportManagedStatus(rewriter, op.getLoc(), context, attached);
      return success();
    };
    sim::AssocArrayType type = op.getResult().getType();
    if (failed(attachPattern(type.getElementType(), op.getTypeId())))
      return failure();
    if (op.getKeyKind() == sim::AssocKeyKind::Element &&
        failed(attachPattern(type.getKeyType(),
                             sim::getStableStorageTypeID(type.getKeyType()))))
      return failure();
    Value result =
        LLVM::LoadOp::create(rewriter, op.getLoc(), pointer, output, 8);
    rewriter.replaceOp(op, managedObjectHandle(rewriter, op.getLoc(), result));
    return success();
  }
};

/// Lowers a read, and a read that also gives whether the array had the entry
/// or a default of its own.
template <typename Op>
class AssocReadConversion final : public OpConversionPattern<Op> {
public:
  using OneToNOpAdaptor = typename OpConversionPattern<Op>::OneToNOpAdaptor;

  AssocReadConversion(const TypeConverter &converter, MLIRContext *context,
                      const LocalStorageLowering *locals)
      : OpConversionPattern<Op>(converter, context), locals(locals) {}
  LogicalResult
  matchAndRewrite(Op op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1 || adaptor.getKey().empty() ||
        adaptor.getKey().size() > 2)
      return failure();
    constexpr bool returnsPresent = std::is_same_v<Op, sim::SimAssocTryReadOp>;
    Value result = op->getResult(0);
    SmallVector<Type> types;
    if (failed(
            this->getTypeConverter()->convertType(result.getType(), types)) ||
        types.empty() || types.size() > 2)
      return failure();
    SmallVector<Value> storage =
        allocateReadBuffers(rewriter, locals, result, 0);
    bool inMemory = !storage.empty();
    for (Type type : inMemory ? ArrayRef<Type>() : ArrayRef(types)) {
      Value zero = zeroNativeValue(rewriter, op.getLoc(), type);
      if (!zero)
        return failure();
      Value slot = entryAlloca(rewriter, op.getLoc(), type, 1, 8);
      LLVM::StoreOp::create(rewriter, op.getLoc(), zero, slot, 8);
      storage.push_back(slot);
    }
    sim::AssocArrayType array = op.getArray().getType();
    Value key =
        makeNativeAssocKey(rewriter, op.getLoc(), array, adaptor.getKey());
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown =
        storage.size() == 2
            ? storage[1]
            : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
    // The displayed location and the number that warns once (7.8.6). A quiet
    // read has neither.
    Value location;
    uint32_t number = 0;
    bool entryOnly = false;
    if constexpr (returnsPresent)
      entryOnly = op.getEntryOnly();
    if (!op.getQuiet()) {
      auto name = native::get<native::StringGlobal>(op);
      if (!name)
        return op.emitOpError("has no prepared read location");
      auto site = sim::get<sim::metadata::AssocReadSite>(op);
      if (!site)
        return op.emitOpError("has no prepared read number");
      location = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                           name.getValue());
      number = site.getValue().getZExtValue();
    } else if (returnsPresent && !entryOnly) {
      location = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    }
    Value present;
    if (returnsPresent || op.getQuiet())
      present = entryAlloca(rewriter, op.getLoc(), rewriter.getI32Type(), 1, 4);
    Value planeSize =
        llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                     (sim::getPackedWidth(result.getType())
                          .value_or(static_cast<unsigned>(
                              types.front().getIntOrFloatBitWidth())) +
                      7) /
                         8);
    if (sim::isManagedHandleType(result.getType()))
      planeSize = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                               sizeof(talos_rt_managed_word_v1));
    Value unknownSize =
        storage.size() == 2
            ? planeSize
            : llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(), 0);
    SmallVector<Value> arguments{
        managedObjectPointer(rewriter, op.getLoc(), adaptor.getArray().front()),
        key,
        storage.front(),
        planeSize,
        unknown,
        unknownSize};
    auto entry = entryOnly ? NativeRuntimeEntry::AssocReadQuiet
                           : NativeRuntimeEntry::AssocTryRead;
    if constexpr (!returnsPresent)
      entry = op.getQuiet() ? NativeRuntimeEntry::AssocReadQuiet
                            : NativeRuntimeEntry::AssocReadAt;
    if (present)
      arguments.push_back(present);
    if (location) {
      arguments.push_back(location);
      arguments.push_back(
          llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), number));
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(), entry), arguments)
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> values;
    if (inMemory)
      values = storage;
    else
      for (auto [type, slot] : llvm::zip_equal(types, storage))
        values.push_back(
            LLVM::LoadOp::create(rewriter, op.getLoc(), type, slot, 8));
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back(std::move(values));
    if constexpr (returnsPresent) {
      Value loaded = LLVM::LoadOp::create(rewriter, op.getLoc(),
                                          rewriter.getI32Type(), present, 4);
      Value exists = arith::TruncIOp::create(rewriter, op.getLoc(),
                                             rewriter.getI1Type(), loaded);
      replacements.push_back({exists});
    }
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }

private:
  const LocalStorageLowering *locals;
};

template <typename Op, typename Adaptor>
static LogicalResult
lowerAssocValueMutation(Op op, Adaptor adaptor,
                        ConversionPatternRewriter &rewriter, StringRef callee) {
  if (adaptor.getArray().size() != 1 || adaptor.getValue().empty() ||
      adaptor.getValue().size() > 2)
    return failure();
  SmallVector<Value> storage;
  for (Value plane : adaptor.getValue())
    storage.push_back(getPlaneAddress(rewriter, op.getLoc(),
                                      op.getValue().getType(), plane, 8));
  Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
  Value unknown =
      storage.size() == 2
          ? storage[1]
          : Value(LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer));
  uint64_t bytes = getStoredValueSize(op.getValue().getType());
  if (bytes == 0)
    return failure();
  Location loc = op.getLoc();
  Type i64 = rewriter.getI64Type();
  Value size = llvmConstant(rewriter, loc, i64, bytes);
  auto [context, lane] = managedContextAndLane(rewriter, loc);
  Value arrayPtr = managedObjectPointer(rewriter, loc, adaptor.getArray().front());
  SmallVector<Value> arguments{lane, arrayPtr};
  if constexpr (std::is_same_v<Op, sim::SimAssocWriteOp>) {
    if (adaptor.getKey().empty() || adaptor.getKey().size() > 2 ||
        adaptor.getRenewed().size() > 1)
      return failure();
    Value zeroIndex = llvmConstant(rewriter, loc, i64, 0);
    Value keyPtr = makeNativeAssocKey(rewriter, loc, op.getArray().getType(),
                                      adaptor.getKey());
    Type i32 = rewriter.getI32Type();
    Value renewed =
        adaptor.getRenewed().empty() ? Value{} : adaptor.getRenewed().front();
    uint32_t staticFlags = TALOS_RT_CONTAINER_WRITE_CHECKED |
                           (op.getOwned() ? TALOS_RT_CONTAINER_WRITE_OWNED : 0u) |
                           (renewed ? TALOS_RT_CONTAINER_WRITE_PART : 0u);
    Value flags = llvmConstant(rewriter, loc, i32, staticFlags);
    if (renewed) {
      Value bit = LLVM::ZExtOp::create(rewriter, loc, i32, renewed);
      Value shift = llvmConstant(rewriter, loc, i32, 2);
      Value shifted = LLVM::ShlOp::create(rewriter, loc, bit, shift);
      flags = LLVM::OrOp::create(rewriter, loc, flags, shifted);
    }
    arguments.append(
        {zeroIndex, keyPtr, storage.front(), unknown, size, flags});
  } else {
    Value unknownSize =
        storage.size() == 2 ? size : llvmConstant(rewriter, loc, i64, 0);
    arguments.append({storage.front(), size, unknown, unknownSize});
  }
  Value status =
      LLVM::CallOp::create(
          rewriter, loc, TypeRange{rewriter.getI32Type()},
          SymbolRefAttr::get(rewriter.getContext(), callee), arguments)
          .getResult();
  reportManagedStatus(rewriter, loc, context, status);
  rewriter.eraseOp(op);
  return success();
}

class AssocWriteConversion final
    : public OpConversionPattern<sim::SimAssocWriteOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocWriteOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    return lowerAssocValueMutation(
        op, adaptor, rewriter,
        getNativeRuntimeSymbol(NativeRuntimeEntry::ContainerWriteElement));
  }
};

class AssocDefaultConversion final
    : public OpConversionPattern<sim::SimAssocSetDefaultOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocSetDefaultOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    return lowerAssocValueMutation(
        op, adaptor, rewriter,
        getNativeRuntimeSymbol(NativeRuntimeEntry::AssocSetDefaultChecked));
  }
};

class AssocExistsConversion final
    : public OpConversionPattern<sim::SimAssocExistsOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocExistsOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1 || adaptor.getKey().empty() ||
        adaptor.getKey().size() > 2)
      return failure();
    Value key = makeNativeAssocKey(rewriter, op.getLoc(),
                                   op.getArray().getType(), adaptor.getKey());
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI32Type(), 1, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssocExists),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getArray().front()),
                       key, output})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value loaded = LLVM::LoadOp::create(rewriter, op.getLoc(),
                                        rewriter.getI32Type(), output, 4);
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(op, rewriter.getI1Type(),
                                                 loaded);
    return success();
  }
};

class AssocHasDefaultConversion final
    : public OpConversionPattern<sim::SimAssocHasDefaultOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocHasDefaultOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1)
      return failure();
    Value result =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssocHasDefault),
            managedObjectPointer(rewriter, op.getLoc(),
                                 adaptor.getArray().front()))
            .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(op, rewriter.getI1Type(),
                                                 result);
    return success();
  }
};

class AssocDeleteConversion final
    : public OpConversionPattern<sim::SimAssocDeleteOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocDeleteOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1 || adaptor.getKey().empty() ||
        adaptor.getKey().size() > 2)
      return failure();
    Value key = makeNativeAssocKey(rewriter, op.getLoc(),
                                   op.getArray().getType(), adaptor.getKey());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssocDelete),
            ValueRange{managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getArray().front()),
                       key})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class AssocTraverseConversion final
    : public OpConversionPattern<sim::SimAssocTraverseOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAssocTraverseOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getArray().size() != 1 || adaptor.getKey().empty() ||
        adaptor.getKey().size() > 2)
      return failure();
    sim::AssocArrayType array = op.getArray().getType();
    Value key =
        makeNativeAssocKey(rewriter, op.getLoc(), array, adaptor.getKey());
    Value successSlot =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI32Type(), 1, 4);
    StringRef callee;
    int32_t direction = static_cast<int32_t>(op.getDirection());
    if (op.getEndpoint())
      callee = direction > 0
                   ? getNativeRuntimeSymbol(NativeRuntimeEntry::AssocFirst)
                   : getNativeRuntimeSymbol(NativeRuntimeEntry::AssocLast);
    else
      callee = direction > 0
                   ? getNativeRuntimeSymbol(NativeRuntimeEntry::AssocNext)
                   : getNativeRuntimeSymbol(NativeRuntimeEntry::AssocPrev);
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), callee),
            ValueRange{lane,
                       managedObjectPointer(rewriter, op.getLoc(),
                                            adaptor.getArray().front()),
                       key, successSlot})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> keyValues;
    Type i64 = rewriter.getI64Type();
    if (isa<sim::StringType>(array.getKeyType())) {
      Value loaded = LLVM::LoadOp::create(
          rewriter, op.getLoc(), i64,
          assocKeyFieldGEP(rewriter, op.getLoc(), key, AssocKeyField::String),
          8);
      keyValues.push_back(loaded);
    } else if (isa<sim::ClassHandleType, sim::BoxType>(array.getKeyType())) {
      keyValues.push_back(LLVM::LoadOp::create(
          rewriter, op.getLoc(), i64,
          assocKeyFieldGEP(rewriter, op.getLoc(), key, AssocKeyField::Value),
          8));
    } else if (isa<sim::ProcessType>(array.getKeyType())) {
      keyValues.push_back(LLVM::LoadOp::create(
          rewriter, op.getLoc(), i64,
          assocKeyFieldGEP(rewriter, op.getLoc(), key, AssocKeyField::Value),
          8));
    } else {
      SmallVector<Type> converted;
      if (failed(
              getTypeConverter()->convertType(array.getKeyType(), converted)) ||
          converted.empty() || converted.size() > 2)
        return failure();
      // Integral keys up to 64 bits travel inline; wider integral keys and
      // element keys travel as planes.
      std::optional<unsigned> packedWidth =
          sim::getPackedWidth(array.getKeyType());
      for (auto [index, type] : llvm::enumerate(converted)) {
        AssocKeyField field =
            index == 0 ? AssocKeyField::Value : AssocKeyField::Unknown;
        if (packedWidth && *packedWidth <= 64) {
          Value loaded = LLVM::LoadOp::create(
              rewriter, op.getLoc(), i64,
              assocKeyFieldGEP(rewriter, op.getLoc(), key, field), 8);
          keyValues.push_back(
              castIntegerWidth(rewriter, op.getLoc(), loaded, type));
        } else {
          Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
          Value plane = LLVM::LoadOp::create(
              rewriter, op.getLoc(), pointer,
              assocKeyFieldGEP(rewriter, op.getLoc(), key, field), 8);
          keyValues.push_back(
              LLVM::LoadOp::create(rewriter, op.getLoc(), type, plane, 8));
        }
      }
    }
    Value success32 = LLVM::LoadOp::create(
        rewriter, op.getLoc(), rewriter.getI32Type(), successSlot, 4);
    Value success1 = arith::TruncIOp::create(rewriter, op.getLoc(),
                                             rewriter.getI1Type(), success32);
    SmallVector<SmallVector<Value>> replacements;
    replacements.push_back(std::move(keyValues));
    replacements.push_back({success1});
    rewriter.replaceOpWithMultiple(op, std::move(replacements));
    return success();
  }
};

} // namespace

void populateManagedAssociativeToLLVMConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const LocalStorageLowering *locals) {
  MLIRContext *context = patterns.getContext();
  patterns.add<AssocReadConversion<sim::SimAssocReadOp>,
               AssocReadConversion<sim::SimAssocTryReadOp>>(converter, context,
                                                            locals);
  patterns.add<ArrayUniqueKeyConversion, AssocCreateConversion,
               AssocWriteConversion, AssocDefaultConversion,
               AssocExistsConversion, AssocHasDefaultConversion,
               AssocDeleteConversion, AssocTraverseConversion>(converter,
                                                               context);
}

} // namespace talos::detail
