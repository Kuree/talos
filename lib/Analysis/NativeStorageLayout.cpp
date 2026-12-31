//===- NativeStorageLayout.cpp - LLVM aggregate storage geometry ----------===//

#include "talos/Analysis/NativeStorageLayout.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/BuiltinOps.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/Support/Error.h"

using namespace mlir;

namespace talos::analysis {

bool isWideAggregate(Type type) {
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType,
           sim::UnpackedUnionType>(type))
    return false;
  std::optional<unsigned> width = getSimulationStorageBitWidth(type);
  return width && *width > sim::maximumScalarAggregateBits;
}

LogicalResult verifyNativeStorageLayouts(Operation *root,
                                         const llvm::DataLayout &dataLayout) {
  NativeStorageLayout layout(dataLayout);
  AttrTypeWalker walker;
  walker.addWalk(
      [&](Type type) {
        Attribute encoding;
        if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
          encoding = array.getLayout();
        else if (auto record = dyn_cast<sim::UnpackedStructType>(type))
          encoding = record.getLayout();
        if (encoding && encoding != layout.getEncoding(type)) {
          root->emitError()
              << "aggregate storage layout disagrees with target LLVM "
                 "data layout: "
              << type;
          return WalkResult::interrupt();
        }
        return WalkResult::advance();
      });
  WalkResult result = root->walk([&](Operation *operation) {
    if (walker.walk(operation->getAttrDictionary()).wasInterrupted())
      return WalkResult::interrupt();
    for (Type type : operation->getResultTypes())
      if (walker.walk(type).wasInterrupted())
        return WalkResult::interrupt();
    for (Region &region : operation->getRegions())
      for (Block &block : region)
        for (Type type : block.getArgumentTypes())
          if (walker.walk(type).wasInterrupted())
            return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return failure(result.wasInterrupted());
}

static llvm::APInt getStorageMask(Type type, bool unknownOnly) {
  unsigned width = *getSimulationStorageBitWidth(type);
  if (unknownOnly && !sim::containsFourStateLeaf(type))
    return llvm::APInt::getZero(width);
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type);
      array && array.getLayout()) {
    auto stride = *sim::getArrayElementStorageStride(type);
    uint64_t count = sim::getAggregateNumElements(type);
    APInt child = getStorageMask(array.getElementType(), unknownOnly);
    if (child.isAllOnes() && child.getBitWidth() == stride)
      return APInt::getAllOnes(width);
    APInt block = child.zext(width);
    APInt result(width, 0);
    uint64_t placed = 0, blockCount = 1;
    while (count) {
      if (count & 1) {
        result |= block.shl(placed * stride);
        placed += blockCount;
      }
      count >>= 1;
      if (count) {
        block |= block.shl(blockCount * stride);
        blockCount *= 2;
      }
    }
    return result;
  }
  if (auto record = dyn_cast<sim::UnpackedStructType>(type);
      record && record.getLayout()) {
    APInt result(width, 0);
    for (unsigned i = 0; i != sim::getAggregateNumElements(type); ++i) {
      auto child =
          getStorageMask(sim::getAggregateElementType(type, i), unknownOnly);
      result |= child.zext(width).shl(
          sim::getAggregateProvenanceSubelement(type, i)->first);
    }
    return result;
  }
  return llvm::APInt::getAllOnes(width);
}

llvm::APInt getDefaultUnknownMask(Type type) {
  return getStorageMask(type, true);
}

llvm::APInt getLogicalStorageMask(Type type) {
  return getStorageMask(type, false);
}

