//===- SimulationTypes.cpp - Type verifiers and type interfaces ===//
//
// Verifiers for the simulation dialect types and the field/binding attributes
// that describe them, plus the destructurable type interface implementations.
//
//===----------------------------------------------------------------------===//

#include "SimulationVerifiers.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::sim {

uint64_t getStableStorageTypeID(Type type, uint32_t descriptorFlags) {
  uint64_t hash;
  if (auto mailbox = dyn_cast<MailboxType>(type);
      mailbox && mailbox.getSpecialization()) {
    constexpr StringLiteral domain = "talos.mailbox.handle";
    hash = talos_stable_hash(domain.data(), domain.size());
    hash =
        talos_stable_hash_append_uint_le(hash, mailbox.getSpecialization(), 8);
  } else {
    std::string spelling;
    llvm::raw_string_ostream stream(spelling);
    type.print(stream);
    stream.flush();
    hash = talos_stable_hash(spelling.data(), spelling.size());
  }
  // Keep the established IDs for ordinary type descriptors, but distinguish
  // context-dependent ABI flags such as signed wildcard keys. Type spellings
  // cannot contain NUL, so the sentinel keeps this suffix unambiguous.
  if (descriptorFlags != 0) {
    hash = talos_stable_hash_append_byte(hash, 0);
    hash = talos_stable_hash_append_uint_le(hash, descriptorFlags, 4);
  }
  return hash ? hash : 1;
}

uint64_t MailboxType::getMessageTypeID() const {
  if (!getSpecialization())
    return getStableStorageTypeID(getElementType());
  constexpr StringLiteral domain = "talos.mailbox.message";
  uint64_t hash = talos_stable_hash(domain.data(), domain.size());
  hash = talos_stable_hash_append_uint_le(hash, getSpecialization(), 8);
  return hash ? hash : 1;
}

bool isNormalizedValueType(Type type) {
  if (auto integer = dyn_cast<IntegerType>(type))
    return integer.isSignless();
  return isa<FloatType>(type) ||
         isa<LogicType, EventType, DPIOpenArrayType>(type) ||
         isa<CovergroupHandleType, VirtualInterfaceType, ChandleType,
             ProcessType>(type) ||
         isManagedHandleType(type) || isAggregateType(type);
}

bool haveCompatibleArgumentRefLayout(Type lhs, Type rhs) {
  if (lhs == rhs)
    return true;
  if (!lhs || !rhs)
    return false;
  std::optional<unsigned> lhsWidth = getPackedWidth(lhs);
  std::optional<unsigned> rhsWidth = getPackedWidth(rhs);
  if (!lhsWidth || lhsWidth != rhsWidth)
    return false;
  Type lhsScalar = getPackedScalarType(lhs);
  Type rhsScalar = getPackedScalarType(rhs);
  return lhsScalar && rhsScalar &&
         isa<LogicType>(lhsScalar) == isa<LogicType>(rhsScalar);
}

LogicalResult
DynamicArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                         Type elementType) {
  if (!isNormalizedValueType(elementType))
    return emitError() << "element must be a normalized simulation value";
  return success();
}

LogicalResult
QueueType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                  Type elementType, uint32_t) {
  // Recursive production frames use a queue to hold each ref formal's alias.
  if (!isa<ArgumentRefType>(elementType) && !isNormalizedValueType(elementType))
    return emitError() << "element must be a normalized simulation value";
  return success();
}

LogicalResult
MailboxType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                    Type elementType, uint64_t specialization) {
  if (!isNormalizedValueType(elementType))
    return emitError() << "element must be a normalized simulation value";
  return success();
}

LogicalResult
AssocArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                       Type keyType, Type elementType, bool signedKey,
                       bool wildcardIndex) {
  if (!isNormalizedValueType(elementType))
    return emitError() << "element must be a normalized simulation value";
  if (wildcardIndex) {
    if (!isa<BoxType>(keyType) || signedKey)
      return emitError()
             << "wildcard associative-array index must use an unsigned box "
                "key";
    return success();
  }
  bool supportedKey = isa<StringType, ClassHandleType, ProcessType>(keyType);
  bool integralKey = isa<IntegerType, LogicType>(keyType);
  if (auto integer = dyn_cast<IntegerType>(keyType))
    supportedKey = integer.isSignless() && integer.getWidth() != 0;
  if (auto logic = dyn_cast<LogicType>(keyType))
    supportedKey = logic.getWidth() != 0;
  // IEEE 1800-2023 7.8.5: any other index type with an equality operator, such
  // as an unpacked structure or a dynamically sized array, indexes by value.
  bool elementKey = !supportedKey && !integralKey &&
                    isNormalizedValueType(keyType) &&
                    getElementDescriptor(keyType) && getAssocKeyPlan(keyType);
  if (!supportedKey && !elementKey)
    return emitError()
           << "key must be a string, class handle, process, normalized "
              "integral type, or another type with an equality operator";
  if (isa<StringType, ClassHandleType, ProcessType>(keyType) && signedKey)
    return emitError() << "string, class, or process key cannot be signed";
  if (elementKey && signedKey)
    return emitError() << "only an integral key can be signed";
  return success();
}

