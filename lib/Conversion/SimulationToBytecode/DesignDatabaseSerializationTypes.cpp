//===- DesignDatabaseSerializationTypes.cpp - Reflection types ------------===//
//
// Interning physical and semantic types, and the value layouts that pair
// source semantics with storage.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "BytecodeSerialization.h"

#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

bool DesignDatabaseSerializer::isScalarType(Type type) {
  return isa<IntegerType, sim::LogicType>(type);
}

SmallVector<Type> DesignDatabaseSerializer::physicalChildren(Type type) {
  SmallVector<Type> children;
  ArrayAttr fields;
  if (auto array = dyn_cast<sim::PackedArrayType>(type))
    children.push_back(array.getElementType());
  else if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    children.push_back(array.getElementType());
  else if (auto value = dyn_cast<sim::PackedStructType>(type))
    fields = value.getFields();
  else if (auto value = dyn_cast<sim::UnpackedStructType>(type))
    fields = value.getFields();
  else if (auto value = dyn_cast<sim::PackedUnionType>(type))
    fields = value.getFields();
  else if (auto value = dyn_cast<sim::UnpackedUnionType>(type))
    fields = value.getFields();
  if (fields)
    for (Attribute field : fields)
      if (auto attribute = dyn_cast<sim::FieldAttr>(field))
        children.push_back(attribute.getType());
  return children;
}

Attribute
DesignDatabaseSerializer::sourceSignature(Type type,
                                          sim::VPITypeSemanticsAttr semantic) {
  if (!semantic)
    return {};
  auto flag = [&](uint32_t value) -> Attribute {
    if (!isScalarType(type))
      return {};
    return IntegerAttr::get(IntegerType::get(signatureContext, 32), value);
  };
  ArrayAttr children = semantic.getChildren();
  switch (semantic.getKind()) {
  case sim::VPITypeKind::Int:
  case sim::VPITypeKind::Integer:
    return flag(TALOS_RT_DESIGN_TYPE_SOURCE_INTEGER);
  case sim::VPITypeKind::Time:
    return flag(TALOS_RT_DESIGN_TYPE_SOURCE_TIME);
  case sim::VPITypeKind::Enum:
    // The enum dumps as its base type (lrm-2023.txt:46338).
    if (!isScalarType(type) || children.size() != 1)
      return {};
    return sourceSignature(type,
                           dyn_cast<sim::VPITypeSemanticsAttr>(children[0]));
  default:
    break;
  }
  SmallVector<Type> childTypes = physicalChildren(type);
  if (childTypes.empty() || childTypes.size() != children.size())
    return {};
  SmallVector<Attribute> signatures;
  bool any = false;
  for (auto [childType, child] : llvm::zip_equal(childTypes, children)) {
    Attribute signature =
        sourceSignature(childType, dyn_cast<sim::VPITypeSemanticsAttr>(child));
    any |= static_cast<bool>(signature);
    signatures.push_back(signature ? signature
                                   : UnitAttr::get(signatureContext));
  }
  return any ? ArrayAttr::get(signatureContext, signatures) : Attribute();
}

Attribute DesignDatabaseSerializer::childSignature(Attribute signature,
                                                   size_t ordinal) {
  auto signatures = dyn_cast_or_null<ArrayAttr>(signature);
  if (!signatures || ordinal >= signatures.size() ||
      isa<UnitAttr>(signatures[ordinal]))
    return {};
  return signatures[ordinal];
}