namespace {

/// Appends the logical runs of `type` placed at `base` to `runs`, merging a
/// run that starts where the previous one ends. Returns false past `limit`.
bool appendLogicalRuns(Type type, uint64_t base, size_t limit,
                       SmallVectorImpl<std::pair<uint64_t, uint64_t>> &runs) {
  auto append = [&](uint64_t low, uint64_t width) {
    if (!width)
      return true;
    if (!runs.empty() && runs.back().first + runs.back().second == low) {
      runs.back().second += width;
      return true;
    }
    runs.push_back({low, width});
    return runs.size() <= limit;
  };
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type);
      array && array.getLayout()) {
    uint64_t stride = *sim::getArrayElementStorageStride(type);
    uint64_t count = sim::getAggregateNumElements(type);
    SmallVector<std::pair<uint64_t, uint64_t>> element;
    if (!appendLogicalRuns(array.getElementType(), 0, limit, element))
      return false;
    if (element.size() == 1 && element.front().first == 0 &&
        element.front().second == stride)
      return append(base, *getSimulationStorageBitWidth(type));
    for (uint64_t index = 0; index != count; ++index)
      for (auto [low, width] : element)
        if (!append(base + index * stride + low, width))
          return false;
    return true;
  }
  if (auto record = dyn_cast<sim::UnpackedStructType>(type);
      record && record.getLayout()) {
    SmallVector<std::pair<uint64_t, uint64_t>> fields;
    for (unsigned i = 0; i != sim::getAggregateNumElements(type); ++i)
      if (!appendLogicalRuns(
              sim::getAggregateElementType(type, i),
              sim::getAggregateProvenanceSubelement(type, i)->first, limit,
              fields))
        return false;
    llvm::sort(fields);
    for (auto [low, width] : fields)
      if (!append(base + low, width))
        return false;
    return true;
  }
  return append(base, *getSimulationStorageBitWidth(type));
}

} // namespace

std::optional<SmallVector<std::pair<uint64_t, uint64_t>>>
getLogicalStorageRuns(Type type, size_t limit) {
  SmallVector<std::pair<uint64_t, uint64_t>> runs;
  if (!appendLogicalRuns(type, 0, limit, runs))
    return std::nullopt;
  return runs;
}

bool hasExplicitDefault(Type type) {
  if (isa<sim::EventType>(type))
    return true;
  // A container or class handle owns its elements elsewhere; only fixed
  // storage carries its members' defaults inline.
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return hasExplicitDefault(array.getElementType());
  if (auto record = dyn_cast<sim::UnpackedStructType>(type))
    return llvm::any_of(record.getFields(), [](Attribute attribute) {
      auto field = cast<sim::FieldAttr>(attribute);
      return field.getInitializer() || hasExplicitDefault(field.getType());
    });
  // IEEE 1800-2023 7.3: an unpacked union starts as its first member. An
  // uninitialized tagged union is undefined (11.9).
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (choice.getIsTagged() || sim::getAggregateNumElements(type) == 0)
      return false;
    Type first = sim::getAggregateElementType(type, 0);
    // The 2-state bits of the first member start as 0 also where another
    // member is 4-state.
    return hasExplicitDefault(first) ||
           (sim::containsFourStateLeaf(type) &&
            getDefaultUnknownMask(first) != getLogicalStorageMask(first));
  }
  return false;
}

bool hasDeclaredMemberDefault(Type type, unsigned index) {
  auto record = dyn_cast<sim::UnpackedStructType>(type);
  return record &&
         cast<sim::FieldAttr>(record.getFields()[index]).getInitializer() !=
             nullptr;
}

/// Writes the storage bits of `constant` at bit `offset` of the planes.
static void placeConstant(sim::FrozenConstantAttr constant, unsigned offset,
                          APInt &value, APInt &unknown) {
  Type type = constant.getType();
  unsigned width = *getSimulationStorageBitWidth(type);
  // The only event constant is null, whose handle has every bit set.
  if (isa<sim::EventType>(type)) {
    value.insertBits(APInt::getAllOnes(width), offset);
    return;
  }
  // Class constants are null. Strings and containers need live handles,
  // which are created separately from this constant image.
  if (isa<sim::StringType, sim::ClassHandleType, sim::QueueType,
          sim::DynamicArrayType, sim::AssocArrayType>(type))
    return;
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    for (auto [index, element] :
         llvm::enumerate(cast<ArrayAttr>(constant.getValue())))
      placeConstant(cast<sim::FrozenConstantAttr>(element),
                    offset + sim::getAggregateProvenanceSubelement(
                                 type, static_cast<unsigned>(index))
                                 ->first,
                    value, unknown);
    return;
  }
  if (auto real = dyn_cast<FloatAttr>(constant.getValue())) {
    value.insertBits(real.getValue().bitcastToAPInt().zextOrTrunc(width),
                     offset);
    return;
  }
  auto planes = cast<ArrayAttr>(constant.getValue());
  value.insertBits(cast<IntegerAttr>(planes[0]).getValue().zextOrTrunc(width),
                   offset);
  unknown.insertBits(cast<IntegerAttr>(planes[1]).getValue().zextOrTrunc(width),
                     offset);
}