LogicalResult
ReferencePathType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                          Type elementType) {
  if (!isNormalizedValueType(elementType))
    return emitError() << "element must be a normalized simulation value";
  return success();
}

LogicalResult
FrozenConstantAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                           Type type, Attribute value, bool) {
  if (!type)
    return emitError() << "frozen constant type must not be null";
  if (!value)
    return emitError() << "frozen constant payload must not be null";
  if (isa<StringType>(type)) {
    if (!isa<StringAttr>(value))
      return emitError()
             << "string frozen constant requires a string attribute payload";
    return success();
  }
  if (isa<EventType, ClassHandleType>(type)) {
    if (!isa<UnitAttr>(value))
      return emitError() << (isa<EventType>(type) ? "event" : "class")
                         << " frozen constant requires a unit payload";
    return success();
  }
  if (Type element = getContainerElement(type)) {
    auto items = dyn_cast<ArrayAttr>(value);
    if (!items)
      return emitError() << "container constant requires an array payload";
    auto map = dyn_cast<AssocArrayType>(type);
    for (auto [index, item] : llvm::enumerate(items)) {
      bool key = map && index % 2 == 0 && index + 1 < items.size();
      auto child = dyn_cast<FrozenConstantAttr>(item);
      if (!child || child.getType() != (key ? map.getKeyType() : element))
        return emitError() << "container constant item has the wrong type";
    }
    return success();
  }
  if (isa<FloatType>(type)) {
    auto floating = dyn_cast<FloatAttr>(value);
    if (!floating || floating.getType() != type)
      return emitError()
             << "floating frozen constant requires a matching payload";
    return success();
  }
  if (auto array = dyn_cast<UnpackedArrayType>(type)) {
    auto elements = dyn_cast<ArrayAttr>(value);
    unsigned count = getAggregateNumElements(array);
    if (!elements || elements.size() != count)
      return emitError()
             << "fixed unpacked-array frozen constant requires exactly "
             << count << " element payloads";
    for (Attribute elementAttr : elements) {
      auto element = dyn_cast<FrozenConstantAttr>(elementAttr);
      if (!element || element.getType() != array.getElementType())
        return emitError()
               << "fixed unpacked-array frozen constant requires matching "
                  "typed element payloads";
    }
    return success();
  }
  if (auto record = dyn_cast<UnpackedStructType>(type)) {
    auto members = dyn_cast<ArrayAttr>(value);
    ArrayAttr fields = record.getFields();
    if (!members || members.size() != fields.size())
      return emitError() << "unpacked-struct frozen constant requires exactly "
                         << fields.size() << " member payloads";
    for (auto [memberAttr, fieldAttr] : llvm::zip(members, fields)) {
      auto member = dyn_cast<FrozenConstantAttr>(memberAttr);
      if (!member || member.getType() != cast<FieldAttr>(fieldAttr).getType())
        return emitError() << "unpacked-struct frozen constant requires "
                              "matching typed member payloads";
    }
    return success();
  }

  Type scalar = getPackedScalarType(type);
  if (!scalar)
    return emitError() << "frozen constant type must be a string, an event, "
                          "floating, a fixed unpacked array or struct, or a "
                          "fixed packed value, got "
                       << type;
  std::optional<unsigned> width = getPackedWidth(scalar);
  auto planes = dyn_cast<ArrayAttr>(value);
  if (!width || !planes || planes.size() != 2)
    return emitError() << "packed frozen constant requires exactly two integer "
                          "planes matching its scalar width";
  auto valuePlane = dyn_cast<IntegerAttr>(planes[0]);
  auto unknownPlane = dyn_cast<IntegerAttr>(planes[1]);
  if (!valuePlane || !unknownPlane ||
      valuePlane.getValue().getBitWidth() != *width ||
      unknownPlane.getValue().getBitWidth() != *width ||
      !valuePlane.getType().isSignlessInteger(*width) ||
      !unknownPlane.getType().isSignlessInteger(*width))
    return emitError() << "packed frozen constant planes must be signless i"
                       << *width << " integer attributes";
  if (isa<IntegerType>(scalar) && !unknownPlane.getValue().isZero())
    return emitError()
           << "two-state frozen constant must have a zero unknown plane";
  return success();
}

