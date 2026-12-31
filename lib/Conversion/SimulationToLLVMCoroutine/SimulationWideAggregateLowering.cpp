//===- SimulationWideAggregateLowering.cpp - Aggregates kept in memory ----===//
//
// An unpacked aggregate is one integer per storage plane in native SSA form.
// The size of that form does not limit the size of an aggregate, and
// instruction selection takes minutes on an integer of a million bits. An
// aggregate wider than maximumScalarAggregateBits is therefore a memory value:
// the addresses of its storage planes, in canonical layout. A memory value
// borrows the storage it was read from when nothing can write that storage
// before its last use, and otherwise owns a buffer of the activation.
//
//===----------------------------------------------------------------------===//

#include "SimulationLocalStorageLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Simulation/SimulationSplat.h"

#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/MathExtras.h"

using namespace mlir;

namespace talos::detail {

bool isWideAggregate(Type type) {
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType,
           sim::UnpackedUnionType>(type))
    return false;
  std::optional<unsigned> width = nativeStateWidth(type);
  return width && *width > maximumScalarAggregateBits;
}

void localizeWideAggregateConstants(ModuleOp module) {
  SmallVector<Operation *> constants;
  module.walk([&](Operation *operation) {
    if (isa<sim::SimAggregateDefaultOp, sim::SimAggregateSplatOp>(operation) &&
        isWideAggregate(operation->getResult(0).getType()))
      constants.push_back(operation);
  });
  for (Operation *constant : constants) {
    for (OpOperand &use :
         llvm::make_early_inc_range(constant->getResult(0).getUses())) {
      OpBuilder builder(use.getOwner());
      use.set(builder.clone(*constant)->getResult(0));
    }
    constant->erase();
  }
}

bool isPartInPlace(Operation *operation) {
  return isa<sim::SimAggregateExtractOp, sim::SimUnionExtractOp>(operation) &&
         isWideAggregate(operation->getResult(0).getType());
}

bool mayChangeHeap(Operation *operation) {
  if (isMemoryEffectFree(operation) || isa<sim::SimClassRootBindOp>(operation))
    return false;
  auto interface = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!interface || operation->getNumRegions() != 0)
    return true;
  SmallVector<MemoryEffects::EffectInstance> effects;
  interface.getEffects(effects);
  return llvm::any_of(effects, [](const MemoryEffects::EffectInstance &effect) {
    return !isa<MemoryEffects::Read>(effect.getEffect()) &&
           (effect.getResource() == sim::HeapResource::get() ||
            effect.getResource() == SideEffects::DefaultResource::get());
  });
}

namespace {

/// Whether `reference` names storage on every path: a whole variable, or a
/// constant selection of one.
bool alwaysNamesStorage(Value reference) {
  while (auto field = reference.getDefiningOp<sim::SimRefSubelementOp>())
    reference = field.getInput();
  if (reference.getDefiningOp<sim::SimContextStorageOp>() ||
      reference.getDefiningOp<sim::SimRefAllocOp>())
    return true;
  auto argument = dyn_cast<BlockArgument>(reference);
  auto function =
      argument ? dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp())
               : sim::SimFuncOp();
  return function && argument.getOwner() == &function.getBody().front() &&
         function.getArgAttr(argument.getArgNumber(),
                             sim::metadata::DescriptorId::getNameStr());
}

/// Whether a use of the memory of `value` reads it other than by a copy of
/// bytes or in a runtime call: a part alone, or the words of a nonblocking
/// assignment that generated code stages.
bool isReadByWords(Value value) {
  return llvm::any_of(value.getUsers(), [](Operation *user) {
    if (isPartInPlace(user))
      return isReadByWords(user->getResult(0));
    return isa<sim::SimNBAEnqueueOp, sim::SimAggregateExtractOp,
               sim::SimArrayDynExtractOp, sim::SimUnionExtractOp>(user);
  });
}

