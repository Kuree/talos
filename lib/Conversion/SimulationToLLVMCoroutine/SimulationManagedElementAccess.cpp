//===- SimulationManagedElementAccess.cpp - Parts of wide properties ------===//
//
// The frontend reads and writes one element of a class property through the
// value of the whole property. For an aggregate that this conversion keeps in
// memory (see SimulationWideAggregateLowering.cpp) those accesses become
// managed.element_load and managed.element_store, which touch only the bits
// they select.
//
//===----------------------------------------------------------------------===//

#include "NativeStateAccess.h"
#include "SimulationLocalStorageLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/SimulationStorageAnalysis.h"

#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/MathExtras.h"

using namespace mlir;

namespace talos::detail {
namespace {

/// The steps from a field to one of its parts, as managed.element_load has
/// them.
struct ElementPath {
  SmallVector<int64_t> steps;
  SmallVector<Value> indices;

  void push(int64_t step) { steps.push_back(step); }
  void push(Value index) {
    steps.push_back(ShapedType::kDynamic);
    indices.push_back(index);
  }
};

/// Append the step that `operation` takes from its unpacked operand 0, if it
/// is a selection or an update of one part.
bool appendStep(Operation *operation, ElementPath &path) {
  if (!operation || operation->getNumOperands() == 0 ||
      !isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
          operation->getOperand(0).getType()))
    return false;
  if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(operation))
    path.push(static_cast<int64_t>(extract.getIndex()));
  else if (auto insert = dyn_cast<sim::SimAggregateInsertOp>(operation))
    path.push(static_cast<int64_t>(insert.getIndex()));
  else if (auto extract = dyn_cast<sim::SimArrayDynExtractOp>(operation))
    path.push(extract.getIndex());
  else if (auto insert = dyn_cast<sim::SimArrayDynInsertOp>(operation))
    path.push(insert.getIndex());
  else
    return false;
  return true;
}

/// Whether two references name the same field of the same object.
bool isSameField(Value left, Value right) {
  if (left == right)
    return true;
  auto leftField = left.getDefiningOp<sim::SimClassFieldRefOp>();
  auto rightField = right.getDefiningOp<sim::SimClassFieldRefOp>();
  return leftField && rightField &&
         leftField.getObject() == rightField.getObject() &&
         leftField.getFieldAttr() == rightField.getFieldAttr();
}

/// Whether the heap keeps its contents from after `first` up to `last`, which
/// follows it in the same block.
bool isHeapUnchanged(Operation *first, Operation *last) {
  if (first->getBlock() != last->getBlock() || !first->isBeforeInBlock(last))
    return false;
  for (Operation *operation = first->getNextNode(); operation != last;
       operation = operation->getNextNode())
    if (mayChangeHeap(operation))
      return false;
  return true;
}

/// Whether `value` is the part of `field` at `path` as it is before `user`.
bool holdsPart(Value value, Value field, ElementPath path, Operation *user) {
  while (!path.steps.empty()) {
    Operation *extract = value.getDefiningOp();
    ElementPath step;
    if (!isa_and_present<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp>(
            extract) ||
        !appendStep(extract, step) || step.steps.back() != path.steps.back())
      return false;
    if (!step.indices.empty() &&
        step.indices.back() != path.indices.pop_back_val())
      return false;
    path.steps.pop_back();
    value = extract->getOperand(0);
  }
  auto load = value.getDefiningOp<sim::SimManagedLoadOp>();
  return load && isSameField(load.getReference(), field) &&
         isHeapUnchanged(load, user);
}

/// Whether the part of `type` at `path` starts and ends at byte boundaries
/// for every index.
bool isByteAligned(Type type, ArrayRef<int64_t> path) {
  for (int64_t step : path) {
    if (isa<sim::UnpackedArrayType>(type)) {
      std::optional<uint64_t> stride = sim::getArrayElementStorageStride(type);
      if (!stride || *stride % 8 != 0)
        return false;
      step = 0;
    }
    auto part = sim::getAggregateProvenanceSubelement(type, step);
    if (!part || part->first % 8 != 0)
      return false;
    type = sim::getAggregateElementType(type, step);
  }
  return *nativeStateWidth(type) % 8 == 0;
}