LogicalResult
ArgumentBindingAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                            StringAttr path, uint64_t, UnitArgumentKind kind,
                            bool copyOut, IntegerAttr lvalueNode, bool copyIn,
                            FlatSymbolRefAttr vpiLocal) {
  if (!path || path.getValue().empty())
    return emitError() << "argument binding path must not be empty";
  if (vpiLocal && kind != UnitArgumentKind::FormalLocal)
    return emitError() << "VPI local binding requires an owned value formal";
  if (!copyIn && kind != UnitArgumentKind::FormalLocal)
    return emitError()
           << "skipping copy-in is valid only for a formal-local argument "
              "binding";
  if (copyOut && kind != UnitArgumentKind::FormalLocal)
    return emitError()
           << "copy-out is valid only for a formal-local argument binding";
  if (lvalueNode && kind != UnitArgumentKind::LValueOnly)
    return emitError()
           << "lvalue node ID is valid only for an lvalue-only binding";
  if (lvalueNode && (lvalueNode.getValue().isNegative() ||
                     lvalueNode.getValue().getActiveBits() > 64))
    return emitError() << "lvalue node ID must be an unsigned 64-bit value";
  return success();
}

LogicalResult DescriptorBindingAttr::verify(
    llvm::function_ref<InFlightDiagnostic()> emitError, StringAttr path,
    uint64_t, Type type) {
  if (!path || path.getValue().empty())
    return emitError() << "descriptor binding path must not be empty";
  auto reference = dyn_cast_or_null<RefType>(type);
  if (!reference || !isNormalizedValueType(reference.getElementType()))
    return emitError() << "descriptor binding type must reference a normalized "
                          "simulation value";
  return success();
}

LogicalResult
DriverBindingAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                          uint64_t, Type type, uint64_t) {
  if (!isa_and_nonnull<DriverType>(type))
    return emitError() << "driver binding requires a net driver type";
  return success();
}

LogicalResult
LocalBindingAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                         StringAttr path, Type type, bool automatic,
                         bool patternVariable, bool, FlatSymbolRefAttr) {
  if (!path || path.getValue().empty())
    return emitError() << "local binding path must not be empty";
  if (!type || !isNormalizedValueType(type))
    return emitError()
           << "local binding type must be a normalized simulation value";
  if (patternVariable && !automatic)
    return emitError() << "pattern-variable binding must be automatic";
  return success();
}

LogicalResult
ConstantBindingAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                            StringAttr path, FrozenConstantAttr value) {
  if (!path || path.getValue().empty())
    return emitError() << "constant binding path must not be empty";
  if (!value)
    return emitError() << "constant binding value must not be null";
  return success();
}

StringRef getUnitBindingPath(Attribute binding) {
  if (auto argument = dyn_cast<ArgumentBindingAttr>(binding))
    return argument.getPath().getValue();
  if (auto descriptor = dyn_cast<DescriptorBindingAttr>(binding))
    return descriptor.getPath().getValue();
  if (auto local = dyn_cast<LocalBindingAttr>(binding))
    return local.getPath().getValue();
  if (auto constant = dyn_cast<ConstantBindingAttr>(binding))
    return constant.getPath().getValue();
  return {};
}