std::optional<uint32_t> DesignDatabaseSerializer::addType(Type type,
                                                          Attribute signature) {
  auto key = std::make_pair(type, signature);
  if (auto found = typeIndices.find(key); found != typeIndices.end())
    return found->second;
  std::optional<uint32_t> width = simulationWidth(type);
  if (!width) {
    typeError = true;
    return std::nullopt;
  }
  uint32_t index = types.size();
  typeIndices[key] = index;
  types.emplace_back();
  TypeRecord &record = types[index];
  record.width = *width;
  record.left = static_cast<int64_t>(*width - 1);
  record.right = 0;
  if (containsLogic(type))
    record.flags |= 1;
  if (auto sourceClass = dyn_cast_or_null<IntegerAttr>(signature))
    record.flags |= static_cast<uint32_t>(sourceClass.getInt());
  if (auto integer = dyn_cast<IntegerType>(type)) {
    record.kind = 1;
    record.flags |= integer.isSigned() ? 2 : 0;
    record.flags |= 4;
    record.name = "bits";
  } else if (type.isF32()) {
    record.kind = 1;
    record.name = "shortreal";
  } else if (type.isF64()) {
    record.kind = 1;
    record.name = "real";
  } else if (isa<sim::LogicType>(type)) {
    record.kind = 1;
    record.flags |= 4;
    record.name = "logic";
  } else if (isa<sim::StringType>(type)) {
    record.kind = 1;
    record.name = "string";
  } else if (isa<sim::ClassHandleType>(type)) {
    record.kind = 1;
    record.name = "class";
  } else if (isa<sim::EventType>(type)) {
    // A waveform dump declares an event variable as a VCD event, whose
    // handle names the runtime event it marks (21.7.2.1).
    record.kind = 1;
    record.name = "event";
  } else if (sim::isManagedHandleType(type) ||
             sim::isSimulationHandleType(type)) {
    record.kind = 1;
    record.name = "handle";
  } else if (auto packed = dyn_cast<sim::PackedArrayType>(type)) {
    record.kind = 2;
    record.flags |= 4;
    record.left = packed.getLeft();
    record.right = packed.getRight();
    record.name = "packed_array";
    auto element =
        addType(packed.getElementType(), childSignature(signature, 0));
    if (!element)
      return std::nullopt;
    types[index].element = *element;
  } else if (auto unpacked = dyn_cast<sim::UnpackedArrayType>(type)) {
    record.kind = 2;
    record.left = unpacked.getLeft();
    record.right = unpacked.getRight();
    record.name = "unpacked_array";
    auto element =
        addType(unpacked.getElementType(), childSignature(signature, 0));
    if (!element)
      return std::nullopt;
    types[index].element = *element;
  } else {
    ArrayAttr fields;
    bool packed = false;
    bool tagged = false;
    uint64_t tagBits = 0;
    if (auto value = dyn_cast<sim::PackedStructType>(type)) {
      record.kind = 3;
      packed = true;
      fields = value.getFields();
      record.name = "packed_struct";
    } else if (auto value = dyn_cast<sim::UnpackedStructType>(type)) {
      record.kind = 3;
      fields = value.getFields();
      record.name = "unpacked_struct";
    } else if (auto value = dyn_cast<sim::PackedUnionType>(type)) {
      record.kind = 4;
      packed = true;
      tagged = value.getIsTagged();
      tagBits = value.getTagBits();
      fields = value.getFields();
      record.name = "packed_union";
    } else if (auto value = dyn_cast<sim::UnpackedUnionType>(type)) {
      record.kind = 4;
      tagged = value.getIsTagged();
      fields = value.getFields();
      if (tagged)
        tagBits = llvm::Log2_64_Ceil(static_cast<uint64_t>(fields.size()) + 1);
      record.name = "unpacked_union";
    } else {
      typeError = true;
      return std::nullopt;
    }
    if (packed)
      types[index].flags |= 4;
    if (tagged)
      types[index].flags |= 8;
    types[index].ordinal = tagBits;
    types[index].firstChild = types.size();
    types[index].childCount = fields.size();
    for (size_t field = 0; field != fields.size(); ++field)
      types.emplace_back();
    for (auto [ordinal, attribute] : llvm::enumerate(fields)) {
      auto field = dyn_cast<sim::FieldAttr>(attribute);
      if (!field) {
        typeError = true;
        return std::nullopt;
      }
      auto element =
          addType(field.getType(), childSignature(signature, ordinal));
      if (!element)
        return std::nullopt;
      TypeRecord &child = types[types[index].firstChild + ordinal];
      child.kind = 5;
      child.flags = containsLogic(field.getType()) ? 1 : 0;
      child.width = *simulationWidth(field.getType());
      child.left = static_cast<int64_t>(child.width - 1);
      child.right = 0;
      child.element = *element;
      child.ordinal = ordinal;
      if (auto subelement = sim::getAggregateProvenanceSubelement(
              type, static_cast<unsigned>(ordinal)))
        child.packedOffset = subelement->first;
      child.name = field.getName().getValue().str();
    }
  }
  return index;
}

bool DesignDatabaseSerializer::classedStorage(sim::SimStorageDeclOp storage) {
  return storage && !classStaticStorage.contains(storage.getId());
}