/// Whether an element access can reach the part: a wide part is copied as
/// bytes.
bool isAccessible(Type field, ArrayRef<int64_t> path, Type part) {
  return nativeStateWidth(part) &&
         (!isWideAggregate(part) || isByteAligned(field, path));
}

/// Erase `operation` if nothing uses it, and then its operands likewise.
void eraseIfUnused(Operation *operation) {
  llvm::SetVector<Operation *> pending;
  pending.insert(operation);
  while (!pending.empty()) {
    operation = pending.pop_back_val();
    if (!operation->use_empty() || !(isMemoryEffectFree(operation) ||
                                     isa<sim::SimManagedLoadOp>(operation)))
      continue;
    for (Value operand : operation->getOperands())
      if (Operation *definition = operand.getDefiningOp())
        pending.insert(definition);
    operation->erase();
  }
}

/// A store of the property's own value with one part replaced writes only that
/// part.
void fuseStore(sim::SimManagedStoreOp store) {
  Value value = store.getValue();
  Type field = value.getType();
  ElementPath path, found;
  Value part;
  while (isa_and_present<sim::SimAggregateInsertOp, sim::SimArrayDynInsertOp>(
      value.getDefiningOp())) {
    Operation *insert = value.getDefiningOp();
    if (!holdsPart(insert->getOperand(0), store.getReference(), path, store) ||
        !appendStep(insert, path))
      break;
    value = insert->getOperand(1);
    if (!isAccessible(field, path.steps, value.getType()))
      continue;
    found = path;
    part = value;
  }
  if (!part)
    return;
  OpBuilder builder(store);
  auto access = sim::SimManagedElementStoreOp::create(
      builder, store.getLoc(), part, store.getReference(), found.indices,
      found.steps);
  if (native::has<native::PrivateClassField>(store))
    native::mark<native::PrivateClassField>(access);
  Operation *whole = store.getValue().getDefiningOp();
  store.erase();
  eraseIfUnused(whole);
}

/// Replace the selections from `value`, the part of `load` at `path`.
void fuseSelections(sim::SimManagedLoadOp load, Value value,
                    const ElementPath &path, bool suspends) {
  for (Operation *user : llvm::to_vector(value.getUsers())) {
    ElementPath selected = path;
    if (!isa<sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp>(user) ||
        !appendStep(user, selected))
      continue;
    Value result = user->getResult(0);
    fuseSelections(load, result, selected, suspends);
    if (result.use_empty()) {
      user->erase();
      continue;
    }
    if (!isAccessible(load.getType(), selected.steps, result.getType()))
      continue;
    OpBuilder builder(user);
    if (!isHeapUnchanged(load, user)) {
      // Read where the property was read. An index that is computed later
      // keeps the whole value. A suspension keeps it as well: the frame of
      // the process is planned for the values that cross it now.
      auto isDefinedBefore = [&](Value index) {
        Operation *definition = index.getDefiningOp();
        return index.getParentBlock() != load->getBlock() || !definition ||
               definition->isBeforeInBlock(load);
      };
      if (suspends || !llvm::all_of(selected.indices, isDefinedBefore) ||
          (user->getBlock() != load->getBlock() &&
           !llvm::all_of(selected.indices, [&](Value index) {
             return index.getParentBlock() == load->getBlock();
           })))
        continue;
      builder.setInsertionPointAfter(load);
    }
    result.replaceAllUsesWith(sim::SimManagedElementLoadOp::create(
        builder, user->getLoc(), result.getType(), load.getReference(),
        selected.indices, selected.steps));
    user->erase();
  }
}

/// One part of a field's storage planes.
struct ElementAddress {
  uint64_t constantBits = 0;
  /// Bits past `constantBits`, and whether every index names an element;
  /// null without index operands.
  Value dynamicBits;
  Value valid;
  bool byteAligned = true;
};