FailureOr<Value> materializeFrozenConstant(OpBuilder &builder,
                                           Location location,
                                           FrozenConstantAttr constant) {
  if (!constant)
    return failure();
  Type type = constant.getType();
  if (isa<StringType>(type)) {
    auto value = dyn_cast<StringAttr>(constant.getValue());
    if (!value)
      return failure();
    return SimStringLiteralOp::create(builder, location, type, value)
        .getResult();
  }
  if (isa<ClassHandleType>(type))
    return SimClassNullOp::create(builder, location, type).getResult();
  if (Type element = getContainerElement(type)) {
    auto descriptor = getElementDescriptor(element);
    if (!descriptor)
      return failure();
    auto offsets = builder.getDenseI64ArrayAttr(descriptor->traceOffsets);
    auto kinds = builder.getDenseI32ArrayAttr(descriptor->traceKinds);
    auto items = cast<ArrayAttr>(constant.getValue());
    auto materialize = [&](size_t index) {
      return materializeFrozenConstant(builder, location,
                                       cast<FrozenConstantAttr>(items[index]));
    };
    if (auto map = dyn_cast<AssocArrayType>(type)) {
      auto key = getAssocKeyLayout(map);
      if (!key)
        return failure();
      Value result = SimAssocCreateOp::create(
          builder, location, type, descriptor->typeID, descriptor->kind,
          descriptor->flags, descriptor->valueSize, descriptor->alignment,
          descriptor->bitWidth, offsets, kinds, key->kind, key->width);
      for (size_t index = 0; index < items.size(); index += 2) {
        auto first = materialize(index);
        if (failed(first))
          return failure();
        if (index + 1 == items.size()) {
          SimAssocSetDefaultOp::create(builder, location, result, *first);
          break;
        }
        auto second = materialize(index + 1);
        if (failed(second))
          return failure();
        SimAssocWriteOp::create(builder, location, result, *first, *second);
      }
      return result;
    }
    auto queue = dyn_cast<QueueType>(type);
    Value size = arith::ConstantIntOp::create(builder, location,
                                              queue ? 0 : items.size(), 64);
    Value result = SimContainerCreateOp::create(
        builder, location, type, size, descriptor->typeID, descriptor->kind,
        descriptor->flags, descriptor->valueSize, descriptor->alignment,
        descriptor->bitWidth, offsets, kinds,
        queue ? ContainerKind::Queue : ContainerKind::DynamicArray,
        queue ? (queue.getBound() ? queue.getBound() : UINT64_MAX) : 0);
    for (size_t index = 0; index < items.size(); ++index) {
      auto value = materialize(index);
      if (failed(value))
        return failure();
      Value at = arith::ConstantIntOp::create(builder, location, index, 64);
      SimContainerWriteOp::create(builder, location, result, at, *value);
    }
    return result;
  }
  if (isa<EventType>(type)) {
    if (!isa<UnitAttr>(constant.getValue()))
      return failure();
    return SimEventNullOp::create(builder, location, type).getResult();
  }
  if (isa<FloatType>(type)) {
    auto value = dyn_cast<FloatAttr>(constant.getValue());
    if (!value)
      return failure();
    return arith::ConstantOp::create(builder, location, type, value)
        .getResult();
  }
  if (auto array = dyn_cast<UnpackedArrayType>(type)) {
    auto elements = dyn_cast<ArrayAttr>(constant.getValue());
    unsigned count = getAggregateNumElements(array);
    if (!elements || elements.size() != count)
      return failure();
    SmallVector<Value> values;
    values.reserve(count);
    for (Attribute elementAttr : elements) {
      auto element = dyn_cast<FrozenConstantAttr>(elementAttr);
      if (!element || element.getType() != array.getElementType())
        return failure();
      FailureOr<Value> value =
          materializeFrozenConstant(builder, location, element);
      if (failed(value))
        return failure();
      values.push_back(*value);
    }
    return SimAggregateConstructOp::create(builder, location, type, values)
        .getResult();
  }
  if (auto record = dyn_cast<UnpackedStructType>(type)) {
    auto members = dyn_cast<ArrayAttr>(constant.getValue());
    if (!members || members.size() != record.getFields().size())
      return failure();
    SmallVector<Value> values;
    values.reserve(members.size());
    for (Attribute memberAttr : members) {
      FailureOr<Value> value = materializeFrozenConstant(
          builder, location, dyn_cast<FrozenConstantAttr>(memberAttr));
      if (failed(value))
        return failure();
      values.push_back(*value);
    }
    return SimAggregateConstructOp::create(builder, location, type, values)
        .getResult();
  }

  Type scalar = getPackedScalarType(type);
  auto planes = dyn_cast<ArrayAttr>(constant.getValue());
  if (!scalar || !planes || planes.size() != 2)
    return failure();
  auto valuePlane = dyn_cast<IntegerAttr>(planes[0]);
  auto unknownPlane = dyn_cast<IntegerAttr>(planes[1]);
  if (!valuePlane || !unknownPlane)
    return failure();

  Value value;
  if (auto integer = dyn_cast<IntegerType>(scalar))
    value = arith::ConstantOp::create(builder, location, integer, valuePlane);
  else if (isa<LogicType>(scalar))
    value = SimLogicConstantOp::create(builder, location, scalar, valuePlane,
                                       unknownPlane);
  else
    return failure();
  if (type != scalar)
    value = SimPackedUnflattenOp::create(builder, location, type, value);
  return value;
}

bool hasKnownZero(Type type) {
  if (Type scalar = getPackedScalarType(type))
    return isa<IntegerType, LogicType>(scalar);
  if (auto array = dyn_cast<UnpackedArrayType>(type))
    return hasKnownZero(array.getElementType());
  if (!isa<UnpackedStructType>(type))
    return false;
  for (unsigned index = 0; index != getAggregateNumElements(type); ++index)
    if (!hasKnownZero(getAggregateElementType(type, index)))
      return false;
  return true;
}