LogicalResult DesignDatabaseSerializer::internPhysicalTypes() {
  // IEEE 1800-2023 Table 21-11 (lrm-2023.txt:46303, 46338) dumps int, integer
  // and an enum based on one as a VCD integer and time as time, though they
  // lower to the physical type of a same-width vector. A scalar record keeps
  // that source class as a flag. A signature mirrors the physical recursion
  // of addType: a flag for a scalar, an array of child signatures (UnitAttr
  // for none) for an aggregate, and null when no leaf has a class, so a type
  // without one keeps a single record.
  signatureContext = design.getContext();
  // Only a waveform dump reads the source class, and it declares nets as
  // wire, so only module storage takes the class of its semantic type. A port
  // whose whole source is that storage must share its physical type, and so
  // takes the storage's class. Class static storage must share the type of
  // its class member, which keeps a single record like every other type. The
  // VPI value layout below pairs the same semantic with the storage, so both
  // reach one physical record. A storage layout continues through a mailbox
  // handle to the mailbox's element records, which the mailbox typespec's
  // layout binds as well. The typespec's layout therefore takes classes too:
  // both derive each record from the same physical and semantic type, so they
  // reach the same records, and an image whose legacy mailbox element table
  // binds only the typespec's still reaches every record.
  DenseMap<uint64_t, sim::SimStorageDeclOp> storageByID;
  for (const Record &object : objects)
    if (auto storage = dyn_cast_or_null<sim::SimStorageDeclOp>(object.identity))
      storageByID[storage.getId()] = storage;
  auto sourceClassSemantic =
      [&](Operation *identity) -> sim::VPITypeSemanticsAttr {
    auto storage = dyn_cast_or_null<sim::SimStorageDeclOp>(identity);
    if (auto port = dyn_cast_or_null<sim::SimPortDeclOp>(identity))
      if (!port.getSourceIsNet() && wholePortConnections.count(port.getId()))
        storage = storageByID.lookup(port.getSourceId());
    if (!classedStorage(storage))
      return {};
    return storage.getVpiTypeAttr();
  };
  objectTypeIndices = SmallVector<uint32_t>(objects.size(), UINT32_MAX);
  for (auto [index, object] : llvm::enumerate(objects)) {
    if (!object.type)
      continue;
    Attribute signature =
        sourceSignature(object.type, sourceClassSemantic(object.identity));
    std::optional<uint32_t> typeIndex = addType(object.type, signature);
    if (!typeIndex)
      return failure();
    objectTypeIndices[index] = *typeIndex;
  }
  if (typeError)
    return failure();
  return success();
}

bool DesignDatabaseSerializer::packSemanticObject(ImageObjectRef reference,
                                                  uint32_t &packed) {
  if ((reference.table != TableKind::Object &&
       reference.table != TableKind::StaticObject) ||
      !tryPackTableIndex(reference.table, reference.index, packed) ||
      packed == UINT32_MAX) {
    semanticTypeError = true;
    return false;
  }
  return true;
}

sim::VPITypeSemanticsAttr
DesignDatabaseSerializer::semanticArrayShape(sim::SimVPIObjectAnchorOp anchor) {
  DenseI64ArrayAttr ranges = anchor.getIndexRangesAttr();
  DenseI64ArrayAttr dimensionFlags = anchor.getIndexDimensionFlagsAttr();
  const bool namedEvent =
      anchor.getVpiKind() == static_cast<uint32_t>(VPIObjectKind::NamedEvent);
  const bool namedEventArray =
      anchor.getVpiKind() ==
      static_cast<uint32_t>(VPIObjectKind::NamedEventArray);
  if ((!ranges || ranges.empty()) && !namedEvent)
    return sim::VPITypeSemanticsAttr{};
  MLIRContext *context = anchor.getContext();
  auto make = [&](sim::VPITypeKind kind, ArrayRef<int64_t> range,
                  ArrayRef<Attribute> children) {
    return sim::VPITypeSemanticsAttr::get(
        context, kind, false, false, StringAttr{}, SymbolRefAttr{},
        StringAttr{}, DenseI64ArrayAttr::get(context, range),
        ArrayAttr::get(context, children), ArrayAttr::get(context, {}),
        BoolAttr{}, BoolAttr{}, IntegerAttr{}, IntegerAttr{}, IntegerAttr{},
        IntegerAttr{}, IntegerAttr{}, BoolAttr{}, DenseI64ArrayAttr{},
        DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, ArrayAttr{}, BoolAttr{});
  };
  sim::VPITypeSemanticsAttr current =
      make(namedEvent || namedEventArray ? sim::VPITypeKind::Event
                                         : sim::VPITypeKind::Untyped,
           {}, {});
  if (!ranges || ranges.empty())
    return current;
  ArrayRef<int64_t> values = ranges.asArrayRef();
  for (size_t offset = values.size(); offset != 0; offset -= 2) {
    Attribute child = current;
    bool packed =
        dimensionFlags && dimensionFlags.asArrayRef()[offset / 2 - 1] != 0;
    current = make(packed ? sim::VPITypeKind::PackedArray
                          : sim::VPITypeKind::UnpackedArray,
                   values.slice(offset - 2, 2), {child});
  }
  return current;
}

