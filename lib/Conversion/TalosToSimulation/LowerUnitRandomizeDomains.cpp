//===- LowerUnitRandomizeDomains.cpp - randomize() domains and order ------===//
//
// The random streams and property domains of one randomize() call, and the
// order its properties are solved in: randc plans, alias equalities,
// solve-before edges and priorities.
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/bit.h"

#include <functional>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {
Value RandomizeLowering::next32(Value &streamState) {
  Value old = streamState;
  streamState = arith::AddIOp::create(
      builder, location,
      arith::MulIOp::create(builder, location, old,
                            constant64(UINT64_C(6364136223846793005))),
      increment);
  Value xored = arith::XOrIOp::create(
      builder, location,
      arith::ShRUIOp::create(builder, location, old, constant64(18)), old);
  Value shifted =
      arith::ShRUIOp::create(builder, location, xored, constant64(27));
  Type i32 = builder.getI32Type();
  Value bits = arith::TruncIOp::create(builder, location, i32, shifted);
  Value rotation = arith::TruncIOp::create(
      builder, location, i32,
      arith::ShRUIOp::create(builder, location, old, constant64(59)));
  Value zero32 = arith::ConstantOp::create(builder, location, i32,
                                           builder.getI32IntegerAttr(0));
  Value thirtyOne = arith::ConstantOp::create(builder, location, i32,
                                              builder.getI32IntegerAttr(31));
  Value leftAmount = arith::AndIOp::create(
      builder, location,
      arith::SubIOp::create(builder, location, zero32, rotation), thirtyOne);
  Value right = arith::ShRUIOp::create(builder, location, bits, rotation);
  Value left = arith::ShLIOp::create(builder, location, bits, leftAmount);
  return arith::OrIOp::create(builder, location, right, left);
}

Value RandomizeLowering::next64(Value &streamState) {
  Value high = next32(streamState);
  Value low = next32(streamState);
  Value highBits = arith::ExtUIOp::create(builder, location, i64, high);
  highBits = arith::ShLIOp::create(builder, location, highBits, constant64(32));
  Value lowBits = arith::ExtUIOp::create(builder, location, i64, low);
  return arith::OrIOp::create(builder, location, highBits, lowBits);
}

Value RandomizeLowering::nextAssignment(Value &streamState) {
  if (totalWidth <= 64)
    return next64(streamState);
  Value result = constantAssignment64(0);
  uint64_t propertyOffset = 0;
  for (const Property &property : planned) {
    for (uint64_t fieldOffset = 0; fieldOffset < property.width;) {
      unsigned chunkWidth = static_cast<unsigned>(
          std::min<uint64_t>(64, property.width - fieldOffset));
      Value chunk = next64(streamState);
      if (chunkWidth != 64)
        chunk = arith::AndIOp::create(
            builder, location, chunk,
            constant64(APInt::getLowBitsSet(64, chunkWidth).getZExtValue()));
      chunk = arith::ExtUIOp::create(builder, location, assignmentType, chunk);
      uint64_t offset = propertyOffset + fieldOffset;
      if (offset != 0)
        chunk = arith::ShLIOp::create(builder, location, chunk,
                                      constantAssignment64(offset));
      result = arith::OrIOp::create(builder, location, result, chunk);
      fieldOffset += chunkWidth;
    }
    propertyOffset += property.width;
  }
  return arith::AndIOp::create(builder, location, result, domainMaskConstant);
}

unsigned RandomizeLowering::countBits(uint64_t bits) {
  unsigned count = 0;
  for (; bits != 0; bits &= bits - 1)
    ++count;
  return count;
}

uint64_t RandomizeLowering::propertyDomainMask(const Property &property) {
  assert(property.width <= 64);
  uint64_t result = 0;
  for (const PropertyDomain &domain : property.domains) {
    uint64_t mask =
        domain.width == 64 ? UINT64_MAX : (uint64_t{1} << domain.width) - 1;
    result |= mask << domain.offset;
  }
  return result;
}

uint64_t
RandomizeLowering::propertyDomainCardinality(const Property &property) {
  unsigned ordinaryBits = property.width;
  for (const PropertyDomain &domain : property.domains)
    ordinaryBits -= domain.width;
  if (ordinaryBits >= 64)
    return uint64_t{0};
  uint64_t cardinality = uint64_t{1} << ordinaryBits;
  for (const PropertyDomain &domain : property.domains) {
    if (domain.cardinality == 0 ||
        cardinality > UINT64_MAX / domain.cardinality)
      return uint64_t{0};
    cardinality *= domain.cardinality;
  }
  return cardinality;
}

uint64_t RandomizeLowering::expandConstantBits(uint64_t index,
                                               uint64_t outputMask) {
  uint64_t result = 0;
  unsigned inputBit = 0;
  for (unsigned outputBit = 0; outputBit != 64; ++outputBit) {
    uint64_t output = uint64_t{1} << outputBit;
    if ((outputMask & output) == 0)
      continue;
    if ((index & (uint64_t{1} << inputBit)) != 0)
      result |= output;
    ++inputBit;
  }
  return result;
}

uint64_t RandomizeLowering::materializeConstantPropertyDomainIndex(
    const Property &property, uint64_t index) {
  uint64_t valueMask =
      property.width == 64 ? UINT64_MAX : (uint64_t{1} << property.width) - 1;
  uint64_t ordinaryMask = valueMask & ~propertyDomainMask(property);
  unsigned ordinaryBits = countBits(ordinaryMask);
  uint64_t field = expandConstantBits(index, ordinaryMask);
  uint64_t remaining = ordinaryBits == 0 ? index : index >> ordinaryBits;
  for (const PropertyDomain &domain : property.domains) {
    uint64_t groupIndex = remaining % domain.cardinality;
    remaining /= domain.cardinality;
    uint64_t base = 0;
    for (const DomainPattern &pattern : domain.patterns) {
      if (groupIndex - base < pattern.cardinality) {
        uint64_t selected = pattern.value.getZExtValue() |
                            expandConstantBits(groupIndex - base,
                                               pattern.freeMask.getZExtValue());
        field |= selected << domain.offset;
        break;
      }
      base += pattern.cardinality;
    }
  }
  return field;
}

Value RandomizeLowering::expandStaticBits(Value index, uint64_t outputMask) {
  Value result = constant64(0);
  unsigned inputBit = 0;
  for (unsigned outputBit = 0; outputBit != 64; ++outputBit) {
    if ((outputMask & (uint64_t{1} << outputBit)) == 0)
      continue;
    Value shifted =
        arith::ShRUIOp::create(builder, location, index, constant64(inputBit));
    Value bit =
        arith::AndIOp::create(builder, location, shifted, constant64(1));
    if (outputBit != 0)
      bit =
          arith::ShLIOp::create(builder, location, bit, constant64(outputBit));
    result = arith::OrIOp::create(builder, location, result, bit);
    ++inputBit;
  }
  return result;
}