/// Whether every use of `value`, and of its parts in place, follows its
/// definition in one block with no operation between them for which
/// `interrupts` holds.
bool usesFollowDefinition(Value value,
                          llvm::function_ref<bool(Operation *)> interrupts) {
  llvm::SmallPtrSet<Operation *, 4> pending;
  Operation *definition = value.getDefiningOp();
  SmallVector<Value> aliases{value};
  while (!aliases.empty())
    for (Operation *user : aliases.pop_back_val().getUsers()) {
      if (user->getBlock() != definition->getBlock())
        return false;
      pending.insert(user);
      if (isPartInPlace(user))
        aliases.push_back(user->getResult(0));
    }
  for (Operation *operation = definition->getNextNode();
       operation && !pending.empty(); operation = operation->getNextNode()) {
    if (pending.erase(operation) && pending.empty())
      return true;
    if (interrupts(operation))
      return false;
  }
  return pending.empty();
}

/// The operand whose bytes the result of `operation` starts with, if any.
Value getContinuedOperand(Operation *operation) {
  return isa<sim::SimAggregateCreateEventsOp, sim::SimAggregateCreateStringsOp,
             sim::SimAggregateInsertOp, sim::SimArrayDynInsertOp>(operation)
             ? operation->getOperand(0)
             : Value();
}

/// Whether `consumer` is the last to read `value`, in the same block.
bool isLastUser(Operation *consumer, Value value) {
  return value.getParentBlock() == consumer->getBlock() &&
         llvm::all_of(value.getUses(), [&](OpOperand &use) {
           Operation *user = use.getOwner();
           return user == consumer ? use.getOperandNumber() == 0
                                   : user->getBlock() == consumer->getBlock() &&
                                         llvm::none_of(user->getResultTypes(),
                                                       isWideAggregate) &&
                                         user->isBeforeInBlock(consumer);
         });
}

/// Fill the `total` bytes at `address`, whose first `prefix` bytes hold the
/// value, with copies of that prefix.
void repeatPrefix(ConversionPatternRewriter &rewriter, Location location,
                  Value address, uint64_t prefix, uint64_t total) {
  while (prefix < total) {
    uint64_t bytes = std::min(prefix, total - prefix);
    Value target = byteGEP(rewriter, location, address, prefix);
    Value size = llvmConstant(rewriter, location, rewriter.getI64Type(), bytes);
    LLVM::MemcpyOp::create(rewriter, location, target, address, size, false);
    prefix += bytes;
  }
}

void fillBytes(ConversionPatternRewriter &rewriter, Location location,
               Value address, uint8_t byte, uint64_t bytes) {
  Value value = llvmConstant(rewriter, location, rewriter.getI8Type(), byte);
  Value size = llvmConstant(rewriter, location, rewriter.getI64Type(), bytes);
  LLVM::MemsetOp::create(rewriter, location, address, value, size, false);
}

/// Store the constant `plane` of a `type` at `address`. The code grows with
/// the number of distinct members, not with array bounds.
void storeConstantPlane(ConversionPatternRewriter &rewriter, Location location,
                        Type type, APInt plane, Value address) {
  uint64_t bytes = llvm::divideCeil(plane.getBitWidth(), 8u);
  plane = plane.zext(bytes * 8);
  if (plane.isSplat(8)) {
    fillBytes(rewriter, location, address,
              static_cast<uint8_t>(plane.extractBitsAsZExtValue(8, 0)), bytes);
    return;
  }
  std::optional<uint64_t> stride = sim::getArrayElementStorageStride(type);
  if (isa<sim::UnpackedArrayType>(type) && stride && *stride != 0 &&
      *stride * 8 < plane.getBitWidth()) {
    // Eight elements end at a byte boundary whatever their stride is.
    uint64_t period = *stride % 8 == 0 ? *stride / 8 : *stride;
    if (bytes % period == 0 && plane.isSplat(period * 8)) {
      Type element = sim::getAggregateElementType(type, 0);
      storeConstantPlane(rewriter, location,
                         *stride % 8 == 0 ? element : rewriter.getI8Type(),
                         plane.extractBits(period * 8, 0), address);
      repeatPrefix(rewriter, location, address, period, bytes);
      return;
    }
  }
  if (isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type)) {
    fillBytes(rewriter, location, address, 0, bytes);
    APInt rest = plane;
    // A union's default is its first member's (IEEE 1800-2023 7.3).
    unsigned members = isa<sim::UnpackedUnionType>(type)
                           ? 1
                           : sim::getAggregateNumElements(type);
    for (unsigned index = 0; index != members; ++index) {
      auto field = sim::getAggregateProvenanceSubelement(type, index);
      if (!field || field->first % 8 != 0 || field->second < 64)
        continue;
      APInt member = plane.extractBits(field->second, field->first);
      if (!member.isZero())
        storeConstantPlane(
            rewriter, location, sim::getAggregateElementType(type, index),
            member, byteGEP(rewriter, location, address, field->first / 8));
      rest.clearBits(field->first, field->first + field->second);
    }
    // The members that remain share bytes with their neighbors.
    for (uint64_t byte = 0; byte < bytes; byte += 8) {
      unsigned width = std::min<uint64_t>(64, (bytes - byte) * 8);
      if (rest.extractBitsAsZExtValue(width, byte * 8))
        storeAt(rewriter, location, address, byte,
                llvmConstant(rewriter, location, rewriter.getIntegerType(width),
                             plane.extractBitsAsZExtValue(width, byte * 8)),
                1);
    }
    return;
  }
  for (uint64_t byte = 0; byte < bytes; byte += 8) {
    unsigned width = std::min<uint64_t>(64, (bytes - byte) * 8);
    storeAt(rewriter, location, address, byte,
            llvmConstant(rewriter, location, rewriter.getIntegerType(width),
                         plane.extractBitsAsZExtValue(width, byte * 8)),
            1);
  }
}

} // namespace