FailureOr<Value> materializeKnownZero(OpBuilder &builder, Location location,
                                      Type type) {
  if (Type scalar = getPackedScalarType(type)) {
    Value value;
    if (auto integer = dyn_cast<IntegerType>(scalar))
      value = arith::ConstantOp::create(builder, location, integer,
                                        builder.getZeroAttr(integer));
    else if (auto logic = dyn_cast<LogicType>(scalar)) {
      auto zero =
          builder.getIntegerAttr(builder.getIntegerType(logic.getWidth()), 0);
      value = SimLogicConstantOp::create(builder, location, logic, zero, zero);
    } else
      return failure();
    if (type != scalar)
      value = SimPackedUnflattenOp::create(builder, location, type, value);
    return value;
  }
  if (auto array = dyn_cast<UnpackedArrayType>(type)) {
    FailureOr<Value> element =
        materializeKnownZero(builder, location, array.getElementType());
    if (failed(element))
      return failure();
    return SimAggregateSplatOp::create(builder, location, type, *element)
        .getResult();
  }
  if (isa<UnpackedStructType>(type)) {
    SmallVector<Value> fields;
    for (unsigned index = 0; index != getAggregateNumElements(type); ++index) {
      FailureOr<Value> field = materializeKnownZero(
          builder, location, getAggregateElementType(type, index));
      if (failed(field))
        return failure();
      fields.push_back(*field);
    }
    return SimAggregateConstructOp::create(builder, location, type, fields)
        .getResult();
  }
  return failure();
}

LogicalResult verifyNormalizedIndex(Operation *op, Type type) {
  if (isa<LogicType>(type))
    return success();
  auto integer = dyn_cast<IntegerType>(type);
  if (!integer)
    return op->emitOpError(
        "index must be a signless builtin integer or four-state logic");
  if (!integer.isSignless())
    return op->emitOpError("builtin integer index must be signless");
  return success();
}

LogicalResult verifyMatchingStateDomain(Operation *op, Type input,
                                        Type result) {
  Type inputScalar = getPackedScalarType(input);
  Type resultScalar = getPackedScalarType(result);
  if (!inputScalar || !resultScalar ||
      isa<LogicType>(inputScalar) != isa<LogicType>(resultScalar))
    return op->emitOpError(
        "input and result element types must use the same state domain");
  return success();
}

LogicalResult
verifyElementType(llvm::function_ref<InFlightDiagnostic()> emitError,
                  Type elementType) {
  if (auto integer = dyn_cast<IntegerType>(elementType);
      integer && !integer.isSignless())
    return emitError() << "builtin integer element types must be signless";
  if (!isNormalizedValueType(elementType))
    return emitError() << "element type must be a normalized scalar or fixed "
                          "aggregate, got "
                       << elementType;
  return success();
}

LogicalResult
FieldAttr::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                  StringAttr name, Type type, uint32_t, uint64_t,
                  Attribute initializer) {
  if (!name || name.getValue().empty())
    return emitError() << "aggregate field name must not be empty";
  if (!type)
    return emitError() << "aggregate field type must not be null";
  if (initializer) {
    auto constant = dyn_cast<FrozenConstantAttr>(initializer);
    if (!constant || constant.getType() != type)
      return emitError() << "aggregate field initializer must be a frozen "
                            "constant of the field type";
  }
  return success();
}

static std::optional<uint64_t> getInclusiveRangeWidth(int64_t left,
                                                      int64_t right) {
  uint64_t distance =
      left >= right
          ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
          : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
  if (distance == std::numeric_limits<uint64_t>::max())
    return std::nullopt;
  return distance + 1;
}

static LogicalResult
verifyArrayType(llvm::function_ref<InFlightDiagnostic()> emitError,
                Type elementType, int64_t left, int64_t right, bool packed) {
  std::optional<uint64_t> width = getInclusiveRangeWidth(left, right);
  if (!width || *width > std::numeric_limits<unsigned>::max())
    return emitError() << "fixed array range is too large";
  if (failed(verifyElementType(emitError, elementType)))
    return failure();
  if (packed && isa<FloatType>(elementType))
    return emitError() << "real-valued aggregate elements are not supported";
  if (packed) {
    std::optional<unsigned> elementWidth = getPackedWidth(elementType);
    if (!elementWidth)
      return emitError() << "packed array element must be packed, got "
                         << elementType;
    if (*width > std::numeric_limits<unsigned>::max() / *elementWidth)
      return emitError() << "packed array width exceeds the supported limit";
  }
  return success();
}

