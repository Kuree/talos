//===- SimulationStorageAnalysis.cpp - Canonical storage facts ----------===//

#include "talos/Analysis/SimulationStorageAnalysis.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/LLVMContext.h"

using namespace mlir;

namespace talos::analysis {
FailureOr<SimulationStorageProperties>
getSimulationStorageProperties(Type type, const llvm::DataLayout &dataLayout,
                               llvm::LLVMContext &llvmContext) {
  llvm::Type *llvmType = nullptr;
  std::optional<uint64_t> aggregateSize;
  bool fourState = false;
  if (auto logic = dyn_cast<sim::LogicType>(type)) {
    llvmType = llvm::IntegerType::get(llvmContext, logic.getWidth());
    fourState = true;
  } else if (auto integer = dyn_cast<IntegerType>(type)) {
    llvmType = llvm::IntegerType::get(llvmContext, integer.getWidth());
  } else if (type.isF64()) {
    llvmType = llvm::Type::getDoubleTy(llvmContext);
  } else if (type.isF32()) {
    llvmType = llvm::Type::getFloatTy(llvmContext);
  } else if (isa<sim::TimeType, sim::ManagedWatchType>(type)) {
    // A watch is a token of the scheduler, not a managed handle.
    llvmType = llvm::Type::getInt64Ty(llvmContext);
  } else if (sim::isManagedHandleType(type)) {
    // Runtime managed handles are fixed-width tagged words, not target
    // pointers.  Keep their storage representation stable across wasm32 and
    // native targets.
    llvmType = llvm::Type::getInt64Ty(llvmContext);
  } else if (isa<sim::ManagedRefType>(type)) {
    // A managed reference is physically {object, byte offset}. Each word has
    // the fixed-width managed-word size and alignment; process-frame layout
    // describes the object word separately as a precise managed root.
    llvmType = llvm::Type::getInt64Ty(llvmContext);
  } else if (isa<sim::ArgumentRefType>(type)) {
    // {owner root, ordinary handle or managed byte offset, managed tag}.
    llvmType = llvm::IntegerType::get(llvmContext, 192);
  } else if (sim::isSimulationHandleType(type)) {
    // Simulation handles remain frame-relative stable IDs. They must never
    // become host pointers in the canonical frame shared with bytecode.
    llvmType =
        llvm::IntegerType::get(llvmContext, sim::simulationHandleBitWidth);
  } else if (sim::isAggregateType(type)) {
    std::optional<unsigned> width = getSimulationStorageBitWidth(type);
    if (!width)
      return failure();
    // An aggregate can have more bits than an LLVM integer, whose alignment no
    // longer changes at that width.
    llvmType = llvm::IntegerType::get(
        llvmContext,
        std::min<unsigned>(*width, llvm::IntegerType::MAX_INT_BITS));
    aggregateSize = llvm::divideCeil(*width, 8);
    fourState = containsFourStateLogic(type);
  } else {
    return failure();
  }

  // Canonical class and process storage consists of explicitly aligned fields,
  // not LLVM arrays. Reserve the bytes transferred by a load or store and use
  // the target ABI alignment when placing the next field. This matters for
  // non-power-of-two integers such as flattened aggregate payloads: their LLVM
  // allocation stride may include tail padding that is not part of the value.
  llvm::TypeSize typeSize = dataLayout.getTypeStoreSize(llvmType);
  if (typeSize.isScalable())
    return failure();
  uint64_t size = aggregateSize.value_or(typeSize.getFixedValue());
  if (size == 0)
    return failure();

  llvm::Type *managedWordType = llvm::Type::getInt64Ty(llvmContext);
  llvm::TypeSize managedWordSize = dataLayout.getTypeAllocSize(managedWordType);
  if (managedWordSize.isScalable() || managedWordSize.getFixedValue() == 0)
    return failure();
  uint64_t managedRootSize = managedWordSize.getFixedValue();
  uint32_t managedRootAlignment =
      dataLayout.getABITypeAlign(managedWordType).value();
  SmallVector<sim::ManagedHandleSlot, 2> managedRootSlots;
  SmallVector<uint64_t, 2> managedRootOffsets;
  if (isa<sim::ManagedRefType>(type)) {
    managedRootSlots.push_back(
        {0, static_cast<uint32_t>(sim::ManagedHandleKind::Class), false});
  } else if (isa<sim::ArgumentRefType>(type)) {
    managedRootSlots.push_back(
        {0,
         static_cast<uint32_t>(sim::ManagedHandleKind::Class) |
             static_cast<uint32_t>(sim::ManagedHandleKind::ReferencePath),
         false});
  } else {
    SmallVector<sim::ManagedHandleSlot, 2> bitSlots;
    if (!sim::getManagedHandleSlots(type, bitSlots))
      return failure();
    for (sim::ManagedHandleSlot slot : bitSlots) {
      if ((slot.bitOffset & 7) != 0)
        return failure();
      uint64_t byteOffset = slot.bitOffset / 8;
      if (byteOffset > size || managedRootSize > size - byteOffset)
        return failure();
      slot.bitOffset = byteOffset;
      managedRootSlots.push_back(slot);
    }
  }
  for (const sim::ManagedHandleSlot &slot : managedRootSlots)
    managedRootOffsets.push_back(slot.bitOffset);

  return SimulationStorageProperties{
      size,
      static_cast<uint32_t>(dataLayout.getABITypeAlign(llvmType).value()),
      fourState,
      isa<sim::ManagedRefType>(type),
      std::move(managedRootSlots),
      std::move(managedRootOffsets),
      managedRootSize,
      managedRootAlignment};
}

size_t
getSimulationPhysicalStorageCount(const SimulationStorageProperties &storage) {
  return storage.fourState || storage.managedReference ? 2 : 1;
}

} // namespace talos::analysis