sim::VPITypeSemanticsAttr
DesignDatabaseSerializer::semanticForObject(Operation *identity) {
  if (!identity)
    return {};
  if (auto storage = dyn_cast<sim::SimStorageDeclOp>(identity))
    return storage.getVpiTypeAttr();
  if (auto member = dyn_cast<sim::SimVPIClassMemberDeclOp>(identity))
    return member.getVpiType();
  if (auto local = dyn_cast<sim::SimVPILocalDeclOp>(identity))
    return local.getVpiType();
  if (auto binding =
          dyn_cast<sim::SimVPIDefinitionMemberSpecializationOp>(identity))
    return binding.getEffectiveType();
  if (auto expression = dyn_cast<sim::SimVPIExpressionDeclOp>(identity))
    return expression.getVpiTypeAttr();
  if (auto call = dyn_cast<sim::SimVPICallDeclOp>(identity))
    return call.getVpiTypeAttr();
  if (auto net = dyn_cast<sim::SimNetDeclOp>(identity))
    return net.getVpiTypeAttr();
  if (auto netIdentity = dyn_cast<sim::SimVPINetIdentityDeclOp>(identity))
    return netIdentity.getVpiTypeAttr();
  if (auto port = dyn_cast<sim::SimPortDeclOp>(identity))
    return port.getVpiTypeAttr();
  if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(identity)) {
    if (sim::VPITypeSemanticsAttr semantic = anchor.getVpiTypeAttr())
      return semantic;
    if (auto semantic = eventArraySemantics.lookup(anchor))
      return semantic;
    return semanticArrayShape(anchor);
  }
  auto typespec = dyn_cast<sim::SimVPITypespecDeclOp>(identity);
  if (auto constant = dyn_cast<sim::SimVPIEnumConstDeclOp>(identity))
    if (constant.getImmutableValueAttr())
      typespec =
          typespecsBySymbol.lookup(constant.getEnumTypespecAttr().getValue());
  if (typespec) {
    sim::VPITypeSemanticsAttr semantic = typespec.getTargetType();
    ArrayAttr aliases = semantic.getTypedefAliases();
    if (!aliases || aliases.empty())
      return semantic;
    auto first = cast<SymbolRefAttr>(aliases[0]);
    if (first.getRootReference().getValue() != typespec.getSymName())
      return semantic;

    // A declaration's own typespec starts one layer farther into the alias
    // chain than a variable whose declared type names that declaration.
    // Keeping separate semantic roots makes vpiTypespec(var) return the
    // outer typedef while vpiTypedefAlias(typedef) returns the next typedef.
    ArrayAttr remaining;
    if (aliases.size() > 1)
      remaining = ArrayAttr::get(typespec.getContext(),
                                 aliases.getValue().drop_front());
    return sim::VPITypeSemanticsAttr::get(
        typespec.getContext(), semantic.getKind(), semantic.getIsSigned(),
        semantic.getIsFourState(), semantic.getName(), semantic.getSymbol(),
        semantic.getModport(), semantic.getRange(), semantic.getChildren(),
        semantic.getChildNames(), semantic.getIsTagged(), semantic.getIsSoft(),
        semantic.getBitWidth(), semantic.getSelectableWidth(),
        semantic.getBitstreamWidth(), semantic.getTagBits(),
        semantic.getQueueBound(), semantic.getWildcardIndex(),
        semantic.getChildOrdinals(), semantic.getChildPackedOffsets(),
        semantic.getChildRandTypes(), remaining, semantic.getProjected());
  }
  if (auto nettype = dyn_cast<sim::SimVPINettypeDeclOp>(identity))
    return nettype.getTargetType();
  return {};
}

