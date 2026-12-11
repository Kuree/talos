//===- ManagedClassLayoutAnalysis.cpp - Shared managed class layout -------===//

#include "talos/Analysis/ManagedClassLayoutAnalysis.h"
#include "talos/Analysis/DescriptorOrdering.h"

#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/LLVMContext.h"

#include <algorithm>
#include <limits>

using namespace mlir;

namespace talos::analysis {
namespace {

bool checkedAlignTo(uint64_t value, uint32_t alignment, uint64_t &result) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0 ||
      value > std::numeric_limits<uint64_t>::max() - (alignment - 1))
    return false;
  result = llvm::alignTo(value, static_cast<uint64_t>(alignment));
  return true;
}

} // namespace

FailureOr<ManagedClassLayoutAnalysis>
ManagedClassLayoutAnalysis::compute(sim::SimDesignOp design,
                                    const llvm::DataLayout &dataLayout) {
  ManagedClassLayoutAnalysis result;
  llvm::StringMap<sim::SimClassDeclOp> declarations;
  llvm::StringMap<SmallVector<sim::SimClassFieldDeclOp>> fields;
  sim::forEachDesignOp(design, [&](sim::SimClassDeclOp declaration) {
    declarations[declaration.getSymName()] = declaration;
  });
  sim::forEachDesignOp(design, [&](sim::SimClassFieldDeclOp field) {
    fields[field.getOwner()].push_back(field);
  });
  for (auto &entry : fields)
    orderByUnsignedKey(entry.second,
                       [](auto field) { return field.getOrdinal(); });

  llvm::DataLayout localDataLayout(dataLayout.getStringRepresentation());
  llvm::LLVMContext llvmContext;
  llvm::Type *pointerType = llvm::PointerType::get(llvmContext, 0);
  llvm::TypeSize pointerSize = localDataLayout.getTypeAllocSize(pointerType);
  if (pointerSize.isScalable() || pointerSize.getFixedValue() == 0 ||
      pointerSize.getFixedValue() > std::numeric_limits<uint32_t>::max()) {
    design.emitOpError("managed class layout requires a fixed pointer size");
    return failure();
  }
  uint64_t objectHeaderSize = pointerSize.getFixedValue();
  uint64_t pointerAlignment =
      localDataLayout.getABITypeAlign(pointerType).value();
  if (pointerAlignment == 0 ||
      pointerAlignment > std::numeric_limits<uint32_t>::max() ||
      (pointerAlignment & (pointerAlignment - 1)) != 0) {
    design.emitOpError("managed class layout requires pointer alignment");
    return failure();
  }
  uint32_t objectAlignment = static_cast<uint32_t>(pointerAlignment);
  llvm::Type *managedWordType = llvm::Type::getInt64Ty(llvmContext);
  llvm::TypeSize managedWordTypeSize =
      localDataLayout.getTypeAllocSize(managedWordType);
  if (managedWordTypeSize.isScalable() ||
      managedWordTypeSize.getFixedValue() == 0) {
    design.emitOpError("managed class layout requires fixed managed words");
    return failure();
  }
  uint64_t managedWordSize = managedWordTypeSize.getFixedValue();
  uint64_t managedWordABIAlignment =
      localDataLayout.getABITypeAlign(managedWordType).value();
  if (managedWordABIAlignment == 0 ||
      managedWordABIAlignment > std::numeric_limits<uint32_t>::max()) {
    design.emitOpError("managed class layout requires fixed managed words");
    return failure();
  }
  uint32_t managedWordAlignment =
      static_cast<uint32_t>(managedWordABIAlignment);

  auto computeClass = [&](sim::SimClassDeclOp declaration) -> LogicalResult {
    Class layout{declaration, objectHeaderSize, objectAlignment, std::nullopt,
                 {},          std::nullopt};
    if (auto baseName = declaration.getBase()) {
      auto base = declarations.find(*baseName);
      if (base == declarations.end())
        return declaration.emitOpError(
            "managed class layout references an unknown base");
      const Class *baseLayout = result.lookup(base->getKey());
      if (!baseLayout)
        return declaration.emitOpError(
            "managed class base layout was not materialized");
      layout.size = baseLayout->size;
      layout.alignment = baseLayout->alignment;
    }

    if (declaration.getWeakReferentAttr()) {
      uint64_t referentOffset;
      if (!checkedAlignTo(layout.size, managedWordAlignment, referentOffset) ||
          referentOffset >
              std::numeric_limits<uint64_t>::max() - managedWordSize)
        return declaration.emitOpError("weak referent layout overflows");
      layout.weakReferentOffset = referentOffset;
      layout.size = referentOffset + managedWordSize;
      layout.alignment = std::max(layout.alignment, managedWordAlignment);
    }

    for (sim::SimClassFieldDeclOp field : fields[declaration.getSymName()]) {
      if (field.getIsStatic())
        continue;
      FailureOr<SimulationStorageProperties> storage =
          getSimulationStorageProperties(field.getType(), localDataLayout,
                                         llvmContext);
      if (failed(storage))
        return field.emitOpError("class property has no fixed managed layout");
      uint64_t offset;
      if (!checkedAlignTo(layout.size, storage->alignment, offset))
        return field.emitOpError("class property offset overflows");
      size_t planes = getSimulationPhysicalStorageCount(*storage);
      if (storage->size >
          (std::numeric_limits<uint64_t>::max() - offset) / planes)
        return field.emitOpError("class property layout overflows");
      layout.size = offset + storage->size * planes;
      layout.alignment = std::max(layout.alignment, storage->alignment);
      layout.fields.push_back({field, offset, std::move(*storage)});
      if (declaration.getBuiltinBaseAttr() &&
          declaration.getBuiltinBaseAttr().getValue() == field.getSymName())
        layout.builtinBaseOffset = offset;
    }

    if (declaration.getBuiltinBaseAttr() && !layout.builtinBaseOffset)
      return declaration.emitOpError(
          "builtin base field has no managed layout");
    uint64_t alignedSize;
    if (!checkedAlignTo(layout.size, layout.alignment, alignedSize))
      return declaration.emitOpError("class instance size overflows");
    layout.size = alignedSize;
    result.indices[declaration.getSymName()] = result.classes.size();
    result.idIndices[declaration.getId()] = result.classes.size();
    result.classes.push_back(std::move(layout));
    return success();
  };

  SmallVector<sim::SimClassDeclOp> ordered;
  ordered.reserve(declarations.size());
  for (const auto &entry : declarations)
    ordered.push_back(entry.second);
  orderByUnsignedKey(ordered,
                     [](auto declaration) { return declaration.getId(); });
  llvm::StringMap<uint8_t> state;
  struct Frame {
    sim::SimClassDeclOp declaration;
    bool exit;
  };
  SmallVector<Frame, 32> stack;
  for (sim::SimClassDeclOp root : ordered) {
    if (state.lookup(root.getSymName()) == 2)
      continue;
    stack.push_back({root, false});
    while (!stack.empty()) {
      Frame frame = stack.pop_back_val();
      sim::SimClassDeclOp declaration = frame.declaration;
      uint8_t &current = state[declaration.getSymName()];
      if (frame.exit) {
        if (auto baseName = declaration.getBase()) {
          auto base = declarations.find(*baseName);
          if (base == declarations.end())
            return declaration.emitOpError(
                       "managed class layout references an unknown base"),
                   failure();
          if (state.lookup(base->getKey()) != 2)
            return declaration.emitOpError(
                       "managed class layout contains a cycle"),
                   failure();
        }
        if (failed(computeClass(declaration)))
          return failure();
        current = 2;
        continue;
      }
      if (current == 2)
        continue;
      if (current == 1)
        return declaration.emitOpError("managed class layout contains a cycle"),
               failure();
      current = 1;
      stack.push_back({declaration, true});
      if (auto baseName = declaration.getBase()) {
        auto base = declarations.find(*baseName);
        if (base == declarations.end())
          return declaration.emitOpError(
                     "managed class layout references an unknown base"),
                 failure();
        uint8_t baseState = state.lookup(base->getKey());
        if (baseState == 1)
          return declaration.emitOpError(
                     "managed class layout contains a cycle"),
                 failure();
        if (baseState == 0)
          stack.push_back({base->second, false});
      }
    }
  }
  return result;
}