FailureOr<ElementAddress> lowerElementPath(ConversionPatternRewriter &rewriter,
                                           Location location, Type type,
                                           ArrayRef<int64_t> path,
                                           ArrayRef<ValueRange> indices) {
  ElementAddress address;
  address.byteAligned = isByteAligned(type, path);
  for (int64_t step : path) {
    if (ShapedType::isDynamic(step)) {
      std::optional<DynamicArrayAddress> element =
          lowerDynamicArrayAddress(rewriter, location, type, indices.front());
      if (!element)
        return failure();
      indices = indices.drop_front();
      auto combine = [&](auto create, Value &total, Value value) {
        total = total ? create(total, value) : value;
      };
      combine(
          [&](Value left, Value right) -> Value {
            return arith::AddIOp::create(rewriter, location, left, right);
          },
          address.dynamicBits, element->offset);
      combine(
          [&](Value left, Value right) -> Value {
            return arith::AndIOp::create(rewriter, location, left, right);
          },
          address.valid, element->valid);
      step = 0;
    } else {
      auto part = sim::getAggregateProvenanceSubelement(type, step);
      if (!part)
        return failure();
      address.constantBits += part->first;
    }
    type = sim::getAggregateElementType(type, step);
  }
  return address;
}

/// The bytes of a plane that hold a part, and the part's first bit in them.
struct PlaneWindow {
  Value address;
  IntegerType type;
  Value shift; // Null at bit zero.
};

/// The window of `width` bits at `element` in the plane of `planeBytes` bytes
/// at `plane`. It lies inside the plane.
PlaneWindow getWindow(ConversionPatternRewriter &rewriter, Location location,
                      Value plane, uint64_t planeBytes,
                      const ElementAddress &element, unsigned width) {
  Type i64 = rewriter.getI64Type();
  auto constant = [&](uint64_t value) {
    return llvmConstant(rewriter, location, i64, value);
  };
  bool aligned = element.byteAligned ||
                 (!element.dynamicBits && element.constantBits % 8 == 0);
  uint64_t bytes = llvm::divideCeil(width + (aligned ? 0 : 7), 8);
  IntegerType type = rewriter.getIntegerType(bytes * 8);
  if (!element.dynamicBits) {
    uint64_t start = std::min(element.constantBits / 8, planeBytes - bytes);
    uint64_t shift = element.constantBits - start * 8;
    return {createAddressAt(rewriter, location, plane, Value(), start), type,
            shift ? llvmConstant(rewriter, location, type, shift) : Value()};
  }
  Value bits = arith::AddIOp::create(rewriter, location, element.dynamicBits,
                                     constant(element.constantBits));
  Value start = arith::ShRUIOp::create(rewriter, location, bits, constant(3));
  if (aligned)
    return {createAddressAt(rewriter, location, plane, start, 0), type, {}};
  start = arith::MinUIOp::create(rewriter, location, start,
                                 constant(planeBytes - bytes));
  Value shift = arith::SubIOp::create(
      rewriter, location, bits,
      arith::ShLIOp::create(rewriter, location, start, constant(3)));
  return {createAddressAt(rewriter, location, plane, start, 0), type,
          resizeNativeInteger(rewriter, location, shift, type)};
}

Value loadWindow(ConversionPatternRewriter &rewriter, Location location,
                 const PlaneWindow &window, unsigned width) {
  Value value = loadAt(rewriter, location, window.address, 0, window.type, 1);
  if (window.shift)
    value = arith::ShRUIOp::create(rewriter, location, value, window.shift);
  return resizeNativeInteger(rewriter, location, value,
                             rewriter.getIntegerType(width));
}

void storeWindow(ConversionPatternRewriter &rewriter, Location location,
                 const PlaneWindow &window, Value value) {
  unsigned width = cast<IntegerType>(value.getType()).getWidth();
  if (width != window.type.getWidth()) {
    APInt ones = APInt::getLowBitsSet(window.type.getWidth(), width);
    Value mask =
        arith::ConstantOp::create(rewriter, location, window.type,
                                  rewriter.getIntegerAttr(window.type, ones));
    value = resizeNativeInteger(rewriter, location, value, window.type);
    if (window.shift) {
      mask = arith::ShLIOp::create(rewriter, location, mask, window.shift);
      value = arith::ShLIOp::create(rewriter, location, value, window.shift);
    }
    Value keep = arith::XOrIOp::create(
        rewriter, location, mask,
        arith::ConstantOp::create(
            rewriter, location, window.type,
            rewriter.getIntegerAttr(
                window.type, APInt::getAllOnes(window.type.getWidth()))));
    Value old = loadAt(rewriter, location, window.address, 0, window.type, 1);
    value = arith::OrIOp::create(
        rewriter, location,
        arith::AndIOp::create(rewriter, location, old, keep), value);
  }
  storeAt(rewriter, location, window.address, 0, value, 1);
}