std::optional<uint32_t>
DesignDatabaseSerializer::internSemanticType(sim::VPITypeSemanticsAttr semantic,
                                             uint32_t identityTarget) {
  if (!semantic)
    return std::nullopt;
  uint32_t aliasObject = UINT32_MAX;
  if (ArrayAttr aliases = semantic.getTypedefAliases();
      identityTarget == UINT32_MAX && aliases && !aliases.empty()) {
    auto alias = cast<SymbolRefAttr>(aliases[0]);
    auto target = typespecsBySymbol.find(alias.getRootReference().getValue());
    if (target == typespecsBySymbol.end()) {
      semanticTypeError = true;
      return std::nullopt;
    }
    auto reference = typespecRefs.find(target->second);
    if (reference == typespecRefs.end() ||
        !packSemanticObject(reference->second, aliasObject))
      return std::nullopt;
  }
  if (SymbolRefAttr identity = semantic.getSymbol()) {
    auto target =
        semanticIdentityObjects.find(identity.getRootReference().getValue());
    if (target != semanticIdentityObjects.end()) {
      if (!packSemanticObject(target->second, identityTarget))
        return std::nullopt;
    } else if (semantic.getKind() == sim::VPITypeKind::Class ||
               semantic.getKind() == sim::VPITypeKind::VirtualInterface) {
      semanticTypeError = true;
      return std::nullopt;
    }
  }
  auto key = std::make_tuple(Attribute(semantic), aliasObject, identityTarget);
  if (auto found = semanticTypeIndices.find(key);
      found != semanticTypeIndices.end())
    return found->second;
  if (semanticTypes.size() == UINT32_MAX ||
      semanticTypeEdges.size() > UINT32_MAX - semantic.getChildren().size()) {
    semanticTypeError = true;
    return std::nullopt;
  }
  uint32_t index = static_cast<uint32_t>(semanticTypes.size());
  semanticTypeIndices[key] = index;
  semanticTypes.push_back({semantic, 0, 0, 0, aliasObject, identityTarget});
  if (semantic.getKind() == sim::VPITypeKind::Class) {
    auto canonical = classSpecializationObjects.find(
        semantic.getSymbol().getRootReference().getValue());
    if (canonical != classSpecializationObjects.end()) {
      uint32_t packed = 0;
      if (!packSemanticObject(canonical->second, packed))
        return std::nullopt;
      semanticClassBindings.push_back({index, packed});
    }
  }
  if (semantic.getKind() == sim::VPITypeKind::Mailbox ||
      semantic.getKind() == sim::VPITypeKind::Semaphore ||
      semantic.getKind() == sim::VPITypeKind::Process) {
    auto canonical =
        builtinClassObjects.find(sim::stripVPITypedefAliases(semantic));
    if (canonical != builtinClassObjects.end()) {
      uint32_t packed = 0;
      if (!packSemanticObject(canonical->second, packed))
        return std::nullopt;
      semanticClassBindings.push_back({index, packed});
    }
  }
  const uint32_t firstEdge = static_cast<uint32_t>(semanticTypeEdges.size());
  const uint32_t edgeCount =
      static_cast<uint32_t>(semantic.getChildren().size());
  semanticTypes[index].firstEdge = firstEdge;
  semanticTypes[index].edgeCount = edgeCount;
  semanticTypeEdges.resize(semanticTypeEdges.size() + edgeCount);

  using Kind = sim::VPITypeKind;
  for (auto [ordinal, childAttr] : llvm::enumerate(semantic.getChildren())) {
    auto child = addSemanticType(cast<sim::VPITypeSemanticsAttr>(childAttr));
    if (!child)
      return std::nullopt;
    SemanticTypeEdgeRecord &edge = semanticTypeEdges[firstEdge + ordinal];
    edge.child = *child;
    edge.ordinal = static_cast<uint32_t>(ordinal);
    switch (semantic.getKind()) {
    case Kind::Enum:
      edge.role = TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE;
      break;
    case Kind::AssocArray:
      edge.role = ordinal == 0 ? TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX
                               : TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT;
      break;
    case Kind::PackedStruct:
    case Kind::UnpackedStruct:
    case Kind::PackedUnion:
    case Kind::UnpackedUnion:
      edge.role = TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER;
      edge.name =
          cast<StringAttr>(semantic.getChildNames()[ordinal]).getValue().str();
      edge.ordinal = static_cast<uint32_t>(
          semantic.getChildOrdinals().asArrayRef()[ordinal]);
      edge.packedOffset = static_cast<uint64_t>(
          semantic.getChildPackedOffsets().asArrayRef()[ordinal]);
      edge.flags =
          semantic.getChildRandTypes()
              ? static_cast<uint32_t>(
                    semantic.getChildRandTypes().asArrayRef()[ordinal])
              : static_cast<uint32_t>(TALOS_RT_DESIGN_SEMANTIC_EDGE_NOT_RANDOM);
      break;
    default:
      edge.role = TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT;
      break;
    }
  }
  if (semantic.getKind() == Kind::PackedArray ||
      semantic.getKind() == Kind::PackedOpenArray) {
    const SemanticTypeEdgeRecord &edge = semanticTypeEdges[firstEdge];
    uint32_t elementKind = semanticTypes[edge.child].publicVPIKind;
    semanticTypes[index].publicVPIKind =
        elementKind == static_cast<uint32_t>(VPIObjectKind::EnumTypespec) ||
                elementKind ==
                    static_cast<uint32_t>(VPIObjectKind::StructTypespec) ||
                elementKind ==
                    static_cast<uint32_t>(VPIObjectKind::UnionTypespec) ||
                elementKind ==
                    static_cast<uint32_t>(VPIObjectKind::PackedArrayTypespec)
            ? static_cast<uint32_t>(VPIObjectKind::PackedArrayTypespec)
            : elementKind;
  } else if (semantic.getKind() == Kind::Untyped ||
             semantic.getKind() == Kind::Covergroup) {
    // The object model has no typespec for a covergroup (37.25).
    semanticTypes[index].publicVPIKind = 0;
  } else {
    std::optional<uint32_t> publicKind = sim::vpiKindForTypespec(semantic);
    if (!publicKind) {
      semanticTypeError = true;
      return std::nullopt;
    }
    semanticTypes[index].publicVPIKind = *publicKind;
  }
  return index;
}

std::optional<uint32_t>
DesignDatabaseSerializer::addSemanticType(sim::VPITypeSemanticsAttr semantic) {
  return internSemanticType(semantic, UINT32_MAX);
}

