//===- DesignDatabaseSerialization.cpp - Reflection image emitter -------===//
//
// Serialize the pointer-free runtime reflection database independently from
// executable bytecode instruction selection.
//
// This file holds serializeDesignDatabase, DesignDatabaseSerializer::run(),
// which calls the phases in order, and the helpers all phases use; the phases
// live in the other DesignDatabaseSerialization*.cpp files.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"
#include "BytecodeSerialization.h"

#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Runtime/Runtime.h"

#include <string>

using namespace mlir;

namespace talos::bytecode {

bool declaredIndexOrdinal(int64_t left, int64_t right, int64_t index,
                          uint64_t &ordinal, uint64_t &extent) {
  if (left >= right) {
    if (index > left || index < right)
      return false;
    ordinal = static_cast<uint64_t>(left) - static_cast<uint64_t>(index);
    extent = static_cast<uint64_t>(left) - static_cast<uint64_t>(right) + 1;
  } else {
    if (index < left || index > right)
      return false;
    ordinal = static_cast<uint64_t>(index) - static_cast<uint64_t>(left);
    extent = static_cast<uint64_t>(right) - static_cast<uint64_t>(left) + 1;
  }
  return extent != 0 && ordinal < extent;
}

namespace {

using namespace talos::reflection;
static_assert(RelationLayout.size == 16);
static_assert(SemanticRootBindingLayout.size == 8);
static_assert(FrozenValueLayout.size == 32);
static_assert(FrozenValueBindingLayout.size == 8);
static_assert(DefinitionLayout.size == 32);
static_assert(DefinitionBindingLayout.size == 16);
static_assert(DefinitionMemberLayout.size == 20);
static_assert(DefinitionMemberRelationLayout.size == 12);
static_assert(DefinitionMemberRelationTargetLayout.size == 4);
static_assert(DefinitionSpecializationLayout.size == 12);
static_assert(DefinitionSpecializationBindingLayout.size == 8);
static_assert(DefinitionMemberEndpointLayout.size == 4);
static_assert(DefinitionMemberInstanceRelationLayout.size == 20);
static_assert(DefinitionMemberInstanceRelationTargetLayout.size == 4);
static_assert(DefinitionMemberInstanceRelationInverseLayout.size == 4);
static_assert(static_cast<uint8_t>(TableKind::Scope) == 0);
static_assert(static_cast<uint8_t>(TableKind::Object) == 1);
static_assert(static_cast<uint8_t>(TableKind::Statement) == 2);
static_assert(static_cast<uint8_t>(TableKind::StaticObject) == 3);
static_assert(tableKindPackedWidth == 2);
static_assert(tableKindPayloadMask == 0x3fff);
static_assert(canPackTableKindPayload(tableKindPayloadMask));
static_assert(!canPackTableKindPayload(tableKindPayloadMask + 1));

constexpr bool tableKindPackingIsStable() {
  for (TableKind table : {TableKind::Scope, TableKind::Object,
                          TableKind::Statement, TableKind::StaticObject}) {
    uint16_t packed = 0;
    if (!tryPackTableKindPayload(table, tableKindPayloadMask, packed) ||
        unpackTableKind(packed) != table ||
        unpackTableKindPayload(packed) != tableKindPayloadMask)
      return false;
  }
  uint16_t rejected = 0;
  return !tryPackTableKindPayload(static_cast<TableKind>(4), 0, rejected) &&
         !tryPackTableKindPayload(TableKind::Scope, tableKindPayloadMask + 1,
                                  rejected);
}
static_assert(tableKindPackingIsStable());

static_assert(tableIndexPackedShift == 30);
static_assert(tableIndexPayloadMask == 0x3fffffff);
static_assert(canPackTableIndex(tableIndexPayloadMask));
static_assert(!canPackTableIndex(tableIndexPayloadMask + 1));

constexpr bool tableIndexPackingIsStable() {
  for (TableKind table : {TableKind::Scope, TableKind::Object,
                          TableKind::Statement, TableKind::StaticObject}) {
    uint32_t packed = 0;
    if (!tryPackTableIndex(table, tableIndexPayloadMask, packed) ||
        unpackTableIndexKind(packed) != table ||
        unpackTableIndex(packed) != tableIndexPayloadMask)
      return false;
  }
  uint32_t rejected = 0;
  return !tryPackTableIndex(static_cast<TableKind>(4), 0, rejected) &&
         !tryPackTableIndex(TableKind::Scope, tableIndexPayloadMask + 1,
                            rejected);
}
static_assert(tableIndexPackingIsStable());

static_assert(relationSourceKindMask == 0x1fff);
constexpr bool relationSourcePackingIsStable() {
  for (TableKind table : {TableKind::Scope, TableKind::Object,
                          TableKind::Statement, TableKind::StaticObject}) {
    for (bool iterate : {false, true}) {
      uint16_t packed = 0;
      if (!tryPackRelationSource(table, relationSourceKindMask, iterate,
                                 packed) ||
          unpackRelationSourceTable(packed) != table ||
          unpackRelationSourceKind(packed) != relationSourceKindMask ||
          relationSourceIsIterate(packed) != iterate)
        return false;
    }
  }
  uint16_t rejected = 0;
  return !tryPackRelationSource(static_cast<TableKind>(4), 0, false,
                                rejected) &&
         !tryPackRelationSource(TableKind::Scope, relationSourceKindMask + 1,
                                false, rejected);
}
static_assert(relationSourcePackingIsStable());

} // namespace

DesignDatabaseSerializer::Source
DesignDatabaseSerializer::sourceForLocation(LocationAttr sourceLocation) {
  Source source;
  if (sourceLocation)
    if (auto location = sourceLocation.findInstanceOf<FileLineColLoc>()) {
      source.file = location.getFilename().getValue().str();
      source.lineColumn =
          uint64_t{location.getLine()} << 32 | uint64_t{location.getColumn()};
    }
  return source;
}

DesignDatabaseSerializer::Source
DesignDatabaseSerializer::sourceFor(Operation *operation) {
  return sourceForLocation(operation->getLoc());
}

bool DesignDatabaseSerializer::hasFixedReflectionMetadata(
    Operation *operation) {
  return operation->hasAttr("is_protected") ||
         (operation->hasAttr("definition_loc") &&
          !isa<sim::SimVPIDefinitionDeclOp>(operation)) ||
         operation->hasAttr("vpi_properties");
}

bool DesignDatabaseSerializer::sameFixedReflectionMetadata(Operation *left,
                                                           Operation *right) {
  return left->getAttr("is_protected") == right->getAttr("is_protected") &&
         left->getAttr("definition_loc") == right->getAttr("definition_loc") &&
         left->getAttr("vpi_properties") == right->getAttr("vpi_properties");
}

std::string DesignDatabaseSerializer::fallbackName(StringRef kind,
                                                   uint64_t id) {
  return (kind + "." + Twine(id)).str();
}

uint32_t DesignDatabaseSerializer::addPortMetadata(sim::SimPortDeclOp port,
                                                   uint32_t caps) {
  if (port.getDirection() != sim::PortDirection::Output)
    caps |= TALOS_RT_DESIGN_CAP_PORT_INPUT;
  if (port.getDirection() != sim::PortDirection::Input)
    caps |= TALOS_RT_DESIGN_CAP_PORT_OUTPUT;
  caps |= static_cast<uint32_t>(port.getOrdinal())
          << TALOS_RT_DESIGN_CAP_PORT_ORDINAL_SHIFT;
  return caps;
}

bool DesignDatabaseSerializer::isReflectableType(Type type) {
  if (!simulationWidth(type))
    return false;
  // IEEE 1800-2023 37.33: a class variable is a VPI object whether or not
  // it references an object; its storage is the managed reference word.
  if (isa<IntegerType, sim::LogicType, sim::StringType, sim::ClassHandleType,
          sim::DynamicArrayType, sim::QueueType, sim::MailboxType,
          sim::SemaphoreType, sim::AssocArrayType, sim::ProcessType,
          sim::CovergroupHandleType, sim::VirtualInterfaceType, sim::EventType,
          sim::ChandleType>(type) ||
      type.isF32() || type.isF64())
    return true;
  if (auto array = dyn_cast<sim::PackedArrayType>(type))
    return isReflectableType(array.getElementType());
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return isReflectableType(array.getElementType());
  ArrayAttr fields;
  if (auto aggregate = dyn_cast<sim::PackedStructType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::UnpackedStructType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::PackedUnionType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<sim::UnpackedUnionType>(type))
    fields = aggregate.getFields();
  else
    return false;
  return llvm::all_of(fields, [&](Attribute attribute) {
    auto field = dyn_cast<sim::FieldAttr>(attribute);
    return field && isReflectableType(field.getType());
  });
}

SmallVector<uint8_t> DesignDatabaseSerializer::run() {
  if (failed(collectDeclarations()))
    return {};
  if (failed(collectRecords()))
    return {};
  if (failed(finalizeObjectTable()))
    return {};
  if (failed(indexRecordsAndDefinitions()))
    return {};
  if (failed(resolveObjectRefs()))
    return {};
  if (failed(bindDefinitionMembers()))
    return {};
  if (failed(addAutomaticRelations()))
    return {};
  if (failed(orderProceduralVariables()))
    return {};
  if (failed(addLexicalAndTypeRelations()))
    return {};
  if (failed(bindClassMembersAndDispatch()))
    return {};
  if (failed(addStatementRelations()))
    return {};
  if (failed(resolveGeneralRelations()))
    return {};
  if (failed(internPhysicalTypes()))
    return {};
  if (failed(internSemanticTypes()))
    return {};
  if (failed(buildValueLayouts()))
    return {};
  if (failed(freezeValuesAndBuildExpressions()))
    return {};
  if (failed(collectFixedProperties()))
    return {};
  if (failed(planImageLayout()))
    return {};
  if (failed(writeObjectTables()))
    return {};
  writeSemanticAndBindingTables();
  writeDefinitionExpressionAndPropertyTables();
  if (failed(writeStringsIndexAndHeader()))
    return {};
  return std::move(output);
}

SmallVector<uint8_t> serializeDesignDatabase(
    sim::SimDesignOp design, uint32_t profile, bool includeStatements,
    const llvm::DenseMap<uint64_t, uint64_t> &storageOffsets,
    const llvm::DenseMap<uint64_t, uint64_t> &netOffsets,
    const llvm::DenseMap<uint64_t, uint64_t> &driverOffsets,
    const llvm::DenseSet<uint64_t> &exportWrittenStorage,
    const llvm::DenseSet<uint64_t> &exportWrittenNets) {
  return DesignDatabaseSerializer(design, profile, includeStatements,
                                  storageOffsets, netOffsets, driverOffsets,
                                  exportWrittenStorage, exportWrittenNets)
      .run();
}

} // namespace talos::bytecode