LogicalResult
PackedArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        Type elementType, int64_t left, int64_t right) {
  return verifyArrayType(emitError, elementType, left, right, true);
}

LogicalResult
UnpackedArrayType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                          Type elementType, int64_t left, int64_t right,
                          Attribute layout) {
  if (layout) {
    auto storage = dyn_cast<StorageLayoutAttr>(layout);
    if (!storage || !storage.getStride() || !storage.getOffsets().empty())
      return emitError() << "array requires an array storage layout";
    uint64_t count = left >= right ? uint64_t(left) - uint64_t(right) + 1
                                   : uint64_t(right) - uint64_t(left) + 1;
    auto span = getSimulationStorageBitWidth(elementType);
    if (!count || !span || *span > storage.getStride() * 8 ||
        storage.getSize() / storage.getStride() != count ||
        storage.getSize() % storage.getStride())
      return emitError()
             << "array storage layout does not contain its elements";
  }
  return verifyArrayType(emitError, elementType, left, right, false);
}

static LogicalResult
verifyRecordType(llvm::function_ref<InFlightDiagnostic()> emitError,
                 ArrayAttr fields, bool packed, bool isUnion, bool isTagged,
                 uint32_t tagBits) {
  if (!fields || fields.empty())
    return emitError() << "aggregate requires at least one field";
  if (!packed && tagBits != 0)
    return emitError() << "unpacked union cannot reserve packed tag bits";
  if (!isTagged && tagBits != 0)
    return emitError() << "only a tagged union can reserve tag bits";
  llvm::SmallDenseSet<StringRef, 8> names;
  SmallVector<std::pair<uint64_t, uint64_t>> intervals;
  for (auto [ordinal, attribute] : llvm::enumerate(fields)) {
    auto field = dyn_cast<FieldAttr>(attribute);
    if (!field)
      return emitError() << "aggregate fields must use #simulation.field";
    if (field.getOrdinal() != ordinal)
      return emitError()
             << "aggregate field ordinals must be dense and ordered";
    if (!names.insert(field.getName().getValue()).second)
      return emitError() << "aggregate field names must be unique";
    if (failed(verifyElementType(emitError, field.getType())))
      return failure();
    if (packed && isa<FloatType>(field.getType()))
      return emitError() << "real-valued aggregate fields are not supported";
    // IEEE 1800-2023 7.2.2: only unpacked structs declare member defaults.
    if (field.getInitializer() && (packed || isUnion))
      return emitError() << "only an unpacked struct field can have an "
                            "initializer";
    if (!packed) {
      if (field.getPackedOffset() != 0)
        return emitError() << "unpacked aggregate field has a packed offset";
      continue;
    }
    std::optional<unsigned> width = getPackedWidth(field.getType());
    if (!width)
      return emitError() << "packed aggregate field must be packed, got "
                         << field.getType();
    if (field.getPackedOffset() > std::numeric_limits<uint64_t>::max() - *width)
      return emitError() << "packed aggregate field range overflows uint64_t";
    if (field.getPackedOffset() + *width > std::numeric_limits<unsigned>::max())
      return emitError()
             << "packed aggregate width exceeds the supported limit";
    intervals.push_back(
        {field.getPackedOffset(), field.getPackedOffset() + *width});
  }
  if (packed && !isUnion) {
    llvm::sort(intervals);
    if (intervals.front().first != 0)
      return emitError() << "packed struct fields must cover bit zero";
    for (auto [previous, current] :
         llvm::zip(intervals, llvm::drop_begin(intervals)))
      if (previous.second > current.first)
        return emitError() << "packed struct fields overlap";
      else if (previous.second < current.first)
        return emitError() << "packed struct fields must be contiguous";
  }
  if (packed && isUnion) {
    for (auto interval : intervals)
      if (interval.first != 0)
        return emitError() << "packed union fields must start at bit zero";
    if (!isTagged) {
      uint64_t width = intervals.front().second;
      for (auto interval : llvm::drop_begin(intervals))
        if (interval.second != width)
          return emitError()
                 << "untagged packed union fields must have equal widths";
    }
    uint32_t expectedTagBits = static_cast<uint32_t>(
        llvm::bit_width(static_cast<uint64_t>(fields.size() - 1)));
    if (isTagged && tagBits != expectedTagBits)
      return emitError() << "packed tagged union requires " << expectedTagBits
                         << " tag bits";
    uint64_t payloadWidth = 0;
    for (auto interval : intervals)
      payloadWidth = std::max(payloadWidth, interval.second);
    if (tagBits > std::numeric_limits<unsigned>::max() - payloadWidth)
      return emitError()
             << "packed tagged union width exceeds the supported limit";
  }
  return success();
}