Value RandomizeLowering::materializePropertyDomainIndex(
    const Property &property, Value index) {
  if (property.width > 64) {
    Type fieldType = builder.getIntegerType(property.width);
    auto resize = [&](Value bits, Type type) -> Value {
      if (bits.getType() == type)
        return bits;
      return arith::ExtUIOp::create(builder, location, type, bits);
    };
    auto expand = [&](Value ordinal, const APInt &outputMask,
                      Type type) -> Value {
      Value result = arith::ConstantOp::create(builder, location, type,
                                               builder.getIntegerAttr(type, 0));
      unsigned inputBit = 0;
      for (unsigned outputBit = 0; outputBit != outputMask.getBitWidth();
           ++outputBit) {
        if (!outputMask[outputBit])
          continue;
        Value shifted = arith::ShRUIOp::create(builder, location, ordinal,
                                               constant64(inputBit++));
        Value bit =
            arith::AndIOp::create(builder, location, shifted, constant64(1));
        bit = resize(bit, type);
        if (outputBit)
          bit = arith::ShLIOp::create(builder, location, bit,
                                      resize(constant64(outputBit), type));
        result = arith::OrIOp::create(builder, location, result, bit);
      }
      return result;
    };
    // Clear disjoint group ranges in one mask. Group literals retain their
    // natural width and are extended in SSA, avoiding a parent-width APInt
    // for every leaf of a wide aggregate.
    APInt ordinaryMask = APInt::getAllOnes(property.width);
    for (const PropertyDomain &domain : property.domains)
      ordinaryMask.clearBits(domain.offset, domain.offset + domain.width);
    Value field = expand(index, ordinaryMask, fieldType);
    unsigned ordinaryBits = ordinaryMask.popcount();
    Value remaining = index;
    if (ordinaryBits)
      remaining = arith::ShRUIOp::create(builder, location, remaining,
                                         constant64(ordinaryBits));
    for (const PropertyDomain &domain : property.domains) {
      Value groupIndex = arith::RemUIOp::create(builder, location, remaining,
                                                constant64(domain.cardinality));
      remaining = arith::DivUIOp::create(builder, location, remaining,
                                         constant64(domain.cardinality));
      Type groupType = builder.getIntegerType(std::max(64u, domain.width));
      Value selected;
      uint64_t base = 0;
      for (const DomainPattern &pattern : domain.patterns) {
        Value ordinal = arith::SubIOp::create(builder, location, groupIndex,
                                              constant64(base));
        Value fixedBits = arith::ConstantOp::create(
            builder, location, groupType,
            builder.getIntegerAttr(
                groupType,
                pattern.value.zextOrTrunc(std::max(64u, domain.width))));
        Value freeBits = expand(ordinal, pattern.freeMask, groupType);
        Value candidate =
            arith::OrIOp::create(builder, location, fixedBits, freeBits);
        if (!selected)
          selected = candidate;
        else {
          Value use = arith::CmpIOp::create(builder, location,
                                            arith::CmpIPredicate::uge,
                                            groupIndex, constant64(base));
          selected = arith::SelectOp::create(builder, location, use, candidate,
                                             selected);
        }
        base += pattern.cardinality;
      }
      selected = resize(selected, fieldType);
      if (domain.offset)
        selected =
            arith::ShLIOp::create(builder, location, selected,
                                  resize(constant64(domain.offset), fieldType));
      field = arith::OrIOp::create(builder, location, field, selected);
    }
    return field;
  }
  uint64_t valueMask =
      property.width == 64 ? UINT64_MAX : (uint64_t{1} << property.width) - 1;
  uint64_t ordinaryMask = valueMask & ~propertyDomainMask(property);
  unsigned ordinaryBits = countBits(ordinaryMask);
  Value field = expandStaticBits(index, ordinaryMask);
  Value remaining = index;
  if (ordinaryBits != 0)
    remaining = arith::ShRUIOp::create(builder, location, remaining,
                                       constant64(ordinaryBits));
  for (const PropertyDomain &domain : property.domains) {
    Value groupIndex = arith::RemUIOp::create(builder, location, remaining,
                                              constant64(domain.cardinality));
    remaining = arith::DivUIOp::create(builder, location, remaining,
                                       constant64(domain.cardinality));
    uint64_t lastBase = 0;
    for (const DomainPattern &pattern : llvm::drop_end(domain.patterns))
      lastBase += pattern.cardinality;
    const DomainPattern &last = domain.patterns.back();
    auto materialize = [&](const DomainPattern &pattern, uint64_t base) {
      Value offset = arith::SubIOp::create(builder, location, groupIndex,
                                           constant64(base));
      Value free = expandStaticBits(offset, pattern.freeMask.getZExtValue());
      return arith::OrIOp::create(builder, location,
                                  constant64(pattern.value.getZExtValue()),
                                  free)
          .getResult();
    };
    Value selected = materialize(last, lastBase);
    uint64_t end = lastBase;
    for (const DomainPattern &pattern :
         llvm::reverse(ArrayRef(domain.patterns).drop_back())) {
      end -= pattern.cardinality;
      Value candidate = materialize(pattern, end);
      Value use = arith::CmpIOp::create(builder, location,
                                        arith::CmpIPredicate::ult, groupIndex,
                                        constant64(end + pattern.cardinality));
      selected =
          arith::SelectOp::create(builder, location, use, candidate, selected);
    }
    if (domain.offset != 0)
      selected = arith::ShLIOp::create(builder, location, selected,
                                       constant64(domain.offset));
    field = arith::OrIOp::create(builder, location, field, selected);
  }
  return field;
}

FailureOr<Value> RandomizeLowering::toRandomScalar(Value value,
                                                   Location valueLocation) {
  if (!isa<sim::UnpackedArrayType>(value.getType()))
    return unit.toPackedScalar(value, valueLocation);
  auto width = getIntegralRandomWidth(value.getType());
  if (!width || *width == 0)
    return failure();
  Type scalar = unit.streamContainsFourState(value.getType())
                    ? Type(sim::LogicType::get(function.getContext(), *width))
                    : Type(builder.getIntegerType(*width));
  return unit.convertFixedAggregateBitstream(value, scalar, scalar,
                                             valueLocation);
}

// Visit the leading elements of a container that its fixed shadow holds,
// carrying `initial` through `visit`.
BlockArgument RandomizeLowering::forEachLeadingElement(
    const Property &property, Value container, Value initial,
    function_ref<Value(Value ordinal, Value carried)> visit) {
  uint64_t count = sim::getAggregateNumElements(property.type);
  Value size =
      sim::SimContainerSizeOp::create(builder, location, i64, container);
  Value limit =
      arith::MinUIOp::create(builder, location, size, constant64(count));
  Block *header = unit.addBlock();
  header->addArgument(i64, location);
  header->addArgument(initial.getType(), location);
  Block *body = unit.addBlock();
  Block *done = unit.addBlock();
  done->addArgument(initial.getType(), location);
  cf::BranchOp::create(builder, location, header,
                       ValueRange{constant64(0), initial});
  unit.setCurrent(header);
  Value ordinal = header->getArgument(0);
  Value more = arith::CmpIOp::create(builder, location,
                                     arith::CmpIPredicate::ult, ordinal, limit);
  cf::CondBranchOp::create(builder, location, more, body, ValueRange{}, done,
                           ValueRange{header->getArgument(1)});
  unit.setCurrent(body);
  Value carried = visit(ordinal, header->getArgument(1));
  cf::BranchOp::create(builder, location, header,
                       ValueRange{arith::AddIOp::create(builder, location,
                                                        ordinal, constant64(1)),
                                  carried});
  unit.setCurrent(done);
  return done->getArgument(0);
}

// The size property has already resized the container.
void RandomizeLowering::storeContainerElements(const Property &property,
                                               Value container,
                                               Value elements) {
  auto array = cast<sim::UnpackedArrayType>(property.type);
  forEachLeadingElement(property, container, constant64(0),
                        [&](Value ordinal, Value carried) -> Value {
                          Value element = sim::SimArrayDynExtractOp::create(
                              builder, location, array.getElementType(),
                              elements, ordinal);
                          sim::SimContainerWriteOp::create(
                              builder, location, container, ordinal, element);
                          return carried;
                        });
}