/// Split the block before `op` and continue after a branch to a new block
/// that runs when `condition` holds. Returns that block, whose end is open.
Block *beginConditional(ConversionPatternRewriter &rewriter, Operation *op,
                        Value condition, Block *&resume) {
  Block *head = rewriter.getInsertionBlock();
  resume = rewriter.splitBlock(head, Block::iterator(op));
  Block *body = rewriter.createBlock(resume);
  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, op->getLoc(), condition, body, resume);
  rewriter.setInsertionPointToStart(body);
  return body;
}

/// The storage planes of a field.
FailureOr<analysis::SimulationStorageProperties>
getFieldStorage(sim::ManagedRefType reference, const llvm::DataLayout &layout) {
  llvm::DataLayout local(layout.getStringRepresentation());
  llvm::LLVMContext context;
  return analysis::getSimulationStorageProperties(reference.getElementType(),
                                                  local, context);
}

class ManagedElementLoadConversion final
    : public OpConversionPattern<sim::SimManagedElementLoadOp> {
public:
  ManagedElementLoadConversion(const TypeConverter &converter,
                               MLIRContext *context,
                               const llvm::DataLayout &dataLayout,
                               const LocalStorageLowering *locals)
      : OpConversionPattern(converter, context), dataLayout(dataLayout),
        locals(locals) {}

  LogicalResult
  matchAndRewrite(sim::SimManagedElementLoadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = op.getLoc();
    Type type = op.getType();
    auto storage = getFieldStorage(op.getReference().getType(), dataLayout);
    std::optional<unsigned> width = nativeStateWidth(type);
    if (failed(storage) || !width || adaptor.getReference().size() != 2)
      return failure();
    Value object =
        managedObjectPointer(rewriter, location, adaptor.getReference()[0]);
    Value field = checkedFieldAddress(rewriter, location, object,
                                      adaptor.getReference()[1]);
    auto element = lowerElementPath(
        rewriter, location, op.getReference().getType().getElementType(),
        op.getPath(), adaptor.getIndices());
    if (failed(element))
      return failure();
    unsigned planes = analysis::getSimulationPhysicalStorageCount(*storage);
    SmallVector<Value> fields;
    for (unsigned plane = 0; plane != planes; ++plane)
      fields.push_back(createAddressAt(rewriter, location, field, Value(),
                                       plane * storage->size));
    if (locals && locals->isMemoryValue(op.getResult())) {
      fields.resize(containsLogic(type) ? 2 : 1);
      rewriter.replaceOpWithMultiple(
          op, {ValueRange(loadWide(op, fields, storage->size, *element, *width,
                                   rewriter))});
      return success();
    }
    SmallVector<Value> results;
    for (Value plane : fields)
      results.push_back(loadWindow(
          rewriter, location,
          getWindow(rewriter, location, plane, storage->size, *element, *width),
          *width));
    if (planes == 2 && !containsLogic(type)) {
      // A two-state member of a four-state aggregate reads x and z as 0 (IEEE
      // 1800-2023 6.11.2).
      Value ones = arith::ConstantOp::create(
          rewriter, location, results[1].getType(),
          rewriter.getIntegerAttr(results[1].getType(),
                                  APInt::getAllOnes(*width)));
      results = {arith::AndIOp::create(
          rewriter, location, results[0],
          arith::XOrIOp::create(rewriter, location, results[1], ones))};
    }
    if (element->valid) {
      analysis::DefaultStoragePlanes defaults =
          analysis::getDefaultStoragePlanes(type);
      for (auto [plane, value] : llvm::enumerate(results)) {
        const APInt &bits = plane == 0 ? defaults.value : defaults.unknown;
        value = arith::SelectOp::create(
            rewriter, location, element->valid, value,
            arith::ConstantOp::create(
                rewriter, location, value.getType(),
                rewriter.getIntegerAttr(value.getType(),
                                        bits.zextOrTrunc(*width))));
      }
    }
    results.front() =
        fromStoragePlane(rewriter, location, type, results.front());
    rewriter.replaceOpWithMultiple(op, {ValueRange(results)});
    return success();
  }

private:
  SmallVector<Value> loadWide(sim::SimManagedElementLoadOp op,
                              ArrayRef<Value> fields, uint64_t planeBytes,
                              const ElementAddress &element, unsigned width,
                              ConversionPatternRewriter &rewriter) const {
    Location location = op.getLoc();
    SmallVector<Value> sources, buffers;
    for (Value plane : fields)
      sources.push_back(
          getWindow(rewriter, location, plane, planeBytes, element, width)
              .address);
    if (locals->canBorrowMemory(op.getResult()))
      return sources;
    Operation *lastUser = getLastMemoryUser(op.getResult());
    for (size_t plane = 0; plane != sources.size(); ++plane)
      buffers.push_back(
          allocatePlaneBuffer(rewriter, location, width / 8, lastUser));
    auto copy = [&] {
      for (auto [buffer, source] : llvm::zip_equal(buffers, sources))
        LLVM::MemcpyOp::create(
            rewriter, location, buffer, source,
            llvmConstant(rewriter, location, rewriter.getI64Type(), width / 8),
            false);
    };
    if (!element.valid) {
      copy();
      return buffers;
    }
    // The first element stands in for an invalid index, and its copy is
    // replaced.
    copy();
    Value invalid = arith::XOrIOp::create(
        rewriter, location, element.valid,
        llvmConstant(rewriter, location, rewriter.getI1Type(), 1));
    Block *resume = nullptr;
    beginConditional(rewriter, op, invalid, resume);
    storeDefaultPlanes(rewriter, location, op.getType(), buffers.front(),
                       buffers.size() == 2 ? buffers[1] : Value());
    cf::BranchOp::create(rewriter, location, resume);
    rewriter.setInsertionPointToStart(resume);
    return buffers;
  }

  const llvm::DataLayout &dataLayout;
  const LocalStorageLowering *locals;
};