SmallVector<Value> allocateAggregate(ConversionPatternRewriter &rewriter,
                                     Value value) {
  Type type = value.getType();
  uint64_t bytes = llvm::divideCeil(*nativeStateWidth(type), 8u);
  Operation *lastUser = getLastMemoryUser(value);
  SmallVector<Value> planes;
  for (unsigned plane = 0; plane != (containsLogic(type) ? 2 : 1); ++plane)
    planes.push_back(
        allocatePlaneBuffer(rewriter, value.getLoc(), bytes, lastUser));
  return planes;
}

SmallVector<Value> allocateReadBuffers(ConversionPatternRewriter &rewriter,
                                       const LocalStorageLowering *locals,
                                       Value result, uint8_t unknown) {
  if (!locals || !locals->isMemoryValue(result))
    return {};
  SmallVector<Value> planes = allocateAggregate(rewriter, result);
  uint64_t bytes = llvm::divideCeil(*nativeStateWidth(result.getType()), 8u);
  for (auto [index, plane] : llvm::enumerate(planes))
    fillBytes(rewriter, result.getLoc(), plane, index == 0 ? 0 : unknown,
              bytes);
  return planes;
}

SmallVector<Value> continueAggregate(ConversionPatternRewriter &rewriter,
                                     const LocalStorageLowering &locals,
                                     Value input, ValueRange planes,
                                     Value result) {
  if (locals.continuesInPlace(input))
    return llvm::to_vector(planes);
  SmallVector<Value> buffers = allocateAggregate(rewriter, result);
  Value bytes =
      llvmConstant(rewriter, result.getLoc(), rewriter.getI64Type(),
                   llvm::divideCeil(*nativeStateWidth(result.getType()), 8u));
  for (auto [buffer, plane] : llvm::zip_equal(buffers, planes))
    LLVM::MemcpyOp::create(rewriter, result.getLoc(), buffer, plane, bytes,
                           false);
  return buffers;
}