LogicalResult DesignDatabaseSerializer::internSemanticTypes() {
  for (sim::SimVPIObjectAnchorOp anchor : anchors) {
    sim::VPIObjectBackingAttr backing = anchor.getBackingAttr();
    if (!backing || backing.getKind() != sim::VPIObjectBackingKind::Class ||
        !backing.getSymbol())
      continue;
    auto reference = anchorRefs.find(anchor);
    if (reference == anchorRefs.end()) {
      anchor.emitOpError("canonical VPI semantic identity was not serialized");
      return failure();
    }
    semanticIdentityObjects[backing.getSymbol().getValue()] = reference->second;
  }
  for (sim::SimVPITypespecDeclOp typespec : typespecs) {
    sim::VPITypeSemanticsAttr semantic = typespec.getTargetType();
    if (typespec.getOrigin() == sim::VPITypespecOrigin::BuiltinClass) {
      auto reference = typespecRefs.find(typespec);
      if (reference == typespecRefs.end()) {
        typespec.emitOpError("canonical builtin class was not serialized");
        return failure();
      }
      builtinClassObjects[sim::stripVPITypedefAliases(semantic)] =
          reference->second;
      continue;
    }
    if (typespec.getOrigin() == sim::VPITypespecOrigin::ClassSpecialization) {
      auto owner = anchorsBySymbol.find(typespec.getOwnerAttr().getValue());
      auto reference = typespecRefs.find(typespec);
      if (owner == anchorsBySymbol.end() || reference == typespecRefs.end()) {
        typespec.emitOpError(
            "canonical class specialization was not serialized");
        return failure();
      }
      StringRef identity = semantic.getSymbol().getRootReference().getValue();
      classSpecializationObjects[identity] = reference->second;
      // Keep class semantic identity lexical. The separate specialization
      // binding below distinguishes classes instantiated from one generic defn.
      semanticIdentityObjects[identity] = anchorRefs.lookup(owner->second);
      continue;
    }
    if (semantic.getKind() != sim::VPITypeKind::VirtualInterface ||
        !semantic.getSymbol() ||
        typespec.getOrigin() != sim::VPITypespecOrigin::Interface)
      continue;
    StringRef identity = semantic.getSymbol().getRootReference().getValue();
    auto reference = typespecRefs.find(typespec);
    if (reference == typespecRefs.end()) {
      typespec.emitOpError(
          "canonical VPI interface identity was not serialized");
      return failure();
    }
    if (!semanticIdentityObjects.try_emplace(identity, reference->second)
             .second) {
      typespec.emitOpError("duplicates a canonical VPI semantic identity for ")
          << identity;
      return failure();
    }
  }

  for (sim::SimVPITypespecDeclOp typespec : typespecs) {
    if (typespec.getOrigin() != sim::VPITypespecOrigin::ClassSpecialization)
      continue;
    auto declaration =
        SymbolTable::lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            typespec, typespec.getTargetType().getSymbol());
    uint32_t packed = 0;
    if (!declaration ||
        !packSemanticObject(typespecRefs.lookup(typespec), packed)) {
      typespec.emitOpError("could not bind canonical class specialization");
      return failure();
    }
    classTypeBindings.push_back({declaration.getId(), packed});
  }
  llvm::sort(classTypeBindings, [](const auto &left, const auto &right) {
    return left.classID < right.classID;
  });

  if (includeStatements) {
    for (auto [index, object] : llvm::enumerate(objects)) {
      sim::VPITypeSemanticsAttr semantic = semanticForObject(object.identity);
      if (!semantic)
        continue;
      auto rootIndex = addSemanticType(semantic);
      if (!rootIndex) {
        if (object.identity)
          object.identity->emitError(
              "could not serialize exact VPI semantic type graph");
        return failure();
      }
      uint32_t packed = 0;
      if (!packSemanticObject(
              {TableKind::Object, static_cast<uint32_t>(index), object.vpiKind},
              packed))
        return failure();
      semanticRootBindings.push_back({packed, *rootIndex});
    }
    for (auto [index, object] : llvm::enumerate(staticObjects)) {
      sim::VPITypeSemanticsAttr semantic = semanticForObject(object.identity);
      if (!semantic)
        continue;
      auto rootIndex = addSemanticType(semantic);
      if (!rootIndex) {
        object.identity->emitError(
            "could not serialize exact VPI semantic type graph");
        return failure();
      }
      uint32_t packed = 0;
      if (!packSemanticObject({TableKind::StaticObject,
                               static_cast<uint32_t>(index), object.vpiKind},
                              packed))
        return failure();
      semanticRootBindings.push_back({packed, *rootIndex});
    }
    SmallVector<SmallVector<DefinitionSpecializationBindingRecord>>
        bindingsBySpecialization(definitionSpecializations.size());
    for (sim::SimVPIDefinitionMemberSpecializationOp binding :
         definitionMemberSpecializations) {
      auto specialization = definitionSpecializationsBySymbol.find(
          binding.getSpecializationAttr().getValue());
      auto member =
          definitionMembersBySymbol.find(binding.getMemberAttr().getValue());
      if (specialization == definitionSpecializationsBySymbol.end() ||
          member == definitionMembersBySymbol.end() ||
          !definitionSpecializationIndices.count(specialization->second) ||
          !definitionMemberIndices.count(member->second)) {
        binding.emitOpError(
            "VPI member specialization references unserialized inventory");
        return failure();
      }
      uint32_t specializationIndex =
          definitionSpecializationIndices.lookup(specialization->second);
      uint32_t memberIndex = definitionMemberIndices.lookup(member->second);
      if (definitionSpecializations[specializationIndex].definition !=
          definitionMembers[memberIndex].definition) {
        binding.emitOpError("VPI member belongs to another definition");
        return failure();
      }
      sim::VPITypeSemanticsAttr semantic = binding.getEffectiveTypeAttr();
      std::optional<uint32_t> rootIndex = addSemanticType(semantic);
      if (!rootIndex) {
        binding.emitOpError("could not serialize effective VPI member type");
        return failure();
      }
      bindingsBySpecialization[specializationIndex].push_back(
          {memberIndex, *rootIndex, binding});
    }
    for (auto [index, bindings] : llvm::enumerate(bindingsBySpecialization)) {
      llvm::sort(bindings, [](const auto &left, const auto &right) {
        return left.member < right.member;
      });
      if (std::adjacent_find(bindings.begin(), bindings.end(),
                             [](const auto &left, const auto &right) {
                               return left.member == right.member;
                             }) != bindings.end()) {
        definitionSpecializations[index].declaration.emitOpError(
            "duplicates an effective VPI definition member binding");
        return failure();
      }
      DefinitionSpecializationRecord &specialization =
          definitionSpecializations[index];
      specialization.firstBinding =
          static_cast<uint32_t>(definitionSpecializationBindings.size());
      specialization.bindingCount = static_cast<uint32_t>(bindings.size());
      llvm::append_range(definitionSpecializationBindings, bindings);
    }
    llvm::sort(semanticRootBindings,
               [](const SemanticRootBindingRecord &left,
                  const SemanticRootBindingRecord &right) {
                 return left.objectIndexAndTable < right.objectIndexAndTable;
               });
    if (std::adjacent_find(
            semanticRootBindings.begin(), semanticRootBindings.end(),
            [](const SemanticRootBindingRecord &left,
               const SemanticRootBindingRecord &right) {
              return left.objectIndexAndTable == right.objectIndexAndTable;
            }) != semanticRootBindings.end()) {
      design.emitOpError("duplicate VPI semantic root binding");
      return failure();
    }
    if (semanticTypeError)
      return failure();
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::buildValueLayouts() {
  // Pair exact source semantics with normalized storage for all reflected
  // values. Managed handles hide element/key types in the physical graph;
  // one typed owner namespace retains those child layouts without inferring
  // storage from source names or a runtime allocation's type ID.
  auto appendValueLayout =
      [&](Operation *owner, ValueLayoutOwnerKind ownerKind, uint32_t ownerIndex,
          Type rootType,
          sim::VPITypeSemanticsAttr rootSemantic) -> LogicalResult {
    using WorkItem = std::pair<Type, sim::VPITypeSemanticsAttr>;
    SmallVector<WorkItem> pending{{rootType, rootSemantic}};
    DenseMap<Attribute, Type> visited;
    // A storage layout reaches the source-classed records of its object, and a
    // mailbox typespec's layout the same records for the mailbox's elements.
    bool sourceClasses =
        classedStorage(dyn_cast<sim::SimStorageDeclOp>(owner)) ||
        isa<sim::SimVPITypespecDeclOp>(owner);
    while (!pending.empty()) {
      auto [physical, semantic] = pending.pop_back_val();
      auto [found, inserted] = visited.try_emplace(semantic, physical);
      if (!inserted) {
        if (found->second != physical) {
          owner->emitError(
              "value semantic node has conflicting storage layouts");
          return failure();
        }
        continue;
      }
      auto physicalIndex =
          addType(physical, sourceClasses ? sourceSignature(physical, semantic)
                                          : Attribute());
      auto semanticIndex = addSemanticType(semantic);
      if (!physicalIndex || !semanticIndex) {
        owner->emitError("value storage layout was not serialized");
        return failure();
      }
      valueElementBindings.push_back(
          {ownerKind, ownerIndex, *semanticIndex, *physicalIndex});
      // Executable enums may scalarize their source base; the complete enum
      // value remains an exact packed leaf with its own storage binding.
      if (semantic.getKind() == sim::VPITypeKind::Enum)
        continue;
      ArrayAttr children = semantic.getChildren();
      if (children.empty())
        continue;
      SmallVector<Type> childTypes;
      if (auto array = dyn_cast<sim::PackedArrayType>(physical))
        childTypes.push_back(array.getElementType());
      else if (auto array = dyn_cast<sim::UnpackedArrayType>(physical))
        childTypes.push_back(array.getElementType());
      else if (auto array = dyn_cast<sim::AssocArrayType>(physical)) {
        childTypes.push_back(array.getKeyType());
        childTypes.push_back(array.getElementType());
      } else if (auto mailbox = dyn_cast<sim::MailboxType>(physical))
        childTypes.push_back(mailbox.getElementType());
      else if (Type element = sim::getContainerElement(physical))
        childTypes.push_back(element);
      else {
        ArrayAttr fields;
        if (auto value = dyn_cast<sim::PackedStructType>(physical))
          fields = value.getFields();
        else if (auto value = dyn_cast<sim::UnpackedStructType>(physical))
          fields = value.getFields();
        else if (auto value = dyn_cast<sim::PackedUnionType>(physical))
          fields = value.getFields();
        else if (auto value = dyn_cast<sim::UnpackedUnionType>(physical))
          fields = value.getFields();
        if (fields)
          for (Attribute field : fields)
            childTypes.push_back(cast<sim::FieldAttr>(field).getType());
      }
      if (childTypes.size() != children.size()) {
        owner->emitError(
            "value semantic children have no exact storage layout");
        return failure();
      }
      for (auto [ordinal, child] : llvm::enumerate(children)) {
        if (semantic.getKind() == sim::VPITypeKind::AssocArray &&
            ordinal == 0 && sim::getPackedWidth(childTypes[ordinal]))
          continue;
        pending.emplace_back(childTypes[ordinal],
                             cast<sim::VPITypeSemanticsAttr>(child));
      }
    }
    return success();
  };

  if (includeStatements) {
    for (sim::SimVPITypespecDeclOp typespec : typespecs) {
      TypeAttr message = typespec.getMessageTypeAttr();
      if (!message)
        continue;
      auto reference = typespecRefs.find(typespec);
      uint32_t packed = 0;
      if (reference == typespecRefs.end() ||
          !tryPackTableIndex(reference->second.table, reference->second.index,
                             packed)) {
        typespec.emitOpError("canonical mailbox typespec was not serialized");
        return failure();
      }
      if (failed(appendValueLayout(
              typespec, ValueLayoutOwnerKind::ReflectedObject, packed,
              message.getValue(),
              cast<sim::VPITypeSemanticsAttr>(
                  typespec.getTargetType().getChildren()[0]))))
        return failure();
    }
    for (auto [index, object] : llvm::enumerate(objects)) {
      if (!object.identity || !object.type ||
          !isa<sim::SimStorageDeclOp, sim::SimVPIClassMemberDeclOp,
               sim::SimVPILocalDeclOp>(object.identity))
        continue;
      auto semantic = semanticForObject(object.identity);
      if (!semantic)
        continue;
      uint32_t packed = 0;
      if (!tryPackTableIndex(TableKind::Object, index, packed) ||
          failed(appendValueLayout(object.identity,
                                   ValueLayoutOwnerKind::ReflectedObject,
                                   packed, object.type, semantic)))
        return failure();
    }
    SmallVector<sim::SimVPIBoxTypeDeclOp> descriptors;
    for (auto descriptor :
         design.getBody().front().getOps<sim::SimVPIBoxTypeDeclOp>())
      descriptors.push_back(descriptor);
    llvm::sort(descriptors, [](auto left, auto right) {
      return left.getId() < right.getId();
    });
    for (auto [index, descriptor] : llvm::enumerate(descriptors)) {
      auto semantic = addSemanticType(descriptor.getVpiType());
      auto physical = addType(descriptor.getValueType(), Attribute());
      if (!semantic || !physical || index > UINT32_MAX ||
          (index && descriptors[index - 1].getId() == descriptor.getId())) {
        descriptor.emitOpError("box type descriptor could not be serialized");
        return failure();
      }
      boxTypeBindings.push_back({descriptor.getId(), *semantic, *physical});
      if (failed(appendValueLayout(
              descriptor, ValueLayoutOwnerKind::BoxDescriptor, index,
              descriptor.getValueType(), descriptor.getVpiType())))
        return failure();
    }
  }
  llvm::sort(valueElementBindings, [](const auto &left, const auto &right) {
    return std::tie(left.ownerKind, left.ownerIndex, left.semanticType) <
           std::tie(right.ownerKind, right.ownerIndex, right.semanticType);
  });
  return success();
}

} // namespace talos::bytecode