class ManagedElementStoreConversion final
    : public OpConversionPattern<sim::SimManagedElementStoreOp> {
public:
  ManagedElementStoreConversion(const TypeConverter &converter,
                                MLIRContext *context,
                                const llvm::DataLayout &dataLayout)
      : OpConversionPattern(converter, context), dataLayout(dataLayout) {}

  LogicalResult
  matchAndRewrite(sim::SimManagedElementStoreOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = op.getLoc();
    Type type = op.getValue().getType();
    auto storage = getFieldStorage(op.getReference().getType(), dataLayout);
    std::optional<unsigned> width = nativeStateWidth(type);
    if (failed(storage) || !width || adaptor.getReference().size() != 2 ||
        adaptor.getValue().empty())
      return failure();
    Type i64 = rewriter.getI64Type();
    Value object =
        managedObjectPointer(rewriter, location, adaptor.getReference()[0]);
    Value field = checkedFieldAddress(rewriter, location, object,
                                      adaptor.getReference()[1]);
    auto element = lowerElementPath(
        rewriter, location, op.getReference().getType().getElementType(),
        op.getPath(), adaptor.getIndices());
    if (failed(element))
      return failure();
    bool fourState = analysis::getSimulationPhysicalStorageCount(*storage) == 2;
    // An integer, or the address of a wide part, for each plane of the field.
    // The unknown plane is null for a two-state part.
    SmallVector<Value> values;
    for (Value value : adaptor.getValue())
      values.push_back(toStoragePlane(rewriter, location, value));
    if (fourState && values.size() == 1)
      values.push_back(Value());

    Block *resume = nullptr;
    if (element->valid)
      beginConditional(rewriter, op, element->valid, resume);
    auto storeDirect = [&] {
      for (unsigned index = 0; index != values.size(); ++index) {
        Value value = values[index];
        Value plane = createAddressAt(rewriter, location, field, Value(),
                                      index * storage->size);
        PlaneWindow window = getWindow(rewriter, location, plane, storage->size,
                                       *element, *width);
        if (value && isa<LLVM::LLVMPointerType>(value.getType())) {
          LLVM::MemcpyOp::create(
              rewriter, location, window.address, value,
              llvmConstant(rewriter, location, i64, *width / 8), false);
        } else if (!value && isWideAggregate(type)) {
          LLVM::MemsetOp::create(
              rewriter, location, window.address,
              llvmConstant(rewriter, location, rewriter.getI8Type(), 0),
              llvmConstant(rewriter, location, i64, *width / 8), false);
        } else {
          IntegerType bits = rewriter.getIntegerType(*width);
          if (!value)
            value = arith::ConstantOp::create(
                rewriter, location, bits,
                rewriter.getIntegerAttr(bits, APInt::getZero(*width)));
          storeWindow(rewriter, location, window, value);
        }
      }
    };
    // As for a store of the whole property, the runtime validates handles,
    // honors overrides and notifies watches, and a property without any is
    // stored in place.
    if (native::has<native::PrivateClassField>(op)) {
      storeDirect();
    } else if (holdsNoManagedWord(type)) {
      Value hooked = loadWriteHooks(rewriter, location, object);
      Block *head = rewriter.getInsertionBlock();
      if (!resume)
        resume = rewriter.splitBlock(head, Block::iterator(op));
      Block *direct = rewriter.createBlock(resume);
      Block *write = rewriter.createBlock(resume);
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, location, hooked, write, direct);
      rewriter.setInsertionPointToStart(direct);
      storeDirect();
      cf::BranchOp::create(rewriter, location, resume);
      rewriter.setInsertionPointToStart(write);
      storeThroughRuntime(object, adaptor.getReference()[1], *storage, *element,
                          values, *width, fourState, location, rewriter);
    } else {
      storeThroughRuntime(object, adaptor.getReference()[1], *storage, *element,
                          values, *width, fourState, location, rewriter);
    }
    if (resume) {
      cf::BranchOp::create(rewriter, location, resume);
      rewriter.setInsertionPointToStart(resume);
    }
    rewriter.eraseOp(op);
    return success();
  }