const ManagedClassLayoutAnalysis::Class *
ManagedClassLayoutAnalysis::lookup(StringRef name) const {
  auto found = indices.find(name);
  return found == indices.end() ? nullptr : &classes[found->second];
}

const ManagedClassLayoutAnalysis::Class *
ManagedClassLayoutAnalysis::lookup(uint64_t id) const {
  auto found = idIndices.find(id);
  return found == idIndices.end() ? nullptr : &classes[found->second];
}

FailureOr<SmallVector<const ManagedClassLayoutAnalysis::Field *>>
ManagedClassLayoutAnalysis::getBitstreamFields(const Class &layout) const {
  SmallVector<const Class *, 8> hierarchy;
  const Class *current = &layout;
  while (current) {
    if (hierarchy.size() >= classes.size())
      return failure();
    hierarchy.push_back(current);
    sim::SimClassDeclOp declaration = current->declaration;
    std::optional<StringRef> base = declaration.getBase();
    current = base ? lookup(*base) : nullptr;
    if (base && !current)
      return failure();
  }

  SmallVector<const Field *> result;
  for (const Class *owner : llvm::reverse(hierarchy))
    for (const Field &field : owner->fields)
      if (sim::has<sim::metadata::ClassBitstreamMember>(field.declaration))
        result.push_back(&field);
  return result;
}

LogicalResult materializeManagedClassFieldOffsets(
    const ManagedClassLayoutAnalysis &analysis) {
  for (const ManagedClassLayoutAnalysis::Class &layout : analysis.classes) {
    for (const ManagedClassLayoutAnalysis::Field &field : layout.fields) {
      sim::SimClassFieldDeclOp declaration = field.declaration;
      if (auto existing = declaration->getAttrOfType<IntegerAttr>("offset");
          existing && existing.getValue().getZExtValue() != field.offset)
        return declaration.emitOpError(
            "field offset disagrees with the shared managed class layout");
      declaration->setAttr(
          "offset",
          IntegerAttr::get(IntegerType::get(declaration.getContext(), 64),
                           field.offset));
    }
  }
  return success();
}

} // namespace talos::analysis