DefaultStoragePlanes getDefaultStoragePlanes(Type type) {
  unsigned width = *getSimulationStorageBitWidth(type);
  if (!hasExplicitDefault(type))
    return {APInt::getZero(width), getDefaultUnknownMask(type)};
  if (isa<sim::EventType>(type))
    return {APInt::getAllOnes(width), APInt::getZero(width)};
  DefaultStoragePlanes planes{APInt::getZero(width), APInt::getZero(width)};
  auto place = [&](const DefaultStoragePlanes &child, unsigned offset) {
    planes.value.insertBits(child.value, offset);
    planes.unknown.insertBits(child.unknown, offset);
  };
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    DefaultStoragePlanes child =
        getDefaultStoragePlanes(array.getElementType());
    for (unsigned index = 0, count = sim::getAggregateNumElements(type);
         index != count; ++index)
      place(child, sim::getAggregateProvenanceSubelement(type, index)->first);
    return planes;
  }
  if (isa<sim::UnpackedUnionType>(type)) {
    // The bits past the first member keep the default of the union's storage.
    planes.unknown = getDefaultUnknownMask(type);
    place(getDefaultStoragePlanes(sim::getAggregateElementType(type, 0)),
          sim::getAggregateProvenanceSubelement(type, 0)->first);
    return planes;
  }
  auto record = cast<sim::UnpackedStructType>(type);
  for (auto [index, fieldAttr] : llvm::enumerate(record.getFields())) {
    auto field = cast<sim::FieldAttr>(fieldAttr);
    unsigned offset = sim::getAggregateProvenanceSubelement(
                          type, static_cast<unsigned>(index))
                          ->first;
    if (auto initializer =
            dyn_cast_or_null<sim::FrozenConstantAttr>(field.getInitializer()))
      placeConstant(initializer, offset, planes.value, planes.unknown);
    else
      place(getDefaultStoragePlanes(field.getType()), offset);
  }
  return planes;
}

void appendEventOffsets(Type type, uint64_t offset,
                        SmallVectorImpl<int64_t> &offsets) {
  if (isa<sim::EventType>(type)) {
    offsets.push_back(static_cast<int64_t>(offset));
    return;
  }
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (!choice.getIsTagged() && sim::getAggregateNumElements(type) != 0)
      appendEventOffsets(
          sim::getAggregateElementType(type, 0),
          offset + sim::getAggregateProvenanceSubelement(type, 0)->first,
          offsets);
    return;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return;
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index)
    if (!hasDeclaredMemberDefault(type, index))
      appendEventOffsets(
          sim::getAggregateElementType(type, index),
          offset + sim::getAggregateProvenanceSubelement(type, index)->first,
          offsets);
}

bool holdsString(sim::FrozenConstantAttr constant) {
  if (isa<sim::StringType>(constant.getType()))
    return !cast<StringAttr>(constant.getValue()).getValue().empty();
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(constant.getType()))
    return false;
  return llvm::any_of(
      cast<ArrayAttr>(constant.getValue()), [](Attribute element) {
        return holdsString(cast<sim::FrozenConstantAttr>(element));
      });
}