LogicalResult
PackedStructType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                         ArrayAttr fields) {
  return verifyRecordType(emitError, fields, true, false, false, 0);
}

LogicalResult
UnpackedStructType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                           ArrayAttr fields, Attribute layout) {
  if (layout) {
    auto storage = dyn_cast<StorageLayoutAttr>(layout);
    if (!storage || storage.getStride() ||
        static_cast<size_t>(storage.getOffsets().size()) != fields.size())
      return emitError() << "struct requires a record storage layout";
    uint64_t end = 0;
    for (auto [fieldAttr, offset] :
         llvm::zip(fields, storage.getOffsets().asArrayRef())) {
      auto field = dyn_cast<FieldAttr>(fieldAttr);
      auto span =
          field ? getSimulationStorageBitWidth(field.getType()) : std::nullopt;
      if (!span || offset < 0 || uint64_t(offset) * 8 < end ||
          uint64_t(offset) > storage.getSize() ||
          *span > (storage.getSize() - offset) * 8)
        return emitError()
               << "struct storage layout overlaps or truncates a field";
      end = uint64_t(offset) * 8 + *span;
    }
  }
  return verifyRecordType(emitError, fields, false, false, false, 0);
}

LogicalResult
PackedUnionType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        ArrayAttr fields, bool isTagged, uint32_t tagBits) {
  return verifyRecordType(emitError, fields, true, true, isTagged, tagBits);
}

LogicalResult
UnpackedUnionType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                          ArrayAttr fields, bool isTagged, uint32_t tagBits) {
  return verifyRecordType(emitError, fields, false, true, isTagged, tagBits);
}

IntegerAttr getSubelementIndexAttr(MLIRContext *context, unsigned index) {
  return IntegerAttr::get(IntegerType::get(context, 32), index);
}

static std::optional<DenseMap<Attribute, Type>>
getSubelementIndexMap(Type type, bool limitArray) {
  unsigned count = getAggregateNumElements(type);
  if (limitArray && count > 64)
    return std::nullopt;
  // IEEE 1800-2023 7.2.1: a packed structure with any four-state member is a
  // four-state vector as a whole, so two-state member bits can hold X or Z
  // until read through that member. Splitting it into slots of its declared
  // member types would discard those unknown bits.
  if (auto structure = dyn_cast<PackedStructType>(type);
      structure && containsFourStateLeaf(structure)) {
    for (unsigned index = 0; index < count; ++index)
      if (!containsFourStateLeaf(getAggregateElementType(structure, index)))
        return std::nullopt;
  }
  DenseMap<Attribute, Type> elements;
  for (unsigned index = 0; index < count; ++index)
    elements.insert({getSubelementIndexAttr(type.getContext(), index),
                     getAggregateElementType(type, index)});
  return elements;
}

static Type getTypeAtSubelementIndex(Type type, Attribute index) {
  auto integer = dyn_cast<IntegerAttr>(index);
  if (!integer || !integer.getType().isInteger(32) ||
      integer.getValue().isNegative() ||
      integer.getValue().getActiveBits() > 32)
    return {};
  return getAggregateElementType(type, static_cast<unsigned>(integer.getInt()));
}

#define TALOS_DEFINE_ARRAY_DESTRUCTURABLE(TypeName)                            \
  std::optional<DenseMap<Attribute, Type>> TypeName::getSubelementIndexMap()   \
      const {                                                                  \
    return ::talos::sim::getSubelementIndexMap(*this, true);                   \
  }                                                                            \
  Type TypeName::getTypeAtIndex(Attribute index) const {                       \
    return getTypeAtSubelementIndex(*this, index);                             \
  }

#define TALOS_DEFINE_RECORD_DESTRUCTURABLE(TypeName)                           \
  std::optional<DenseMap<Attribute, Type>> TypeName::getSubelementIndexMap()   \
      const {                                                                  \
    return ::talos::sim::getSubelementIndexMap(*this, false);                  \
  }                                                                            \
  Type TypeName::getTypeAtIndex(Attribute index) const {                       \
    return getTypeAtSubelementIndex(*this, index);                             \
  }