LogicalResult RandomizeLowering::planPropertyDomains() {
  // The shadow reads the container's leading elements; the rest keep the
  // default value no constraint can observe.
  auto loadContainerElements = [&](const Property &property, Value container) {
    auto array = cast<sim::UnpackedArrayType>(property.type);
    return forEachLeadingElement(
        property, container,
        sim::SimAggregateDefaultOp::create(builder, location, array),
        [&](Value ordinal, Value elements) -> Value {
          Value element = sim::SimContainerReadOp::create(
              builder, location, array.getElementType(), container, ordinal);
          return sim::SimArrayDynInsertOp::create(builder, location, array,
                                                  elements, element, ordinal);
        });
  };
  zeroAssignment = constantAssignment64(0);
  currentAssignment = zeroAssignment;
  mutableMask = zeroAssignment;
  hasArrayElementModes = llvm::any_of(planned, [](const Property &property) {
    return property.elementModeReference || property.nestedElementModeField;
  });
  // All fields reached along the same path see one object and one mode
  // word (18.5.8, 18.8). A null link skips all the loads on that path.
  // An element plan may have called user code since the mode snapshot.
  if (!elementPlans.empty())
    nestedRoots.clear();
  for (auto hooks : nestedHooks.getAsRange<sim::RandomNestedHooksAttr>())
    if (sim::RandomizeHookAttr post = hooks.getPost()) {
      auto runtime = findHookObject(hooks, /*beforeSolve=*/false);
      if (failed(runtime))
        return failure();
      runtime->hook = post;
      nestedHookRuntimes.push_back(std::move(*runtime));
    }
  llvm::MapVector<SmallVector<Attribute>, SmallVector<Property *>> groups;
  for (Property &property : planned) {
    if (!property.nestedObjectReference)
      continue;
    SmallVector<Attribute> path;
    property.nestedObjectSlot.appendTo(path);
    for (const ObjectPathElement &element : property.nestedObjectPath)
      element.slot.appendTo(path);
    groups[path].push_back(&property);
  }
  for (auto &group : groups) {
    Property &first = *group.second.front();
    auto root = loadNestedRoot(first.nestedObjectSlot, first.nestedStorageType);
    if (failed(root))
      return failure();
    auto [object, isNull] = *root;
    Block *nullBlock = unit.addBlock();
    Block *objectBlock = unit.addBlock();
    Block *mergeBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, isNull, nullBlock, ValueRange{},
                             objectBlock, ValueRange{});

    unit.setCurrent(nullBlock);
    Value objectID = mergeBlock->addArgument(i64, location);
    SmallVector<Value> noObject{constant64(0)};
    Value absent = isNull;
    if (!first.nestedObjectPath.empty()) {
      absent = mergeBlock->addArgument(builder.getI1Type(), location);
      noObject.push_back(guardConstant(true));
    }
    for (Property *field : group.second) {
      field->nestedObjectID = objectID;
      field->nestedAbsent = absent;
      field->currentValue = mergeBlock->addArgument(field->type, location);
      field->nestedEnabled =
          mergeBlock->addArgument(builder.getI1Type(), location);
      noObject.push_back(createDefaultValue(builder, location, field->type));
      noObject.push_back(guardConstant(false));
      if (field->nestedElementModeField) {
        auto layout = getFixedRandomArrayLayout(field->type);
        auto bitmap = builder.getIntegerType(layout->elementCount);
        field->disabledElements = mergeBlock->addArgument(bitmap, location);
        noObject.push_back(arith::ConstantOp::create(
            builder, location, bitmap, builder.getIntegerAttr(bitmap, -1)));
      }
    }
    cf::BranchOp::create(builder, location, mergeBlock, noObject);

    unit.setCurrent(objectBlock);
    if (object.getType() != first.nestedObjectType)
      object = sim::SimClassCastOp::create(builder, location,
                                           first.nestedObjectType, object);
    auto concreteType = cast<sim::ClassHandleType>(first.nestedObjectType);
    FlatSymbolRefAttr objectModeField = first.nestedModeField;
    Value pathEnabled;
    for (const ObjectPathElement &element : first.nestedObjectPath) {
      Type modeReferenceType = sim::ManagedRefType::get(
          function.getContext(), i64, concreteType.getClassName());
      Value modeReference = sim::SimClassFieldRefOp::create(
          builder, location, modeReferenceType, object, objectModeField);
      Value objectMode = unit.loadRandomizationMode(modeReference, location);
      Value edgeModeBit =
          arith::AndIOp::create(builder, location, objectMode,
                                constant64(uint64_t{1} << element.modeIndex));
      Value edgeEnabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                edgeModeBit, constant64(0));
      pathEnabled = pathEnabled
                        ? arith::AndIOp::create(builder, location, pathEnabled,
                                                edgeEnabled)
                              .getResult()
                        : edgeEnabled;
      FailureOr<Value> loadedEdge = unit.loadRandomObject(
          object, element.slot, element.storageType, location);
      if (failed(loadedEdge))
        return failure();
      Value edgeNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *loadedEdge);
      Value edgeNonNull = arith::XOrIOp::create(
          builder, location, edgeNull,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      Block *edgeBlock = unit.addBlock();
      // Frozen links still have an object identity and state values.
      // Only null links stop the snapshot; modes control mutation below.
      cf::CondBranchOp::create(builder, location, edgeNonNull, edgeBlock,
                               ValueRange{}, nullBlock, ValueRange{});
      unit.setCurrent(edgeBlock);
      object = *loadedEdge;
      if (object.getType() != element.concreteType)
        object = sim::SimClassCastOp::create(builder, location,
                                             element.concreteType, object);
      concreteType = cast<sim::ClassHandleType>(element.concreteType);
      objectModeField = element.modeField;
    }
    SmallVector<Value> snapshot{
        sim::SimClassIdOp::create(builder, location, object)};
    if (!first.nestedObjectPath.empty())
      snapshot.push_back(guardConstant(false));
    Value childMode;
    for (Property *field : group.second) {
      Property &property = *field;
      Type nestedFieldType =
          property.isContainerSize || property.isContainerElements
              ? property.containerType
              : property.type;
      Type fieldReferenceType = sim::ManagedRefType::get(
          function.getContext(), nestedFieldType, concreteType.getClassName());
      Value fieldReference = sim::SimClassFieldRefOp::create(
          builder, location, fieldReferenceType, object, property.nestedField);
      FailureOr<Value> value = unit.loadReference(fieldReference, location);
      if (!childMode) {
        Type modeReferenceType = sim::ManagedRefType::get(
            function.getContext(), i64, concreteType.getClassName());
        Value childModeReference = sim::SimClassFieldRefOp::create(
            builder, location, modeReferenceType, object, objectModeField);
        childMode = unit.loadRandomizationMode(childModeReference, location);
      }
      Value childModeBit = arith::AndIOp::create(
          builder, location, childMode,
          constant64(uint64_t{1} << property.nestedModeIndex));
      Value childEnabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                childModeBit, constant64(0));
      if (pathEnabled)
        childEnabled =
            arith::AndIOp::create(builder, location, childEnabled, pathEnabled);
      if (failed(value))
        return failure();
      if (property.isContainerSize) {
        Value size =
            sim::SimContainerSizeOp::create(builder, location, i64, *value);
        value = arith::TruncIOp::create(builder, location, property.type, size)
                    .getResult();
      } else if (property.isContainerElements) {
        value = loadContainerElements(property, *value);
      }
      snapshot.push_back(*value);
      snapshot.push_back(childEnabled);
      if (property.nestedElementModeField) {
        Type modeBitmapType = property.disabledElements.getType();
        Type referenceType = sim::ManagedRefType::get(
            function.getContext(), modeBitmapType, concreteType.getClassName());
        Value reference = sim::SimClassFieldRefOp::create(
            builder, location, referenceType, object,
            property.nestedElementModeField);
        snapshot.push_back(sim::SimManagedLoadOp::create(
            builder, location, modeBitmapType, reference));
      }
    }
    cf::BranchOp::create(builder, location, mergeBlock, snapshot);
    unit.setCurrent(mergeBlock);
  }

  uint64_t currentOffset = 0;
  for (Property &property : planned) {
    propertyOffsets.push_back(static_cast<uint32_t>(currentOffset));
    Value nestedEnabled = property.nestedEnabled;
    FailureOr<Value> propertyValue = [&]() -> FailureOr<Value> {
      if (property.nestedObjectReference)
        return property.currentValue;
      if (!property.isContainerSize && !property.isContainerElements)
        return loadProperty(property);
      FailureOr<Value> container = loadContainerProperty(property);
      if (failed(container))
        return failure();
      if (property.isContainerElements)
        return loadContainerElements(property, *container);
      Value size =
          sim::SimContainerSizeOp::create(builder, location, i64, *container);
      return arith::TruncIOp::create(builder, location, property.type, size)
          .getResult();
    }();
    if (failed(propertyValue))
      return failure();
    property.currentValue = *propertyValue;
    FailureOr<Value> scalar = [&]() -> FailureOr<Value> {
      if (getRandomRealElementType(property.type)) {
        property.originalScalar = *propertyValue;
        // Sampling coordinates are wider than stored IEEE payloads. Keep
        // each leaf's original value so disabled elements, including NaNs
        // and signed zero, never round-trip through a numeric rank.
        std::function<Value(Value, unsigned)> encode =
            [&](Value value, unsigned offset) -> Value {
          Type type = value.getType();
          unsigned width = *getRandomPropertyWidth(type);
          Type integer = builder.getIntegerType(width);
          if (auto floating = dyn_cast<FloatType>(type)) {
            realPropertyOffsets[offset] = realPropertyLeaves.size();
            realPropertyLeaves.push_back(
                {static_cast<unsigned>(propertyOffsets.size() - 1),
                 offset,
                 width,
                 floating,
                 value,
                 {}});
            return sim::SimRandomRealToRankOp::create(
                       builder, location, integer, builder.getI1Type(), value)
                .getRank();
          }
          auto array = cast<sim::UnpackedArrayType>(type);
          unsigned count = sim::getAggregateNumElements(array);
          unsigned elementWidth =
              *getRandomPropertyWidth(array.getElementType());
          auto constant = [&](uint64_t bits) -> Value {
            return arith::ConstantOp::create(
                builder, location, integer,
                builder.getIntegerAttr(integer, bits));
          };
          Value result = constant(0);
          for (unsigned ordinal = 0; ordinal != count; ++ordinal) {
            unsigned low = (count - ordinal - 1) * elementWidth;
            Value element = sim::SimAggregateExtractOp::create(
                builder, location, array.getElementType(), value,
                builder.getI64IntegerAttr(ordinal));
            Value bits = encode(element, offset + low);
            if (elementWidth != width)
              bits = arith::ExtUIOp::create(builder, location, integer, bits);
            if (low)
              bits =
                  arith::ShLIOp::create(builder, location, bits, constant(low));
            result = arith::OrIOp::create(builder, location, result, bits);
          }
          return result;
        };
        return encode(*propertyValue, currentOffset);
      }
      return toRandomScalar(*propertyValue, location);
    }();
    if (succeeded(scalar) && !getRandomRealElementType(property.type))
      property.originalScalar = *scalar;
    FailureOr<Value> extended =
        succeeded(scalar) ? unit.convert(*scalar, assignmentType,
                                         property.isSigned, location, false)
                          : FailureOr<Value>(failure());
    if (failed(extended))
      return failure();
    APInt valueMask = APInt::getLowBitsSet(assignmentWidth, property.width);
    Value bits = arith::AndIOp::create(builder, location, *extended,
                                       constantAssignment(valueMask));

    Value propertyMode =
        arith::AndIOp::create(builder, location, relevantMode,
                              constant64(uint64_t{1} << property.modeIndex));
    Value enabled =
        checkerOnly
            ? arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(false))
                  .getResult()
            : arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    propertyMode, constant64(0))
                  .getResult();
    if (nestedEnabled)
      enabled =
          arith::AndIOp::create(builder, location, enabled, nestedEnabled);
    Value activeElementMask;
    if (property.elementModeReference) {
      FailureOr<Value> bitmap =
          unit.loadReference(property.elementModeReference, location);
      if (failed(bitmap))
        return failure();
      property.disabledElements = *bitmap;
    }
    if (Value bitmap = property.disabledElements) {
      auto bitmapType = cast<IntegerType>(bitmap.getType());
      auto bitmapConstant = [&](APInt value) -> Value {
        return arith::ConstantOp::create(
            builder, location, bitmapType,
            builder.getIntegerAttr(bitmapType, value));
      };
      Value zero = bitmapConstant(APInt(bitmapType.getWidth(), 0));
      Value allDisabled =
          bitmapConstant(APInt::getAllOnes(bitmapType.getWidth()));
      Value anyActive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, bitmap, allDisabled);
      enabled = arith::AndIOp::create(builder, location, enabled, anyActive);
      if (!nestedEnabled) {
        Value allActive = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, bitmap, zero);
        randomizationEnabled = arith::AndIOp::create(
            builder, location, randomizationEnabled, allActive);
      }
      // Solver masks describe representation bits, while the persistent
      // array inventory has one bit per complete integral element. Spread
      // those bits with logarithmically many shifts, then fill each leaf's
      // representation. Do not emit an aggregate-width constant per element.
      Value activeBits =
          arith::XOrIOp::create(builder, location, bitmap, allDisabled);
      FailureOr<Value> extendedModes =
          unit.convert(activeBits, assignmentType, false, location);
      if (failed(extendedModes))
        return failure();
      activeElementMask = *extendedModes;
      if (property.elementWidth > 1) {
        uint64_t highestBlock =
            bitmapType.getWidth() > 1
                ? uint64_t{1} << llvm::Log2_64(bitmapType.getWidth() - 1)
                : 0;
        for (uint64_t block = highestBlock; block; block >>= 1) {
          uint64_t distance = uint64_t{property.elementWidth - 1} * block;
          APInt placement(assignmentWidth, 0);
          for (uint64_t leaf = 0; leaf < bitmapType.getWidth(); ++leaf)
            placement.setBit(leaf + uint64_t{property.elementWidth - 1} *
                                        (leaf & ~(block - 1)));
          Value shifted =
              arith::ShLIOp::create(builder, location, activeElementMask,
                                    constantAssignment64(distance));
          Value spread = arith::OrIOp::create(builder, location,
                                              activeElementMask, shifted);
          activeElementMask = arith::AndIOp::create(
              builder, location, spread, constantAssignment(placement));
        }
        for (uint64_t filled = 1; filled < property.elementWidth;) {
          uint64_t step =
              std::min(filled, uint64_t{property.elementWidth} - filled);
          activeElementMask = arith::OrIOp::create(
              builder, location, activeElementMask,
              arith::ShLIOp::create(builder, location, activeElementMask,
                                    constantAssignment64(step)));
          filled += step;
        }
      }
      if (currentOffset)
        activeElementMask =
            arith::ShLIOp::create(builder, location, activeElementMask,
                                  constantAssignment64(currentOffset));
    }
    if (property.isContainerSize && !property.hasUnconditionalSizeConstraint) {
      Value disabledSizeConstraints =
          arith::AndIOp::create(builder, location, relevantConstraintMode,
                                constant64(property.sizeConstraintMask));
      Value allSizeConstraintsDisabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, disabledSizeConstraints,
          constant64(property.sizeConstraintMask));
      enabled = arith::AndIOp::create(
          builder, location, enabled,
          arith::XOrIOp::create(
              builder, location, allSizeConstraintsDisabled,
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true))));
    }
    propertyEnabled.push_back(enabled);
    if (property.isRandC &&
        (useCyclicPlan ||
         (checkerOnly && isa<sim::UnpackedArrayType>(property.type)))) {
      auto key = unit.loadReference(property.randcKeyReference, location);
      auto position =
          unit.loadReference(property.randcPositionReference, location);
      auto domain = unit.loadReference(property.randcDomainReference, location);
      if (failed(key) || failed(position) || failed(domain))
        return failure();
      property.nextRandcKey = *key;
      property.nextRandcPosition = *position;
      property.nextRandcDomain = *domain;
    } else if (property.isRandC) {
      Block *enabledBlock = unit.addBlock();
      Block *disabledBlock = unit.addBlock();
      Block *mergeBlock = unit.addBlock();
      Value mergedState = mergeBlock->addArgument(i64, location);
      Value mergedBits = mergeBlock->addArgument(assignmentType, location);
      Value mergedKey = mergeBlock->addArgument(i64, location);
      Value mergedPosition = mergeBlock->addArgument(i64, location);
      cf::CondBranchOp::create(builder, location, enabled, enabledBlock,
                               ValueRange{}, disabledBlock, ValueRange{});

      unit.setCurrent(disabledBlock);
      cf::BranchOp::create(
          builder, location, mergeBlock,
          ValueRange{state, bits, constant64(0), constant64(0)});

      unit.setCurrent(enabledBlock);
      FailureOr<Value> key =
          unit.loadReference(property.randcKeyReference, location);
      FailureOr<Value> position =
          unit.loadReference(property.randcPositionReference, location);
      if (failed(key) || failed(position))
        return failure();
      uint64_t semanticCardinality = propertyDomainCardinality(property);
      if (semanticCardinality == 0 ||
          semanticCardinality > (uint64_t{1} << 32)) {
        emitError(location)
            << "randc semantic domains must contain at most 2^32 values";
        return failure();
      }
      if (semanticCardinality == 1) {
        Value value =
            property.domains.empty()
                ? constant64(0)
                : materializePropertyDomainIndex(property, constant64(0));
        if (value.getType() != assignmentType)
          value =
              arith::ExtUIOp::create(builder, location, assignmentType, value);
        cf::BranchOp::create(builder, location, mergeBlock,
                             ValueRange{state, value, *key, *position});
      } else {
        unsigned cycleWidth = llvm::Log2_64_Ceil(semanticCardinality);
        Block *cycleEntry = unit.addBlock();
        Value cycleState = cycleEntry->addArgument(i64, location);
        Value cycleKey = cycleEntry->addArgument(i64, location);
        Value cyclePosition = cycleEntry->addArgument(i64, location);
        Block *rekeyBlock = unit.addBlock();
        Block *cycleBlock = unit.addBlock();
        Value activeState = cycleBlock->addArgument(i64, location);
        Value activeKey = cycleBlock->addArgument(i64, location);
        Value activePosition = cycleBlock->addArgument(i64, location);
        cf::BranchOp::create(builder, location, cycleEntry,
                             ValueRange{state, *key, *position});

        unit.setCurrent(cycleEntry);
        Value needsRekey =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  cyclePosition, constant64(0));
        cf::CondBranchOp::create(
            builder, location, needsRekey, rekeyBlock,
            ValueRange{cycleState, cycleKey, cyclePosition}, cycleBlock,
            ValueRange{cycleState, cycleKey, cyclePosition});

        Value rekeyState = rekeyBlock->addArgument(i64, location);
        rekeyBlock->addArgument(i64, location);
        Value rekeyPosition = rekeyBlock->addArgument(i64, location);
        unit.setCurrent(rekeyBlock);
        Value newKey = next64(rekeyState);
        cf::BranchOp::create(builder, location, cycleBlock,
                             ValueRange{rekeyState, newKey, rekeyPosition});

        unit.setCurrent(cycleBlock);
        auto cycle = sim::SimRandomCycleNextOp::create(
            builder, location, activeKey, activePosition,
            builder.getI32IntegerAttr(cycleWidth));
        Value valid = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ult, cycle.getValue(),
            constant64(semanticCardinality));
        Value semanticValue =
            property.domains.empty()
                ? cycle.getValue()
                : materializePropertyDomainIndex(property, cycle.getValue());
        if (semanticValue.getType() != assignmentType)
          semanticValue = arith::ExtUIOp::create(builder, location,
                                                 assignmentType, semanticValue);
        cf::CondBranchOp::create(
            builder, location, valid, mergeBlock,
            ValueRange{activeState, semanticValue, activeKey,
                       cycle.getNextPosition()},
            cycleEntry,
            ValueRange{activeState, activeKey, cycle.getNextPosition()});
      }

      unit.setCurrent(mergeBlock);
      state = mergedState;
      bits = mergedBits;
      property.nextRandcKey = mergedKey;
      property.nextRandcPosition = mergedPosition;
      FailureOr<Value> cyclic =
          unit.convert(bits, property.type, false, location);
      if (failed(cyclic))
        return failure();
      property.currentValue = arith::SelectOp::create(
          builder, location, enabled, *cyclic, property.currentValue);
    }
    APInt shiftedValueMask = valueMask;
    if (currentOffset != 0) {
      bits = arith::ShLIOp::create(builder, location, bits,
                                   constantAssignment64(currentOffset));
      shiftedValueMask = shiftedValueMask.shl(currentOffset);
    }
    currentAssignment =
        arith::OrIOp::create(builder, location, currentAssignment, bits);

    Value enabledMask = constantAssignment64(0);
    if (!property.isRandC) {
      Value all = constantAssignment(shiftedValueMask);
      enabledMask =
          arith::SelectOp::create(builder, location, enabled, all, enabledMask);
    }
    if (activeElementMask)
      enabledMask = arith::AndIOp::create(builder, location, enabledMask,
                                          activeElementMask);
    propertyMutableMasks.push_back(enabledMask);
    mutableMask =
        arith::OrIOp::create(builder, location, mutableMask, enabledMask);
    currentOffset += property.width;
  }
  // A present child may have no active fields. In that case check the
  // snapshot directly, just as for an inactive array (18.8).
  if (!groups.empty() && planned.size() == 1 && plannedContainers.empty())
    allPropertiesDisabled = guardNot(propertyEnabled.front());
  else if (!groups.empty() && !hasRandC && plannedContainers.empty()) {
    allPropertiesDisabled =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              mutableMask, zeroAssignment);
  } else if (hasArrayElementModes || !groups.empty()) {
    Value anyActive = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    for (Value enabled : propertyEnabled)
      anyActive = arith::OrIOp::create(builder, location, anyActive, enabled);
    for (const ContainerProperty &property : plannedContainers) {
      if (property.inertClassHandles)
        continue;
      Value disabled =
          arith::AndIOp::create(builder, location, relevantMode,
                                constant64(uint64_t{1} << property.modeIndex));
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, disabled, constant64(0));
      anyActive = arith::OrIOp::create(builder, location, anyActive, active);
    }
    allPropertiesDisabled = arith::XOrIOp::create(
        builder, location, anyActive,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
  }
  return success();
}