bool holdsStringDefault(Type type) {
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsStringDefault(array.getElementType());
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type))
    return !choice.getIsTagged() && sim::getAggregateNumElements(type) != 0 &&
           holdsStringDefault(sim::getAggregateElementType(type, 0));
  auto record = dyn_cast<sim::UnpackedStructType>(type);
  if (!record)
    return false;
  return llvm::any_of(record.getFields(), [](Attribute attribute) {
    auto field = cast<sim::FieldAttr>(attribute);
    if (auto initializer =
            dyn_cast_or_null<sim::FrozenConstantAttr>(field.getInitializer()))
      return holdsString(initializer);
    return holdsStringDefault(field.getType());
  });
}

/// Appends the nonempty strings of `constant`, from bit `offset`.
static void appendConstantStrings(sim::FrozenConstantAttr constant,
                                  uint64_t offset,
                                  SmallVectorImpl<StringDefault> &defaults) {
  Type type = constant.getType();
  if (isa<sim::StringType>(type)) {
    StringRef value = cast<StringAttr>(constant.getValue()).getValue();
    if (!value.empty())
      defaults.push_back({offset, value});
    return;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return;
  for (auto [index, element] :
       llvm::enumerate(cast<ArrayAttr>(constant.getValue())))
    appendConstantStrings(cast<sim::FrozenConstantAttr>(element),
                          offset + sim::getAggregateProvenanceSubelement(
                                       type, static_cast<unsigned>(index))
                                       ->first,
                          defaults);
}

void appendStringDefaults(Type type, uint64_t offset,
                          SmallVectorImpl<StringDefault> &defaults) {
  if (auto choice = dyn_cast<sim::UnpackedUnionType>(type)) {
    if (!choice.getIsTagged() && sim::getAggregateNumElements(type) != 0)
      appendStringDefaults(
          sim::getAggregateElementType(type, 0),
          offset + sim::getAggregateProvenanceSubelement(type, 0)->first,
          defaults);
    return;
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type) ||
      !holdsStringDefault(type))
    return;
  auto record = dyn_cast<sim::UnpackedStructType>(type);
  for (unsigned index = 0, count = sim::getAggregateNumElements(type);
       index != count; ++index) {
    uint64_t element =
        offset + sim::getAggregateProvenanceSubelement(type, index)->first;
    if (record)
      if (auto initializer = dyn_cast_or_null<sim::FrozenConstantAttr>(
              cast<sim::FieldAttr>(record.getFields()[index])
                  .getInitializer())) {
        appendConstantStrings(initializer, element, defaults);
        continue;
      }
    appendStringDefaults(sim::getAggregateElementType(type, index), element,
                         defaults);
  }
}

SmallVector<uint64_t> encodeStringDefaults(ArrayRef<StringDefault> defaults) {
  SmallVector<uint64_t> table{0};
  llvm::StringMap<uint64_t> indices;
  for (const StringDefault &entry : defaults) {
    auto [found, inserted] = indices.try_emplace(entry.value, indices.size());
    if (!inserted)
      continue;
    table.push_back(entry.value.size());
    for (size_t begin = 0; begin < entry.value.size(); begin += 8) {
      uint64_t word = 0;
      for (size_t byte = 0; byte != 8 && begin + byte < entry.value.size();
           ++byte)
        word |= uint64_t{static_cast<uint8_t>(entry.value[begin + byte])}
                << (byte * 8);
      table.push_back(word);
    }
  }
  table.front() = indices.size();
  table.push_back(defaults.size());
  for (const StringDefault &entry : defaults) {
    table.push_back(entry.offset);
    table.push_back(indices.lookup(entry.value));
  }
  return table;
}

llvm::Type *NativeStorageLayout::getType(Type type) {
  if (auto found = types.find(type); found != types.end())
    return found->second;
  llvm::Type *storage = nullptr;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
    auto *child = getType(array.getElementType());
    if (!child)
      return nullptr;
    storage = llvm::ArrayType::get(child, sim::getAggregateNumElements(type));
  } else if (isa<sim::UnpackedStructType>(type)) {
    SmallVector<llvm::Type *> fields;
    for (unsigned i = 0; i != sim::getAggregateNumElements(type); ++i) {
      auto *child = getType(sim::getAggregateElementType(type, i));
      if (!child)
        return nullptr;
      fields.push_back(child);
    }
    storage = llvm::StructType::get(context, fields);
  } else if (type.isF32()) {
    storage = llvm::Type::getFloatTy(context);
  } else if (type.isF64()) {
    storage = llvm::Type::getDoubleTy(context);
  } else if (auto width = getSimulationStorageBitWidth(type); width && *width) {
    storage = llvm::IntegerType::get(context, *width);
  }
  types.try_emplace(type, storage);
  return storage;
}