TALOS_DEFINE_ARRAY_DESTRUCTURABLE(PackedArrayType)
TALOS_DEFINE_ARRAY_DESTRUCTURABLE(UnpackedArrayType)
TALOS_DEFINE_RECORD_DESTRUCTURABLE(PackedStructType)
TALOS_DEFINE_RECORD_DESTRUCTURABLE(UnpackedStructType)
TALOS_DEFINE_RECORD_DESTRUCTURABLE(PackedUnionType)
TALOS_DEFINE_RECORD_DESTRUCTURABLE(UnpackedUnionType)

#undef TALOS_DEFINE_ARRAY_DESTRUCTURABLE
#undef TALOS_DEFINE_RECORD_DESTRUCTURABLE

LogicalResult
LogicType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                  unsigned width) {
  if (width == 0)
    return emitError() << "logic width must be greater than zero";
  return success();
}

LogicalResult
RefType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                Type elementType) {
  return verifyElementType(emitError, elementType);
}

LogicalResult
NetType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                Type elementType) {
  return verifyElementType(emitError, elementType);
}

LogicalResult
DriverType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                   Type elementType) {
  return verifyElementType(emitError, elementType);
}

LogicalResult
ClassHandleType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        SymbolRefAttr className) {
  if (!className || className.getRootReference().empty())
    return emitError() << "class handle requires a class symbol";
  return success();
}

LogicalResult
CovergroupHandleType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                             SymbolRefAttr covergroupName) {
  if (!covergroupName || covergroupName.getRootReference().empty())
    return emitError() << "covergroup handle requires a declaration symbol";
  return success();
}

LogicalResult
VirtualInterfaceType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                             StringAttr interfaceName, StringAttr modport) {
  if (!interfaceName || interfaceName.empty())
    return emitError() << "virtual interface requires an interface identity";
  if (!modport)
    return emitError() << "virtual interface requires a modport string";
  return success();
}

LogicalResult
ManagedRefType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                       Type elementType, SymbolRefAttr ownerClass) {
  if (!ownerClass || ownerClass.getRootReference().empty())
    return emitError() << "managed reference requires an owner class";
  if (!isNormalizedValueType(elementType))
    return emitError()
           << "managed reference element must be a normalized value";
  return success();
}

LogicalResult
ArgumentRefType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                        Type elementType) {
  return verifyElementType(emitError, elementType);
}

LogicalResult
ObserverType::verify(llvm::function_ref<InFlightDiagnostic()> emitError,
                     Type resultType) {
  if (!getSimulationStorageBitWidth(resultType))
    return emitError() << "observer result must have fixed executable storage";
  if (auto integer = dyn_cast<IntegerType>(resultType);
      integer && (!integer.isSignless() || integer.getWidth() == 0))
    return emitError()
           << "observer integer result must be nonempty and signless";
  return success();
}

std::optional<uint64_t> getPackedMemberOffset(Type type,
                                              ArrayRef<int64_t> path) {
  uint64_t low = 0;
  for (int64_t index : path) {
    if (auto packed = dyn_cast<PackedUnionType>(type);
        packed && packed.getIsTagged())
      return std::nullopt;
    if (index < 0 ||
        static_cast<uint64_t>(index) > std::numeric_limits<unsigned>::max())
      return std::nullopt;
    auto child = getAggregateProvenanceSubelement(type, index);
    if (!child || child->first > std::numeric_limits<uint64_t>::max() - low)
      return std::nullopt;
    low += child->first;
    type = getAggregateElementType(type, index);
  }
  return low;
}

std::optional<unsigned> getSimulationStorageBitWidth(Type type) {
  if (isSimulationHandleType(type) || isManagedHandleType(type))
    return simulationHandleBitWidth;
  if (std::optional<unsigned> packed = getPackedWidth(type))
    return packed;
  std::optional<uint64_t> span = getElementStorageSpan(type);
  if (!span || *span == 0 || *span > std::numeric_limits<unsigned>::max())
    return std::nullopt;
  return static_cast<unsigned>(*span);
}

LogicalResult verifyNonnegative(Operation *op, IntegerAttr attr,
                                StringRef name) {
  if (attr.getValue().isNegative())
    return op->emitOpError() << name << " must be nonnegative";
  return success();
}

LogicalResult verifyPositive(Operation *op, IntegerAttr attr, StringRef name) {
  if (!attr.getValue().isStrictlyPositive())
    return op->emitOpError() << name << " must be positive";
  return success();
}

std::optional<CaptureKind> getCaptureKind(DictionaryAttr attrs) {
  if (!attrs)
    return std::nullopt;
  auto value = dyn_cast_or_null<CaptureKindAttr>(
      attrs.get(sim::metadata::CaptureKind::getNameStr()));
  if (!value)
    return std::nullopt;
  return value.getValue();
}

} // namespace talos::sim