private:
  void storeThroughRuntime(Value object, Value fieldOffset,
                           const analysis::SimulationStorageProperties &storage,
                           const ElementAddress &element,
                           ArrayRef<Value> values, unsigned width,
                           bool fourState, Location location,
                           ConversionPatternRewriter &rewriter) const {
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Value context = managedContext(rewriter, location);
    Value null = LLVM::ZeroOp::create(
        rewriter, location, LLVM::LLVMPointerType::get(rewriter.getContext()));
    SmallVector<Value> inputs;
    for (Value value : values) {
      if (value && !isa<LLVM::LLVMPointerType>(value.getType())) {
        Value input = entryAlloca(rewriter, location, value.getType(), 1, 8);
        LLVM::StoreOp::create(rewriter, location, value, input, 8);
        value = input;
      }
      inputs.push_back(value ? value : null);
    }
    if (inputs.size() == 1)
      inputs.push_back(null);
    Value bits = llvmConstant(rewriter, location, i64, element.constantBits);
    if (element.dynamicBits)
      bits =
          arith::AddIOp::create(rewriter, location, element.dynamicBits, bits);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ObjectWriteSlice),
            ValueRange{object, fieldOffset,
                       llvmConstant(rewriter, location, i64, storage.size),
                       bits, llvmConstant(rewriter, location, i64, width),
                       inputs[0], inputs[1],
                       llvmConstant(rewriter, location, i32, fourState)})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
  }

  const llvm::DataLayout &dataLayout;
};

} // namespace

void fuseManagedElementAccesses(ModuleOp module) {
  module.walk([&](sim::SimFuncOp function) {
    SmallVector<sim::SimManagedStoreOp> stores;
    bool suspends = false;
    function.walk([&](Operation *operation) {
      suspends |= sim::isSuspensionOp(operation);
      if (auto store = dyn_cast<sim::SimManagedStoreOp>(operation);
          store && isWideAggregate(store.getValue().getType()))
        stores.push_back(store);
    });
    llvm::for_each(stores, fuseStore);
    SmallVector<sim::SimManagedLoadOp> loads;
    function.walk([&](sim::SimManagedLoadOp load) {
      if (isWideAggregate(load.getType()))
        loads.push_back(load);
    });
    for (sim::SimManagedLoadOp load : loads) {
      fuseSelections(load, load.getResult(), {}, suspends);
      if (load->use_empty())
        load->erase();
    }
  });
}

void populateManagedElementAccessPatterns(RewritePatternSet &patterns,
                                          TypeConverter &converter,
                                          const llvm::DataLayout &dataLayout,
                                          const LocalStorageLowering *locals) {
  patterns.add<ManagedElementLoadConversion>(converter, patterns.getContext(),
                                             dataLayout, locals);
  patterns.add<ManagedElementStoreConversion>(converter, patterns.getContext(),
                                              dataLayout);
}

} // namespace talos::detail