namespace {

class WideAggregateDefaultConversion final
    : public OpConversionPattern<sim::SimAggregateDefaultOp> {
public:
  WideAggregateDefaultConversion(const TypeConverter &converter,
                                 MLIRContext *context,
                                 const LocalStorageLowering &locals)
      : OpConversionPattern(converter, context, PatternBenefit(2)),
        locals(locals) {}
  LogicalResult
  matchAndRewrite(sim::SimAggregateDefaultOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (!locals.isMemoryValue(op.getResult()))
      return failure();
    Type type = op.getResult().getType();
    SmallVector<Value> planes = allocateAggregate(rewriter, op.getResult());
    storeDefaultPlanes(rewriter, op.getLoc(), type, planes.front(),
                       planes.size() == 2 ? planes[1] : Value());
    rewriter.replaceOpWithMultiple(op, {ValueRange(planes)});
    return success();
  }

private:
  const LocalStorageLowering &locals;
};

class WideAggregateSplatConversion final
    : public OpConversionPattern<sim::SimAggregateSplatOp> {
public:
  WideAggregateSplatConversion(const TypeConverter &converter,
                               MLIRContext *context,
                               const LocalStorageLowering &locals)
      : OpConversionPattern(converter, context, PatternBenefit(2)),
        locals(locals) {}
  LogicalResult
  matchAndRewrite(sim::SimAggregateSplatOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (!locals.isMemoryValue(op.getResult()))
      return failure();
    Location location = op.getLoc();
    auto layout = sim::getSplatLayout(op);
    if (!layout || layout->strideBits % 8)
      return failure();
    uint64_t stride = layout->strideBits / 8;
    uint64_t elementBytes =
        llvm::divideCeil(*nativeStateWidth(op.getInput().getType()), 8u);
    SmallVector<Value> planes = allocateAggregate(rewriter, op.getResult());
    for (auto [index, plane] : llvm::enumerate(planes)) {
      Value element = adaptor.getInput()[index];
      if (elementBytes != stride)
        fillBytes(rewriter, location, plane, 0, stride);
      if (isa<LLVM::LLVMPointerType>(element.getType()))
        LLVM::MemcpyOp::create(rewriter, location, plane, element,
                               llvmConstant(rewriter, location,
                                            rewriter.getI64Type(),
                                            elementBytes),
                               false);
      else
        storeAt(rewriter, location, plane, 0, element, 1);
      repeatPrefix(rewriter, location, plane, stride, stride * layout->count);
    }
    rewriter.replaceOpWithMultiple(op, {ValueRange(planes)});
    return success();
  }

private:
  const LocalStorageLowering &locals;
};

/// The runtime stores each new event or string at its place in the value plane.
template <typename OpType>
class WideAggregateCreateConversion final : public OpConversionPattern<OpType> {
public:
  WideAggregateCreateConversion(const TypeConverter &converter,
                                MLIRContext *context,
                                const LocalStorageLowering &locals)
      : OpConversionPattern<OpType>(converter, context, PatternBenefit(2)),
        locals(locals) {}
  LogicalResult
  matchAndRewrite(OpType op,
                  typename OpConversionPattern<OpType>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (!locals.isMemoryValue(op.getResult()))
      return failure();
    SmallVector<Value> planes = continueAggregate(
        rewriter, locals, op.getInput(), adaptor.getInput(), op.getResult());
    planes.front() = createAggregateMembers(rewriter, op, planes.front());
    rewriter.replaceOpWithMultiple(op, {ValueRange(planes)});
    return success();
  }

private:
  const LocalStorageLowering &locals;
};

} // namespace

SmallVector<uint64_t> getAggregateMemberTable(Operation *operation) {
  Type type = operation->getResult(0).getType();
  if (isa<sim::SimAggregateCreateEventsOp>(operation)) {
    SmallVector<int64_t> offsets;
    analysis::appendEventOffsets(type, 0, offsets);
    return SmallVector<uint64_t>(offsets.begin(), offsets.end());
  }
  SmallVector<analysis::StringDefault> defaults;
  analysis::appendStringDefaults(type, 0, defaults);
  if (defaults.empty())
    return {};
  return analysis::encodeStringDefaults(defaults);
}