bool RandomizeLowering::hasConditionalPaths(const SolveBeforeEdge &edge) {
  if (edge.projectArguments)
    return true;
  if (edge.beforePath == UINT_MAX)
    return false;
  const auto &paths = priorityPaths.find(edge.source)->second;
  return paths[edge.beforePath].context != 0 ||
         paths[edge.afterPath].context != 0;
}

LogicalResult RandomizeLowering::planOrdering() {
  cyclicFieldRanges =
      SmallVector<std::pair<unsigned, unsigned>>(planned.size());
  if (useCyclicPlan)
    for (auto [index, property] : llvm::enumerate(planned)) {
      if (!property.isRandC)
        continue;
      auto layout = getFixedRandomArrayLayout(property.type);
      unsigned count = layout ? layout->elementCount : 1;
      unsigned width = layout ? layout->elementWidth : property.width;
      unsigned first = cyclicFields.size();
      std::function<void(Type, Value, Value, Value)> visit = [&, &index = index,
                                                              &property =
                                                                  property](
                                                                 Type type,
                                                                 Value key,
                                                                 Value position,
                                                                 Value domain) {
        if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
          for (unsigned ordinal = 0;
               ordinal != sim::getAggregateNumElements(array); ++ordinal) {
            auto extract = [&](Value value) -> Value {
              return sim::SimAggregateExtractOp::create(
                  builder, location,
                  sim::getAggregateElementType(value.getType(), ordinal), value,
                  builder.getI64IntegerAttr(ordinal));
            };
            Value elementKey = extract(key);
            Value elementPosition = extract(position);
            Value elementDomain = extract(domain);
            visit(array.getElementType(), elementKey, elementPosition,
                  elementDomain);
          }
          return;
        }
        // Logical bit streams place the first declared leaf at the high
        // end. The persistent mode bitmap follows low-to-high bit offsets.
        unsigned leaf = count - 1 - (cyclicFields.size() - first);
        Value enabled = propertyEnabled[index];
        if (property.disabledElements) {
          Type bitmapType = property.disabledElements.getType();
          Value shift = constant64(leaf);
          unsigned bitmapWidth = cast<IntegerType>(bitmapType).getWidth();
          if (bitmapWidth < 64)
            shift =
                arith::TruncIOp::create(builder, location, bitmapType, shift);
          else if (bitmapWidth > 64)
            shift =
                arith::ExtUIOp::create(builder, location, bitmapType, shift);
          Value disabled = arith::ShRUIOp::create(
              builder, location, property.disabledElements, shift);
          if (!disabled.getType().isInteger(1))
            disabled = arith::TruncIOp::create(builder, location,
                                               builder.getI1Type(), disabled);
          Value active = arith::XOrIOp::create(
              builder, location, disabled,
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true)));
          enabled = arith::AndIOp::create(builder, location, enabled, active);
        }
        cyclicFields.push_back({width, propertyOffsets[index] + leaf * width,
                                enabled, key, position, domain});
      };
      visit(property.type, property.nextRandcKey, property.nextRandcPosition,
            property.nextRandcDomain);
      cyclicFieldRanges[index] = {first, cyclicFields.size()};
    }
  activeGuardBits = mutableMask;
  auto includeCyclicBits = [&](unsigned width, unsigned fieldOffset,
                               Value enabled) -> Value {
    // Each leaf uses bounded-width constants and the shared assignment zero.
    // Avoid allocating an aggregate-width literal for every array element.
    Value propertyMask =
        constant64(APInt::getLowBitsSet(64, width).getZExtValue());
    if (assignmentType != i64)
      propertyMask = arith::ExtUIOp::create(builder, location, assignmentType,
                                            propertyMask);
    if (fieldOffset) {
      Value offset = constant64(fieldOffset);
      if (assignmentType != i64)
        offset =
            arith::ExtUIOp::create(builder, location, assignmentType, offset);
      propertyMask =
          arith::ShLIOp::create(builder, location, propertyMask, offset);
    }
    activeGuardBits = arith::OrIOp::create(
        builder, location, activeGuardBits,
        arith::SelectOp::create(builder, location, enabled, propertyMask,
                                zeroAssignment));
    return propertyMask;
  };
  if (useCyclicPlan)
    for (CyclicField &field : cyclicFields)
      field.mask = includeCyclicBits(field.width, field.offset, field.enabled);
  else
    for (auto [index, property] : llvm::enumerate(planned))
      if (property.isRandC && !isa<sim::UnpackedArrayType>(property.type))
        includeCyclicBits(property.width, propertyOffsets[index],
                          propertyEnabled[index]);
  auto sameObjectOccurrence = [](const Property &left, const Property &right) {
    if (left.nestedObjectSlot != right.nestedObjectSlot ||
        left.nestedObjectPath.size() != right.nestedObjectPath.size())
      return false;
    return llvm::equal(left.nestedObjectPath, right.nestedObjectPath,
                       [](const ObjectPathElement &leftElement,
                          const ObjectPathElement &rightElement) {
                         return leftElement.slot == rightElement.slot;
                       });
  };
  auto objectOwnerType = [](const Property &property) {
    return property.nestedObjectPath.empty()
               ? property.nestedObjectType
               : property.nestedObjectPath.back().concreteType;
  };
  // A handle may name the receiver itself, whose own properties are planned
  // without an object reference, before or after those of the handle.
  auto isReceiverProperty = [&](const Property &property) {
    return objectType && property.field && !property.nestedObjectReference &&
           !property.storagePath && !property.isContainerElements;
  };
  auto aliasField = [&](const Property &property) {
    return isReceiverProperty(property) ? property.field : property.nestedField;
  };
  auto aliasOwner = [&](const Property &property) -> Type {
    return isReceiverProperty(property) ? objectType
                                        : objectOwnerType(property);
  };
  Value receiverID;
  for (auto [leftIndex, left] : llvm::enumerate(planned)) {
    if (!left.nestedObjectReference && !isReceiverProperty(left))
      continue;
    for (auto [relativeRightIndex, right] :
         llvm::enumerate(ArrayRef(planned).drop_front(leftIndex + 1))) {
      unsigned rightIndex = leftIndex + 1 + relativeRightIndex;
      if (!right.nestedObjectReference && !isReceiverProperty(right))
        continue;
      if (aliasField(left) != aliasField(right) ||
          aliasOwner(left) != aliasOwner(right) ||
          sameObjectOccurrence(left, right))
        continue;
      // A container has two plans, one of its size and one of its elements.
      if (left.isContainerSize != right.isContainerSize)
        continue;
      if (left.type != right.type || left.width != right.width) {
        emitError(location)
            << "aliased random-object field plans have inconsistent types";
        return failure();
      }
      for (unsigned index : {static_cast<unsigned>(leftIndex), rightIndex}) {
        if (!isReceiverProperty(planned[index]))
          continue;
        if (!receiverID)
          receiverID = sim::SimClassIdOp::create(builder, location, receiver);
        planned[index].nestedObjectID = receiverID;
      }
      Value bothEnabled =
          arith::AndIOp::create(builder, location, propertyEnabled[leftIndex],
                                propertyEnabled[rightIndex]);
      Value sameID =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                left.nestedObjectID, right.nestedObjectID);
      aliasEqualities.push_back(
          {propertyOffsets[leftIndex], propertyOffsets[rightIndex], left.width,
           arith::AndIOp::create(builder, location, bothEnabled, sameID),
           sameID, static_cast<unsigned>(leftIndex), rightIndex});
    }
  }
  if (!aliasEqualities.empty()) {
    // One live path makes the actual field random through every alias.
    // Keep each physical view's mask in its own range and translate it with
    // SSA shifts, avoiding an aggregate-width literal for every alias pair.
    llvm::DenseMap<unsigned, Value> aliasDistances;
    for (const AliasEquality &alias : aliasEqualities) {
      unsigned left = alias.leftProperty, right = alias.rightProperty;
      unsigned distance = alias.rightOffset - alias.leftOffset;
      Value &shift = aliasDistances[distance];
      if (!shift) {
        shift = constant64(distance);
        if (assignmentType != i64)
          shift =
              arith::ExtUIOp::create(builder, location, assignmentType, shift);
      }
      Value fromRight = arith::ShRUIOp::create(
          builder, location, propertyMutableMasks[right], shift);
      Value fromLeft = arith::ShLIOp::create(builder, location,
                                             propertyMutableMasks[left], shift);
      auto transfer = [&](Value original, Value incoming) -> Value {
        return arith::OrIOp::create(
            builder, location, original,
            arith::SelectOp::create(builder, location, alias.sameObject,
                                    incoming, zeroAssignment));
      };
      propertyMutableMasks[left] =
          transfer(propertyMutableMasks[left], fromRight);
      propertyMutableMasks[right] =
          transfer(propertyMutableMasks[right], fromLeft);
      Value anyEnabled = arith::OrIOp::create(
          builder, location, propertyEnabled[left], propertyEnabled[right]);
      for (unsigned index : {left, right})
        propertyEnabled[index] =
            arith::SelectOp::create(builder, location, alias.sameObject,
                                    anyEnabled, propertyEnabled[index]);
    }
    // Alias candidates for a field form a complete graph in declaration
    // order. The first member collects the whole live mask, and the last
    // member carries that union to every remaining member in the same pass.
    mutableMask = zeroAssignment;
    for (Value fieldMask : propertyMutableMasks)
      mutableMask =
          arith::OrIOp::create(builder, location, mutableMask, fieldMask);
    activeGuardBits =
        arith::OrIOp::create(builder, location, activeGuardBits, mutableMask);
    for (AliasEquality &alias : aliasEqualities) {
      Value bothEnabled = arith::AndIOp::create(
          builder, location, propertyEnabled[alias.leftProperty],
          propertyEnabled[alias.rightProperty]);
      alias.active = arith::AndIOp::create(builder, location, bothEnabled,
                                           alias.sameObject);
    }
  }
  fixedAssignment = arith::AndIOp::create(
      builder, location, currentAssignment,
      arith::XOrIOp::create(builder, location, mutableMask,
                            domainMaskConstant));
  for (RealPropertyLeaf &leaf : realPropertyLeaves) {
    // Element modes and alias propagation have already formed the complete
    // mutable mask. A real leaf is enabled as one whole numeric coordinate.
    Value selected = arith::AndIOp::create(
        builder, location, propertyMutableMasks[leaf.property],
        constantAssignment(APInt::getBitsSet(assignmentWidth, leaf.offset,
                                             leaf.offset + leaf.width)));
    leaf.enabled = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, selected, zeroAssignment);
  }

  for (auto [index, child] : llvm::enumerate(children)) {
    if (isReceiverChild(index))
      continue;
    child->walk([&](semantic::SVExpressionConstraintOp expression) {
      hasSoftConstraint |= expression.getIsSoft();
    });
  }
  if (constraintTemplate)
    constraintTemplate.getBody().walk(
        [&](sim::SimRandomSoftConstraintOp) { hasSoftConstraint = true; });

  uint64_t solvePropertyOffset = 0;
  for (const Property &property : planned) {
    propertyMasks.push_back(
        APInt::getLowBitsSet(assignmentWidth, property.width)
            .shl(solvePropertyOffset));
    solvePropertyOffset += property.width;
  }
  llvm::DenseSet<std::tuple<APInt, APInt, uint32_t, uint8_t, Operation *,
                            unsigned, unsigned, uint8_t>>
      solveBeforeEdgeKeys;
  auto appendSolveBeforeEdge = [&](const SolveBeforeEdge &edge) {
    if (solveBeforeEdgeKeys
            .insert({edge.beforeMask, edge.afterMask, edge.constraintBlock,
                     static_cast<uint8_t>(edge.functionPriority), edge.source,
                     edge.beforePath, edge.afterPath,
                     static_cast<uint8_t>(edge.projectArguments)})
            .second)
      solveBeforeEdges.push_back(edge);
  };
  APInt randomAssignmentMask =
      APInt::getLowBitsSet(assignmentWidth, totalWidth);
  auto randomPropertyMask = [&](Operation *expression) -> FailureOr<APInt> {
    FailureOr<Type> type = queryNormalizedSemanticType(expression);
    auto width = succeeded(type) ? sim::getPackedWidth(*type) : std::nullopt;
    if (!width || *width == 0) {
      emitError(getSemanticLocation(expression))
          << "solve before operands must be integral random values";
      return failure();
    }
    if (auto offset =
            sim::get<sim::metadata::RandomVariableBitOffset>(expression)) {
      const APInt &value = offset.getValue();
      if (value.isNegative() || value.getActiveBits() > 32 ||
          value.getZExtValue() > totalWidth ||
          *width > totalWidth - value.getZExtValue()) {
        emitError(getSemanticLocation(expression))
            << "solve before selected path is out of range";
        return failure();
      }
      APInt mask = APInt::getLowBitsSet(assignmentWidth, *width)
                       .shl(value.getZExtValue());
      for (auto [index, property] : llvm::enumerate(planned))
        if (property.isRandC && !(mask & propertyMasks[index]).isZero()) {
          emitError(getSemanticLocation(expression))
              << "solve before cannot order randc values";
          return failure();
        }
      return mask;
    }
    auto indexAttr = sim::get<sim::metadata::RandomVariable>(expression);
    if (!indexAttr || indexAttr.getValue().isNegative() ||
        indexAttr.getValue().getActiveBits() > 64 ||
        indexAttr.getValue().getZExtValue() >= planned.size()) {
      emitError(getSemanticLocation(expression))
          << "solve before currently requires direct rand properties";
      return failure();
    }
    unsigned index = indexAttr.getValue().getZExtValue();
    if (planned[index].isRandC) {
      emitError(getSemanticLocation(expression))
          << "solve before cannot order randc values";
      return failure();
    }
    return propertyMasks[index];
  };
  priorityContexts = SmallVector<PriorityContext>{{0, nullptr, true}};
  for (auto [index, root] : llvm::enumerate(children)) {
    if (isReceiverChild(index))
      continue;
    uint32_t solveConstraintBlock = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;
    if (auto block = sim::get<sim::metadata::RandomConstraintBlock>(root)) {
      APInt value = block.getValue();
      if (value.isNegative() || value.getActiveBits() > 64 ||
          value.getZExtValue() >= constraintCount) {
        emitError(getSemanticLocation(root))
            << "random constraint block index is malformed";
        return failure();
      }
      solveConstraintBlock = static_cast<uint32_t>(value.getZExtValue());
    }
    SmallVector<Operation *> sources;
    root->walk([&](Operation *node) {
      if (isa<semantic::SVExpressionConstraintOp,
              semantic::SVUniquenessConstraintOp,
              semantic::SVDisableSoftConstraintOp>(node))
        sources.push_back(node);
    });
    SmallVector<unsigned> contextMap{0};
    if (auto contexts = sim::get<sim::metadata::RandomPriorityContexts>(root)) {
      llvm::DenseMap<uint64_t, std::pair<Operation *, unsigned>> conditions;
      llvm::DenseMap<uint64_t, std::pair<int64_t, int64_t>> selectionBounds;
      root->walk([&](Operation *expression) {
        auto id = sim::get<sim::metadata::RandomPriorityCondition>(expression);
        if (!id || id.getValue().isNegative() ||
            id.getValue().getActiveBits() > 64)
          return;
        auto parts = getChildren(expression);
        if (isa<semantic::SVConditionalExpressionOp>(expression) &&
            parts.size() == 3)
          // Retained actual evaluation inputs precede expanded copies.
          conditions.try_emplace(id.getValue().getZExtValue(), parts.front(),
                                 0);
        else if (auto binary =
                     dyn_cast<semantic::SVBinaryExpressionOp>(expression);
                 binary && parts.size() == 2 &&
                 (binary.getOperatorKind() ==
                      semantic::SVBinaryOperator::LogicalAnd ||
                  binary.getOperatorKind() ==
                      semantic::SVBinaryOperator::LogicalOr))
          conditions.try_emplace(id.getValue().getZExtValue(), expression, 1);
        else if (auto window = getRandomSelectionWindow(expression)) {
          auto indexType = queryNormalizedSemanticType(parts[1]);
          if (succeeded(indexType) && sim::getPackedWidth(*indexType)) {
            conditions.try_emplace(id.getValue().getZExtValue(), parts[1], 2);
            selectionBounds.try_emplace(id.getValue().getZExtValue(),
                                        window->first, window->last);
          }
        }
      });
      for (Attribute attribute : contexts) {
        auto record = dyn_cast<DictionaryAttr>(attribute);
        auto parent =
            record ? record.getAs<IntegerAttr>("parent") : IntegerAttr{};
        auto condition =
            record ? record.getAs<IntegerAttr>("condition") : IntegerAttr{};
        auto positive =
            record ? record.getAs<BoolAttr>("positive") : BoolAttr{};
        auto kind = record ? record.getAs<IntegerAttr>("kind") : IntegerAttr{};
        auto selectedIndex =
            record ? record.getAs<IntegerAttr>("index") : IntegerAttr{};
        if (!parent || !condition || !positive ||
            (record.size() != 3 && record.size() != 4 && record.size() != 5) ||
            (record.size() >= 4 &&
             (!kind || kind.getValue().isNegative() ||
              kind.getValue().getActiveBits() > 2 || kind.getInt() > 2)) ||
            ((kind && kind.getInt() == 2)
                 ? (record.size() != 5 || !selectedIndex ||
                    !selectedIndex.getValue().isSignedIntN(64) ||
                    !positive.getValue())
                 : record.size() == 5) ||
            parent.getValue().isNegative() ||
            parent.getValue().getActiveBits() > 64 ||
            parent.getValue().getZExtValue() >= contextMap.size() ||
            condition.getValue().isNegative() ||
            condition.getValue().getActiveBits() > 64 ||
            !conditions.contains(condition.getValue().getZExtValue())) {
          emitError(getSemanticLocation(root))
              << "constraint function branch context metadata is malformed";
          return failure();
        }
        auto selected = conditions.lookup(condition.getValue().getZExtValue());
        if (selected.second != (kind ? kind.getInt() : 0)) {
          emitError(getSemanticLocation(root))
              << "constraint function branch context kind is inconsistent";
          return failure();
        }
        if (selectedIndex) {
          auto bounds =
              selectionBounds.lookup(condition.getValue().getZExtValue());
          if (selectedIndex.getInt() < bounds.first ||
              selectedIndex.getInt() > bounds.second) {
            emitError(getSemanticLocation(root))
                << "constraint function selected index context is out of range";
            return failure();
          }
        }
        contextMap.push_back(priorityContexts.size());
        priorityContexts.push_back(
            {contextMap[parent.getValue().getZExtValue()], selected.first,
             positive.getValue(),
             selectedIndex ? std::optional(selectedIndex.getInt())
                           : std::nullopt});
      }
    }
    for (Operation *source : sources)
      if (auto paths = sim::get<sim::metadata::RandomPriorityPaths>(source)) {
        auto &decoded = priorityPaths[source];
        for (Attribute attribute : paths) {
          auto record = dyn_cast<DictionaryAttr>(attribute);
          auto mask =
              record ? record.getAs<IntegerAttr>("mask") : IntegerAttr{};
          auto argument =
              record ? record.getAs<BoolAttr>("argument") : BoolAttr{};
          auto context =
              record ? record.getAs<IntegerAttr>("context") : IntegerAttr{};
          auto local = record ? record.getAs<BoolAttr>("local") : BoolAttr{};
          auto call =
              record ? record.getAs<IntegerAttr>("call") : IntegerAttr{};
          if (!mask || !argument || !context ||
              (record.size() != 3 && record.size() != 4 &&
               record.size() != 5) ||
              (record.size() >= 4 && !local) ||
              (record.size() == 5 &&
               (!call || !argument.getValue() || call.getValue().isNegative() ||
                call.getValue().getActiveBits() > 32 || call.getInt() == 0)) ||
              (record.size() != 5 && call) ||
              mask.getValue().getActiveBits() > assignmentWidth ||
              !(mask.getValue().zextOrTrunc(assignmentWidth) &
                ~randomAssignmentMask)
                   .isZero() ||
              context.getValue().isNegative() ||
              context.getValue().getActiveBits() > 64 ||
              context.getValue().getZExtValue() >= contextMap.size()) {
            emitError(getSemanticLocation(source))
                << "constraint function path inventory metadata is malformed";
            return failure();
          }
          decoded.push_back({mask.getValue().zextOrTrunc(assignmentWidth),
                             argument.getValue(),
                             contextMap[context.getValue().getZExtValue()],
                             local ? local.getValue() : true,
                             call ? static_cast<unsigned>(call.getInt()) : 0});
        }
      }
    if (Attribute order = sim::get<sim::metadata::RandomFunctionOrder>(root)) {
      hasSolveBefore = true;
      hasFunctionPriority = true;
      SmallVector<Operation *> edgeSources;
      SmallVector<std::pair<unsigned, unsigned>> edgePaths;
      SmallVector<uint8_t> edgeProjections;
      SmallVector<APInt> pairs;
      if (auto dense = dyn_cast<DenseI64ArrayAttr>(order)) {
        for (int64_t value : dense.asArrayRef())
          pairs.emplace_back(assignmentWidth, static_cast<uint64_t>(value));
      } else if (auto array = dyn_cast<ArrayAttr>(order)) {
        for (Attribute value : array) {
          if (auto record = dyn_cast<DictionaryAttr>(value)) {
            auto before = record.getAs<IntegerAttr>("before");
            auto after = record.getAs<IntegerAttr>("after");
            auto source = record.getAs<IntegerAttr>("source");
            auto projectArguments = record.getAs<BoolAttr>("project_arguments");
            if (!before || !after || !source ||
                (record.size() != 3 && record.size() != 5 &&
                 record.size() != 6) ||
                (record.size() == 6 &&
                 (!projectArguments || !projectArguments.getValue())) ||
                (record.size() != 6 && projectArguments) ||
                before.getValue().getActiveBits() > assignmentWidth ||
                after.getValue().getActiveBits() > assignmentWidth ||
                source.getValue().isNegative() ||
                source.getValue().getActiveBits() > 64 ||
                source.getValue().getZExtValue() >= sources.size() ||
                pairs.size() != edgeSources.size() * 2) {
              emitError(getSemanticLocation(root))
                  << "constraint function ordering source metadata is "
                     "malformed";
              return failure();
            }
            pairs.push_back(before.getValue().zextOrTrunc(assignmentWidth));
            pairs.push_back(after.getValue().zextOrTrunc(assignmentWidth));
            Operation *sourceOp = sources[source.getValue().getZExtValue()];
            edgeSources.push_back(sourceOp);
            unsigned beforeIndex = UINT_MAX, afterIndex = UINT_MAX;
            if (record.size() >= 5) {
              auto beforePath = record.getAs<IntegerAttr>("before_path");
              auto afterPath = record.getAs<IntegerAttr>("after_path");
              auto found = priorityPaths.find(sourceOp);
              if (!beforePath || !afterPath || found == priorityPaths.end() ||
                  beforePath.getValue().isNegative() ||
                  afterPath.getValue().isNegative() ||
                  beforePath.getValue().getActiveBits() > 32 ||
                  afterPath.getValue().getActiveBits() > 32 ||
                  beforePath.getValue().getZExtValue() >=
                      found->second.size() ||
                  afterPath.getValue().getZExtValue() >= found->second.size()) {
                emitError(getSemanticLocation(root))
                    << "constraint function ordering path metadata is "
                       "malformed";
                return failure();
              }
              beforeIndex = beforePath.getValue().getZExtValue();
              afterIndex = afterPath.getValue().getZExtValue();
              const auto &paths = found->second;
              if (!paths[beforeIndex].argument || paths[afterIndex].argument ||
                  (projectArguments && paths[beforeIndex].call == 0) ||
                  paths[beforeIndex].mask != pairs[pairs.size() - 2] ||
                  paths[afterIndex].mask != pairs.back()) {
                emitError(getSemanticLocation(root))
                    << "constraint function ordering path roles are "
                       "inconsistent";
                return failure();
              }
            }
            edgePaths.emplace_back(beforeIndex, afterIndex);
            edgeProjections.push_back(static_cast<bool>(projectArguments));
            continue;
          }
          if (!edgeSources.empty()) {
            emitError(getSemanticLocation(root))
                << "constraint function ordering mixes source records and "
                   "masks";
            return failure();
          }
          auto integer = dyn_cast<IntegerAttr>(value);
          if (!integer ||
              integer.getValue().getActiveBits() > assignmentWidth) {
            emitError(getSemanticLocation(root))
                << "constraint function ordering metadata is malformed";
            return failure();
          }
          pairs.push_back(integer.getValue().zextOrTrunc(assignmentWidth));
        }
      } else {
        emitError(getSemanticLocation(root))
            << "constraint function ordering metadata is malformed";
        return failure();
      }
      if (pairs.size() % 2 != 0) {
        emitError(getSemanticLocation(root))
            << "constraint function ordering metadata is malformed";
        return failure();
      }
      for (size_t pair = 0; pair != pairs.size(); pair += 2) {
        APInt beforeMask = pairs[pair];
        APInt afterMask = pairs[pair + 1];
        if (beforeMask.isZero() || afterMask.isZero() ||
            !(beforeMask & ~randomAssignmentMask).isZero() ||
            !(afterMask & ~randomAssignmentMask).isZero() ||
            !(beforeMask & afterMask).isZero()) {
          emitError(getSemanticLocation(root))
              << "constraint function ordering metadata is out of range";
          return failure();
        }
        hasSolveBefore = true;
        hasFunctionPriority = true;
        SolveBeforeEdge edge{beforeMask, afterMask, solveConstraintBlock, true,
                             edgeSources.empty() ? nullptr
                                                 : edgeSources[pair / 2]};
        if (!edgePaths.empty()) {
          edge.beforePath = edgePaths[pair / 2].first;
          edge.afterPath = edgePaths[pair / 2].second;
          edge.projectArguments = edgeProjections[pair / 2];
        }
        appendSolveBeforeEdge(edge);
      }
    }
    WalkResult result =
        root->walk([&](semantic::SVSolveBeforeConstraintOp solve) {
          auto solveCountAttr =
              solve->getAttrOfType<IntegerAttr>("solve_count");
          auto afterCountAttr =
              solve->getAttrOfType<IntegerAttr>("after_count");
          SmallVector<Operation *> operands = getChildren(solve);
          if (!solveCountAttr || !afterCountAttr ||
              solveCountAttr.getValue().isNegative() ||
              afterCountAttr.getValue().isNegative() ||
              solveCountAttr.getValue().getActiveBits() > 64 ||
              afterCountAttr.getValue().getActiveBits() > 64) {
            emitError(getSemanticLocation(solve))
                << "solve before has malformed operand counts";
            return WalkResult::interrupt();
          }
          uint64_t solveCount = solveCountAttr.getValue().getZExtValue();
          uint64_t afterCount = afterCountAttr.getValue().getZExtValue();
          hasSolveBefore |= solveCount != 0 && afterCount != 0;
          if (solveCount > operands.size() ||
              afterCount != operands.size() - solveCount) {
            emitError(getSemanticLocation(solve))
                << "solve before has inconsistent operand counts";
            return WalkResult::interrupt();
          }
          SmallVector<APInt> before;
          SmallVector<APInt> after;
          for (auto [operandIndex, operand] : llvm::enumerate(operands)) {
            FailureOr<APInt> property = randomPropertyMask(operand);
            if (failed(property))
              return WalkResult::interrupt();
            (operandIndex < solveCount ? before : after).push_back(*property);
          }
          for (const APInt &lhs : before)
            for (const APInt &rhs : after) {
              if (!(lhs & rhs).isZero()) {
                emitError(getSemanticLocation(solve))
                    << "solve before cannot order a property before itself";
                return WalkResult::interrupt();
              }
              SolveBeforeEdge edge{lhs, rhs, solveConstraintBlock};
              appendSolveBeforeEdge(edge);
            }
          return WalkResult::advance();
        });
    if (result.wasInterrupted())
      return failure();
  }
  // IEEE 1800-2023 18.5.7.1 solves the size of a dynamic array or queue
  // before the constraints on its elements.
  for (auto [index, property] : llvm::enumerate(planned))
    if (property.isContainerElements) {
      hasSolveBefore = true;
      appendSolveBeforeEdge({propertyMasks[property.sizePropertyIndex],
                             propertyMasks[index],
                             TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1});
    }
  // Orders the variables of `orderEdges` into layers, or fails on a cycle.
  auto computeSolveLayers = [&](ArrayRef<SolveBeforeEdge> orderEdges)
      -> std::optional<SmallVector<APInt>> {
    // 18.5.9 defers partially ordered variables to their latest legal layer.
    // Overlapping selected bit paths cannot be sampled independently: keep
    // each transitive overlap class together so an edge to one part of a
    // packed slice cannot move its other bits into an earlier layer.
    SmallVector<APInt> nodes;
    llvm::DenseMap<APInt, unsigned> nodeIds;
    auto addNode = [&](const APInt &mask) {
      auto [found, inserted] = nodeIds.try_emplace(mask, nodes.size());
      if (inserted)
        nodes.push_back(mask);
      return found->second;
    };
    SmallVector<std::pair<unsigned, unsigned>> edges;
    for (const SolveBeforeEdge &edge : orderEdges) {
      unsigned before = addNode(edge.beforeMask);
      unsigned after = addNode(edge.afterMask);
      edges.emplace_back(before, after);
    }

    // Connect overlapping views through one owner per bit. A breadth-first
    // traversal then finds complete overlap classes without pairwise mask
    // comparisons or repeated merging. Work is linear in the lowered masks.
    SmallVector<unsigned> bitOwners(totalWidth, UINT_MAX);
    SmallVector<SmallVector<unsigned>> overlaps(nodes.size());
    for (auto [id, mask] : llvm::enumerate(nodes)) {
      for (unsigned word = 0; word != mask.getNumWords(); ++word) {
        uint64_t bits = mask.getRawData()[word];
        while (bits != 0) {
          unsigned bit = word * 64 + llvm::countr_zero(bits);
          unsigned &owner = bitOwners[bit];
          if (owner == UINT_MAX)
            owner = id;
          else {
            overlaps[id].push_back(owner);
            overlaps[owner].push_back(id);
          }
          bits &= bits - 1;
        }
      }
    }
    SmallVector<unsigned> components(nodes.size(), UINT_MAX);
    SmallVector<APInt> componentMasks;
    SmallVector<unsigned> worklist;
    for (unsigned node = 0; node != nodes.size(); ++node) {
      if (components[node] != UINT_MAX)
        continue;
      unsigned component = componentMasks.size();
      componentMasks.emplace_back(assignmentWidth, 0);
      components[node] = component;
      worklist.clear();
      worklist.push_back(node);
      for (size_t cursor = 0; cursor != worklist.size(); ++cursor) {
        unsigned member = worklist[cursor];
        componentMasks[component] |= nodes[member];
        for (unsigned adjacent : overlaps[member]) {
          if (components[adjacent] != UINT_MAX)
            continue;
          components[adjacent] = component;
          worklist.push_back(adjacent);
        }
      }
    }

    SmallVector<SmallVector<unsigned>> predecessors(componentMasks.size());
    SmallVector<unsigned> successors(componentMasks.size(), 0);
    SmallVector<unsigned> distance(componentMasks.size(), 0);
    for (auto [before, after] : edges) {
      predecessors[components[after]].push_back(components[before]);
      ++successors[components[before]];
    }
    // Peel sinks first so partially ordered fields are deferred to their
    // latest legal layer. Each edge is visited once, including parallel edges
    // from distinct constraint blocks and function-priority records.
    worklist.clear();
    for (unsigned component = 0; component != componentMasks.size();
         ++component)
      if (successors[component] == 0)
        worklist.push_back(component);
    unsigned maxDistance = 0;
    for (size_t cursor = 0; cursor != worklist.size(); ++cursor) {
      unsigned component = worklist[cursor];
      for (unsigned predecessor : predecessors[component]) {
        distance[predecessor] =
            std::max(distance[predecessor], distance[component] + 1);
        maxDistance = std::max(maxDistance, distance[predecessor]);
        if (--successors[predecessor] == 0)
          worklist.push_back(predecessor);
      }
    }
    if (worklist.size() != componentMasks.size())
      return std::nullopt;
    SmallVector<APInt> layers;
    if (!componentMasks.empty()) {
      layers.assign(maxDistance + 1, APInt::getZero(assignmentWidth));
      for (unsigned component = 0; component != componentMasks.size();
           ++component)
        layers[maxDistance - distance[component]] |= componentMasks[component];
    }
    // Unspecified fields join the final ordered group.
    if (!layers.empty()) {
      APInt orderedMask = APInt::getZero(assignmentWidth);
      for (const APInt &layer : layers)
        orderedMask |= layer;
      layers.back() |= randomAssignmentMask & ~orderedMask;
    }
    return layers;
  };
  if (hasSolveBefore) {
    std::optional<SmallVector<APInt>> layers =
        computeSolveLayers(solveBeforeEdges);
    if (!layers) {
      // Classify source atoms in one traversal, only for cyclic graphs.
      // An unrelated guarded call cannot defer an unguarded implicit cycle.
      llvm::SmallPtrSet<Operation *, 16> guardedSources;
      if (hasFunctionPriority)
        for (Operation *root : children) {
          llvm::DenseMap<Operation *, bool> guarded;
          root->walk<WalkOrder::PreOrder>([&](Operation *node) {
            Operation *parent = node->getParentOp();
            bool inGuard = node != root && guarded.lookup(parent);
            if (node != root &&
                isa<semantic::SVConditionalConstraintOp,
                    semantic::SVImplicationConstraintOp>(parent)) {
              auto parts = getChildren(parent);
              inGuard |= !parts.empty() && node != parts.front();
            }
            guarded[node] = inGuard;
            if (inGuard && isa<semantic::SVExpressionConstraintOp,
                               semantic::SVUniquenessConstraintOp,
                               semantic::SVDisableSoftConstraintOp>(node))
              guardedSources.insert(node);
          });
        }
      // IEEE 1800-2023 18.9: randomize() considers only active constraint
      // blocks, so a cycle is an error only when every edge on it is active.
      // Guarded function calls also lose their implicit edges when their
      // constraints are eliminated (18.5.12), even within one block. Defer
      // those edges to the runtime's captured input inventories. Explicit
      // cycles within a block, or among permanently enabled blocks and inline
      // constraints, remain errors here.
      auto fixedModesAttr =
          sim::get<sim::metadata::RandomFixedConstraintModes>(op);
      uint64_t fixedModes =
          fixedModesAttr ? fixedModesAttr.getValue().getZExtValue() : 0;
      SmallVector<SolveBeforeEdge> alwaysActiveEdges;
      llvm::MapVector<uint32_t, SmallVector<SolveBeforeEdge>> blockEdges;
      for (const SolveBeforeEdge &edge : solveBeforeEdges) {
        if (edge.functionPriority &&
            (guardedSources.contains(edge.source) || hasConditionalPaths(edge)))
          continue;
        if (edge.constraintBlock == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
            ((fixedModes >> edge.constraintBlock) & 1) != 0)
          alwaysActiveEdges.push_back(edge);
        else
          blockEdges[edge.constraintBlock].push_back(edge);
      }
      layers = computeSolveLayers(alwaysActiveEdges);
      if (!layers || llvm::any_of(blockEdges, [&](const auto &entry) {
            return !computeSolveLayers(entry.second);
          })) {
        emitError(location) << "solve before ordering contains a cycle";
        return failure();
      }
      modeDependentSolveCycle = true;
    }
    solveBeforeLayerMasks = std::move(*layers);
  }
#ifndef TALOS_ENABLE_Z3
  if (hasFunctionPriority) {
    emitError(location) << "constraint function priority subdivision requires "
                           "compiler Z3 sampling plans";
    return failure();
  }
#endif
  if (hasFunctionPriority && hasRandC) {
    emitError(location)
        << "constraint function priorities with randc require staged cyclic "
           "histories";
    return failure();
  }
  if (hasRuntimeForeachConstraint && canEncodeForeachRows())
    hasRuntimeForeachConstraint = false;
  if (hasRuntimeForeachConstraint && hasSolveBefore) {
    emitError(location)
        << "foreach constraints combined with solve before require dynamic "
           "ordered residual solving";
    return failure();
  }

  for (Operation *root : children)
    root->walk([&](semantic::SVCallExpressionOp call) {
      auto inputs = sim::get<sim::metadata::RandomGuardInputs>(call);
      hasNativeFunctionStages |=
          sim::has<sim::metadata::RandomNativeFunction>(call) && inputs &&
          !inputs.getValue().isZero();
    });
  return success();
}

} // namespace talos::simlowering