sim::StorageLayoutAttr NativeStorageLayout::getEncoding(Type type) {
  llvm::Type *storage = getType(type);
  if (!storage)
    return {};
  uint64_t stride = 0;
  SmallVector<int64_t> offsets;
  if (auto *array = llvm::dyn_cast<llvm::ArrayType>(storage))
    stride = dataLayout.getTypeAllocSize(array->getElementType());
  else if (auto *record = llvm::dyn_cast<llvm::StructType>(storage)) {
    const llvm::StructLayout *layout = dataLayout.getStructLayout(record);
    for (unsigned i = 0; i != record->getNumElements(); ++i)
      offsets.push_back(layout->getElementOffset(i));
  } else
    return {};
  return sim::StorageLayoutAttr::get(
      type.getContext(), dataLayout.getTypeAllocSize(storage).getFixedValue(),
      dataLayout.getABITypeAlign(storage).value(), stride,
      DenseI64ArrayAttr::get(type.getContext(), offsets));
}

FailureOr<Type> encodeNativeStorageLayout(Type type, Operation *scope) {
  auto module = dyn_cast<ModuleOp>(scope);
  if (!module)
    module = scope->getParentOfType<ModuleOp>();
  auto target = module ? module->getAttrOfType<StringAttr>("llvm.data_layout")
                       : StringAttr{};
  return encodeNativeStorageLayout(type, scope, target);
}

FailureOr<Type> encodeNativeStorageLayout(Type type, Operation *scope,
                                          StringAttr target) {
  if (!target)
    return type;
  // Avoid constructing LLVM caches for the overwhelmingly common scalar case.
  bool hasAggregate = false;
  type.walk([&](Type child) {
    hasAggregate |= isa<sim::UnpackedArrayType, sim::UnpackedStructType>(child);
  });
  if (!hasAggregate)
    return type;
  auto parsed = llvm::DataLayout::parse(target.getValue());
  if (!parsed) {
    scope->emitError() << "invalid LLVM data layout: "
                       << llvm::toString(parsed.takeError());
    return failure();
  }
  NativeStorageLayout layout(*parsed);
  AttrTypeReplacer replacer;
  replacer.addReplacement(
      [&](sim::UnpackedArrayType array) -> std::pair<Type, WalkResult> {
        Type child = replacer.replace(array.getElementType());
        if (!child)
          return {{}, WalkResult::skip()};
        auto result = sim::UnpackedArrayType::get(
            type.getContext(), child, array.getLeft(), array.getRight());
        auto encoding = layout.getEncoding(result);
        if (!encoding)
          return {result, WalkResult::skip()};
        return {sim::UnpackedArrayType::get(type.getContext(), child,
                                            array.getLeft(), array.getRight(),
                                            encoding),
                WalkResult::skip()};
      });
  replacer.addReplacement(
      [&](sim::UnpackedStructType record) -> std::pair<Type, WalkResult> {
        auto fields =
            dyn_cast_or_null<ArrayAttr>(replacer.replace(record.getFields()));
        if (!fields)
          return {{}, WalkResult::skip()};
        auto result = sim::UnpackedStructType::get(type.getContext(), fields);
        auto encoding = layout.getEncoding(result);
        if (!encoding)
          return {result, WalkResult::skip()};
        return {
            sim::UnpackedStructType::get(type.getContext(), fields, encoding),
            WalkResult::skip()};
      });
  Type encoded = replacer.replace(type);
  if (!encoded) {
    scope->emitError("cannot derive native aggregate storage layout");
    return failure();
  }
  return encoded;
}

} // namespace talos::analysis