Value createAggregateMembers(ConversionPatternRewriter &rewriter,
                             Operation *operation, Value plane) {
  SmallVector<uint64_t> words = getAggregateMemberTable(operation);
  if (words.empty())
    return plane;
  Location location = operation->getLoc();
  Type i64 = rewriter.getI64Type();
  Value table, temporary;
  if (auto name = native::get<native::AggregateMemberTable>(operation)) {
    table = LLVM::AddressOfOp::create(
        rewriter, location, LLVM::LLVMPointerType::get(rewriter.getContext()),
        name.getValue());
  } else {
    auto type = LLVM::LLVMArrayType::get(i64, words.size());
    SmallVector<int64_t> entries(words.begin(), words.end());
    table = temporary = beginTemporary(rewriter, location, type, 8);
    LLVM::StoreOp::create(
        rewriter, location,
        LLVM::ConstantOp::create(rewriter, location, type,
                                 rewriter.getI64TensorAttr(entries)),
        table, 8);
  }
  bool inMemory = isa<LLVM::LLVMPointerType>(plane.getType());
  Value value = plane;
  if (!inMemory) {
    value = beginTemporary(rewriter, location, plane.getType(), 8);
    LLVM::StoreOp::create(rewriter, location, plane, value, 8);
  }
  auto call = [&](NativeRuntimeEntry entry, ValueRange operands) {
    return LLVM::CallOp::create(
               rewriter, location, TypeRange{rewriter.getI32Type()},
               getNativeRuntimeCallee(rewriter.getContext(), entry), operands)
        .getResult();
  };
  Value context, status;
  if (isa<sim::SimAggregateCreateEventsOp>(operation)) {
    context = managedContext(rewriter, location);
    status = call(NativeRuntimeEntry::SchedulerEventsCreateAt,
                  {context, value, table,
                   llvmConstant(rewriter, location, i64, words.size())});
  } else {
    Value lane;
    std::tie(context, lane) = managedContextAndLane(rewriter, location);
    uint64_t bytes = llvm::divideCeil(
        *nativeStateWidth(operation->getResult(0).getType()), 8u);
    Value size = llvmConstant(rewriter, location, i64, bytes);
    status = call(NativeRuntimeEntry::StringsCreateAt,
                  {lane, value, size, table,
                   llvmConstant(rewriter, location, i64, words.size())});
  }
  reportManagedStatus(rewriter, location, context, status);
  if (!inMemory) {
    plane = LLVM::LoadOp::create(rewriter, location, plane.getType(), value, 8);
    endTemporary(rewriter, location, value);
  }
  if (temporary)
    endTemporary(rewriter, location, temporary);
  return plane;
}

Value getPlaneAddress(OpBuilder &builder, Location location, Type type,
                      Value plane, unsigned alignment) {
  if (isWideAggregate(type) && isa<LLVM::LLVMPointerType>(plane.getType()))
    return plane;
  Value address = entryAlloca(builder, location, plane.getType(), 1, alignment);
  LLVM::StoreOp::create(builder, location, plane, address, alignment);
  return address;
}

Operation *getLastMemoryUser(Value value) {
  Block *block = value.getParentBlock();
  Operation *last = value.getDefiningOp();
  SmallVector<Value> aliases{value};
  while (!aliases.empty())
    for (Operation *user : aliases.pop_back_val().getUsers()) {
      if (user->getBlock() != block || user->hasTrait<OpTrait::IsTerminator>())
        return nullptr;
      if (!last || last->isBeforeInBlock(user))
        last = user;
      // Such a result may be the same memory.
      for (Value result : user->getResults())
        if (isWideAggregate(result.getType()))
          aliases.push_back(result);
    }
  return last;
}

Value allocatePlaneBuffer(ConversionPatternRewriter &rewriter,
                          Location location, uint64_t bytes,
                          Operation *lastUser) {
  if (fitsStackBuffer(bytes) || !lastUser)
    return entryAlloca(rewriter, location, rewriter.getI8Type(), bytes, 8);
  auto call = [&](NativeRuntimeEntry entry, TypeRange results, Value operand) {
    return LLVM::CallOp::create(
        rewriter, location, results,
        getNativeRuntimeCallee(rewriter.getContext(), entry), operand);
  };
  Value buffer =
      call(NativeRuntimeEntry::AggregateBufferAllocate,
           LLVM::LLVMPointerType::get(rewriter.getContext()),
           llvmConstant(rewriter, location, rewriter.getI64Type(), bytes))
          .getResult();
  OpBuilder::InsertionGuard guard(rewriter);
  rewriter.setInsertionPointAfter(lastUser);
  call(NativeRuntimeEntry::AggregateBufferRelease, {}, buffer);
  return buffer;
}

void storeDefaultPlanes(ConversionPatternRewriter &rewriter, Location location,
                        Type type, Value value, Value unknown) {
  analysis::DefaultStoragePlanes defaults =
      analysis::getDefaultStoragePlanes(type);
  storeConstantPlane(rewriter, location, type, defaults.value, value);
  if (unknown)
    storeConstantPlane(rewriter, location, type, defaults.unknown, unknown);
}

void LocalStorageLowering::planWideAggregates(
    sim::SimFuncOp function, const analysis::LocalStorageAnalysis &analysis,
    const DenseSet<Value> &knownReferences, bool suspends,
    SmallVectorImpl<sim::SimRefLoadOp> &reads) {
  // Local storage of the native invocation is accessed as a whole or through
  // its own element accesses.
  auto acceptsWholeReference = [&](Value reference) {
    return !analysis.lookup(reference) || isWholeAllocation(reference);
  };
  auto isComparedArrayCandidate = [&](Value value) {
    if (!isa<sim::UnpackedArrayType>(value.getType()))
      return false;
    std::optional<unsigned> width = nativeStateWidth(value.getType());
    if (!width || *width <= 128 || value.use_empty())
      return false;
    if (!llvm::all_of(value.getUsers(), [](Operation *user) {
          return isa<sim::SimArrayCompareOp>(user);
        }))
      return false;
    Operation *op = value.getDefiningOp();
    return isa_and_present<
        sim::SimRefLoadOp, sim::SimManagedLoadOp, sim::SimManagedElementLoadOp,
        sim::SimAggregateDefaultOp, sim::SimAggregateSplatOp,
        sim::SimAggregateConstructOp, sim::SimContainerExportFixedOp,
        sim::SimContainerReadOp, sim::SimQueuePopOp, sim::SimAssocReadOp,
        sim::SimAssocTryReadOp>(op);
  };
  auto isInMemory = [&](Value value) {
    Operation *operation = value.getDefiningOp();
    if (auto load = dyn_cast_if_present<sim::SimRefLoadOp>(operation)) {
      if (auto source = analysis.lookup(load.getReference())) {
        if (!isWholeAllocation(load.getReference()) ||
            source.getInitialValue().getType() != load.getType())
          return false;
      }
    } else if (auto splat =
                   dyn_cast_if_present<sim::SimAggregateSplatOp>(operation)) {
      if (*sim::getArrayElementStorageStride(splat.getType()) % 8 != 0)
        return false;
    } else if (!isa_and_present<
                   sim::SimManagedLoadOp, sim::SimManagedElementLoadOp,
                   sim::SimAggregateDefaultOp, sim::SimAggregateCreateEventsOp,
                   sim::SimAggregateCreateStringsOp>(operation)) {
      if (isa_and_present<sim::SimContainerExportFixedOp,
                          sim::SimContainerReadOp, sim::SimQueuePopOp,
                          sim::SimAssocReadOp, sim::SimAssocTryReadOp>(
              operation)) {
        // The runtime fills whole bytes.
        if (*nativeStateWidth(value.getType()) % 8 != 0)
          return false;
      } else if (!operation || !isMemoryPart(operation)) {
        return false;
      }
    }
    // A buffer belongs to the native invocation, which ends at a suspension.
    if (suspends && !usesFollowDefinition(value, sim::isSuspensionOp))
      return false;
    return llvm::all_of(value.getUsers(), [&](Operation *user) {
      if (auto store = dyn_cast<sim::SimRefStoreOp>(user))
        return acceptsWholeReference(store.getReference());
      if (isa<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp,
              sim::SimUnionExtractOp, sim::SimAggregateInsertOp,
              sim::SimArrayDynInsertOp, sim::SimAggregateConstructOp,
              sim::SimUnionConstructOp>(user))
        return isMemoryPart(user);
      return isa<
          sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
          sim::SimReferencePathNBAEnqueueOp, sim::SimContainerImportFixedOp,
          sim::SimContainerWriteOp, sim::SimQueuePushBackOp,
          sim::SimQueueInsertOp, sim::SimMailboxTryPutOp, sim::SimAssocWriteOp,
          sim::SimRefAllocOp, sim::SimManagedStoreOp,
          sim::SimManagedElementStoreOp, sim::SimAggregateSplatOp,
          sim::SimAggregateCreateEventsOp, sim::SimAggregateCreateStringsOp,
          sim::SimClassRootBindOp, sim::SimArrayCompareOp>(user);
    });
  };
  // An operation has one form for its wide operands and results, so values
  // that such operations connect are all in memory or all integers.
  llvm::EquivalenceClasses<void *> groups;
  DenseSet<void *> integers;
  SmallVector<Value> values;
  function.walk([&](Operation *operation) {
    for (Value value : operation->getResults()) {
      bool wide = isWideAggregate(value.getType());
      if ((!wide && !isComparedArrayCandidate(value)) || isMemoryValue(value))
        continue;
      values.push_back(value);
      groups.insert(value.getAsOpaquePointer());
      if (!isInMemory(value))
        integers.insert(value.getAsOpaquePointer());
      if (wide &&
          isa<sim::SimAggregateSplatOp, sim::SimAggregateCreateEventsOp,
              sim::SimAggregateCreateStringsOp, sim::SimAggregateExtractOp,
              sim::SimArrayDynExtractOp, sim::SimUnionExtractOp,
              sim::SimAggregateInsertOp, sim::SimArrayDynInsertOp,
              sim::SimAggregateConstructOp, sim::SimUnionConstructOp>(
              operation))
        for (Value operand : operation->getOperands()) {
          if (!isWideAggregate(operand.getType()))
            continue;
          groups.unionSets(value.getAsOpaquePointer(),
                           operand.getAsOpaquePointer());
          // A block argument is an integer.
          if (isa<BlockArgument>(operand) && !isMemoryValue(operand))
            integers.insert(operand.getAsOpaquePointer());
        }
    }
  });
  DenseSet<void *> integerGroups;
  for (void *value : integers)
    integerGroups.insert(groups.getLeaderValue(value));
  for (Value value : values) {
    if (integerGroups.contains(
            groups.getLeaderValue(value.getAsOpaquePointer())))
      continue;
    memoryValues.insert(value);
    Operation *operation = value.getDefiningOp();
    if (auto load = dyn_cast<sim::SimManagedElementLoadOp>(operation);
        isa<sim::SimManagedLoadOp>(operation) ||
        (load && load.getIndices().empty())) {
      // A consumer that writes the value to another property of its type
      // leaves it in place, also when that is the property it came from.
      if (usesFollowDefinition(value, [&](Operation *between) {
            auto store = dyn_cast<sim::SimManagedStoreOp>(between);
            return mayChangeHeap(between) &&
                   !(store && store.getValue() == value);
          }))
        borrowedValues.insert(value);
    } else if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
      if (!knownReferences.contains(load.getReference()) &&
          !alwaysNamesStorage(load.getReference()))
        guardedReads.insert(value);
      // Such a read of a variable in place would bypass the typed accesses of
      // its state plane.
      else if (!isReadByWords(value))
        reads.push_back(load);
    }
  }
}

LogicalResult
LocalStorageLowering::verifyIntegerAggregates(Operation *function) const {
  auto verify = [&](Value value) -> LogicalResult {
    if (value.use_empty() || !isWideAggregate(value.getType()) ||
        isMemoryValue(value))
      return success();
    unsigned width = *nativeStateWidth(value.getType());
    if (width <= IntegerType::kMaxWidth)
      return success();
    return emitError(value.getLoc())
           << "an unpacked aggregate value of " << width
           << " bits is passed, returned or selected as a whole, which native "
              "code supports up to "
           << IntegerType::kMaxWidth << " bits";
  };
  WalkResult result = function->walk([&](Operation *operation) {
    for (Value value : operation->getResults())
      if (failed(verify(value)))
        return WalkResult::interrupt();
    for (Region &region : operation->getRegions())
      for (Block &block : region)
        for (Value argument : block.getArguments())
          if (failed(verify(argument)))
            return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return failure(result.wasInterrupted());
}

void LocalStorageLowering::planContinuedAggregates(sim::SimFuncOp function) {
  function.walk([&](Operation *operation) {
    Value input = getContinuedOperand(operation);
    if (input && memoryValues.contains(input) &&
        !borrowedValues.contains(input) &&
        !isPartInPlace(input.getDefiningOp()) && isLastUser(operation, input))
      continuedValues.insert(input);
  });
}

void populateWideAggregateConversionPatterns(
    RewritePatternSet &patterns, TypeConverter &converter,
    const LocalStorageLowering &locals) {
  patterns.add<WideAggregateDefaultConversion, WideAggregateSplatConversion,
               WideAggregateCreateConversion<sim::SimAggregateCreateEventsOp>,
               WideAggregateCreateConversion<sim::SimAggregateCreateStringsOp>>(
      converter, patterns.getContext(), locals);
}

} // namespace talos::detail
