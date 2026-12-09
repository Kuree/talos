//===- DesignDatabase.cpp - Checked DWARF-like design reflection ----------===//
//
// The checked design database: record, relation and expression lookups that
// the queries and the validator share, and registering a database. The image
// is validated once when it loads (DesignDatabaseHeader.cpp and
// DesignDatabaseValidation.cpp).
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseShared.h"

using namespace talos::runtime::design;

bool design::relationSourceForCursor(const Database &database, uint64_t offset,
                                     talos::reflection::TableKind &table,
                                     uint32_t &index) {
  if (isScopeOffset(database, offset)) {
    table = talos::reflection::TableKind::Scope;
    index = static_cast<uint32_t>((offset - database.scopes) / kScopeSize);
    return true;
  }
  if (isObjectOffset(database, offset)) {
    table = talos::reflection::TableKind::Object;
    index = static_cast<uint32_t>((offset - database.objects) / kObjectSize);
    return true;
  }
  if (isStatementOffset(database, offset)) {
    table = talos::reflection::TableKind::Statement;
    index =
        static_cast<uint32_t>((offset - database.statements) / kStatementSize);
    return true;
  }
  if (isStaticObjectOffset(database, offset)) {
    table = talos::reflection::TableKind::StaticObject;
    index = static_cast<uint32_t>((offset - database.staticObjects) /
                                  kStaticObjectSize);
    return true;
  }
  return false;
}

bool design::virtualMemberForCursor(const Database &database, uint64_t offset,
                                    uint32_t &scopeIndex, uint32_t &memberIndex,
                                    const uint8_t *&member,
                                    uint32_t *outBindingIndex,
                                    uint32_t *outSpecialization,
                                    bool *outRefObject) {
  uint32_t bindingIndex = 0;
  uint32_t payload = 0;
  if (!decodeVirtualToken(offset, kVirtualMemberTag, bindingIndex, payload) ||
      bindingIndex >= database.definitionBindingCount ||
      (payload & ~kVirtualRefObjectFlag) >= database.definitionMemberCount)
    return false;
  bool refObject = (payload & kVirtualRefObjectFlag) != 0;
  memberIndex = payload & ~kVirtualRefObjectFlag;
  const uint8_t *binding = database.data + database.definitionBindings +
                           uint64_t{bindingIndex} * kDefinitionBindingSize;
  uint32_t packedSource = read32(binding);
  if (talos::reflection::unpackTableIndexKind(packedSource) !=
      talos::reflection::TableKind::Scope)
    return false;
  scopeIndex = talos::reflection::unpackTableIndex(packedSource);
  uint32_t definitionIndex = read32(binding + 4);
  uint32_t specializationIndex = read32(binding + 8);
  if (scopeIndex >= database.scopeCount ||
      definitionIndex >= database.definitionCount)
    return false;
  const uint8_t *definition = database.data + database.definitions +
                              uint64_t{definitionIndex} * kDefinitionSize;
  uint32_t firstMember = read32(definition + 16);
  uint32_t memberCount = read32(definition + 20);
  if (memberIndex < firstMember || memberIndex - firstMember >= memberCount)
    return false;
  member = database.data + database.definitionMembers +
           uint64_t{memberIndex} * kDefinitionMemberSize;
  if (refObject &&
      (read16(member + 16) !=
           static_cast<uint16_t>(talos::reflection::VPIObjectKind::IODecl) ||
       read16(member + 18) != kVPIIODirectionRef))
    return false;
  if (outBindingIndex)
    *outBindingIndex = bindingIndex;
  if (outSpecialization)
    *outSpecialization = specializationIndex;
  if (outRefObject)
    *outRefObject = refObject;
  return true;
}

bool design::findDefinitionMemberSemanticRoot(const Database &database,
                                              uint32_t specializationIndex,
                                              uint32_t memberIndex,
                                              uint32_t &semanticType,
                                              uint32_t *outBindingIndex) {
  if (specializationIndex == UINT32_MAX ||
      specializationIndex >= database.definitionSpecializationCount)
    return false;
  const uint8_t *specialization =
      database.data + database.definitionSpecializations +
      uint64_t{specializationIndex} * kDefinitionSpecializationSize;
  uint32_t first = read32(specialization + 4);
  uint32_t count = read32(specialization + 8);
  uint32_t low = first;
  uint32_t high = first + count;
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *binding =
        database.data + database.definitionSpecializationBindings +
        uint64_t{middle} * kDefinitionSpecializationBindingSize;
    if (read32(binding) < memberIndex)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == first + count)
    return false;
  const uint8_t *binding = database.data +
                           database.definitionSpecializationBindings +
                           uint64_t{low} * kDefinitionSpecializationBindingSize;
  if (read32(binding) != memberIndex)
    return false;
  semanticType = read32(binding + 4);
  if (outBindingIndex)
    *outBindingIndex = low;
  return true;
}

bool design::semanticBitWidth(const Database &database, uint32_t semanticType,
                              uint64_t &bitWidth) {
  if (semanticType >= database.semanticTypeCount)
    return false;
  const uint8_t *semantic = database.data + database.semanticTypes +
                            uint64_t{semanticType} * kSemanticTypeSize;
  bitWidth = read64(semantic + 48);
  uint32_t encoded = read32(semantic);
  uint32_t kind = encoded & UINT32_C(0xff);
  if (bitWidth == 0 && (kind == TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL ||
                        kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
                        kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
                        kind == TALOS_RT_DESIGN_SEMANTIC_REG ||
                        (encoded & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0)) {
    int64_t left = readI64(semantic + 32);
    int64_t right = readI64(semantic + 40);
    uint64_t distance =
        left >= right
            ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
            : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
    if (distance != UINT64_MAX)
      bitWidth = distance + 1;
  }
  if (bitWidth == 0)
    switch (kind) {
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
      bitWidth = 8;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
      bitWidth = 16;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
      bitWidth = 32;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      bitWidth = 64;
      break;
    default:
      break;
    }
  return true;
}

talos_rt_status design::semanticPackedBitWidth(const Database &database,
                                               uint32_t index,
                                               uint64_t *outWidth) {
  uint64_t multiplier = 1;
  // The image validator has already established an acyclic semantic graph.
  // Packed dimensions and enum bases have one child, so no traversal stack or
  // allocation is needed; aggregate widths use their required layout metadata.
  for (;;) {
    const uint8_t *record = database.data + database.semanticTypes +
                            uint64_t{index} * kSemanticTypeSize;
    const uint32_t kind = read32(record) & UINT32_C(0xff);
    // An unpacked dimension's range is its element count, not a packed width.
    if (kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
      return TALOS_RT_EOF;
    uint64_t width = 0;
    if (!semanticBitWidth(database, index, width))
      return TALOS_RT_INVALID_DESIGN;
    if (kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
        kind != TALOS_RT_DESIGN_SEMANTIC_ENUM) {
      if (width == 0)
        return TALOS_RT_EOF;
      if (multiplier > UINT64_MAX / width)
        return TALOS_RT_OUT_OF_RESOURCES;
      *outWidth = multiplier * width;
      return TALOS_RT_OK;
    }
    if (kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY) {
      if (width == 0 || multiplier > UINT64_MAX / width)
        return TALOS_RT_OUT_OF_RESOURCES;
      multiplier *= width;
    }
    const uint8_t *edge = database.data + database.semanticTypeEdges +
                          uint64_t{read32(record + 4)} * kSemanticTypeEdgeSize;
    index = read32(edge);
  }
}

bool design::packedObjectReferenceOffset(const Database &database,
                                         uint32_t packed, uint64_t &offset) {
  using talos::reflection::TableKind;
  const TableKind table = talos::reflection::unpackTableIndexKind(packed);
  const uint32_t index = talos::reflection::unpackTableIndex(packed);
  switch (table) {
  case TableKind::Object:
    if (index >= database.objectCount)
      return false;
    offset = database.objects + uint64_t{index} * kObjectSize;
    return true;
  case TableKind::StaticObject:
    if (index >= database.staticObjectCount)
      return false;
    offset = database.staticObjects + uint64_t{index} * kStaticObjectSize;
    return true;
  case TableKind::Scope:
  case TableKind::Statement:
    return false;
  }
  return false;
}

// Frame-local lexical owners are either a subroutine object or a retained
// procedural scope statement; they are not restricted to object tables.
bool design::packedFrameLocalScopeOffset(const Database &database,
                                         uint32_t packed, uint64_t &offset) {
  using talos::reflection::TableKind;
  const uint32_t index = talos::reflection::unpackTableIndex(packed);
  switch (talos::reflection::unpackTableIndexKind(packed)) {
  case TableKind::Object:
  case TableKind::StaticObject:
    return packedObjectReferenceOffset(database, packed, offset);
  case TableKind::Statement:
    if (index >= database.statementCount)
      return false;
    offset = database.statements + uint64_t{index} * kStatementSize;
    return true;
  default:
    return false;
  }
}

bool design::findSemanticRootBinding(const Database &database,
                                     uint32_t packedObject,
                                     uint32_t &semanticType) {
  uint64_t low = 0;
  uint64_t high = database.semanticRootBindingCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *binding = database.data + database.semanticRootBindings +
                             middle * kSemanticRootBindingSize;
    if (read32(binding) < packedObject)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.semanticRootBindingCount)
    return false;
  const uint8_t *binding = database.data + database.semanticRootBindings +
                           low * kSemanticRootBindingSize;
  if (read32(binding) != packedObject)
    return false;
  semanticType = read32(binding + 4);
  return true;
}

bool design::findFrozenValue(const Database &database, uint32_t packedObject,
                             VPIFrozenValue &value) {
  uint64_t low = 0;
  uint64_t high = database.frozenValueBindingCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *binding = database.data + database.frozenValueBindings +
                             middle * kFrozenValueBindingSize;
    if (read32(binding) < packedObject)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.frozenValueBindingCount)
    return false;
  const uint8_t *binding = database.data + database.frozenValueBindings +
                           low * kFrozenValueBindingSize;
  if (read32(binding) != packedObject)
    return false;
  return frozenValueAt(database, read32(binding + 4), value);
}

namespace {

bool relationKeyLess(const talos::reflection::RelationView &relation,
                     talos::reflection::TableKind table, uint32_t sourceIndex,
                     uint16_t selector, bool iterate) {
  auto relationTable = talos::reflection::unpackRelationSourceTable(
      relation.getSourceKindAndTable());
  if (relationTable != table)
    return static_cast<uint8_t>(relationTable) < static_cast<uint8_t>(table);
  if (relation.getSourceIndex() != sourceIndex)
    return relation.getSourceIndex() < sourceIndex;
  if (relation.getSelector() != selector)
    return relation.getSelector() < selector;
  return talos::reflection::relationSourceIsIterate(
             relation.getSourceKindAndTable()) < iterate;
}

} // namespace

uint64_t design::lowerBoundRelation(const Database &database,
                                    talos::reflection::TableKind table,
                                    uint32_t sourceIndex, uint16_t selector,
                                    bool iterate) {
  uint64_t low = 0;
  uint64_t high = database.relationCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (relationKeyLess(relationAt(database, middle), table, sourceIndex,
                        selector, iterate))
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

bool design::getRecord(const Database &database, uint64_t offset,
                       const uint8_t *&record, uint32_t &kind) {
  if (!isScopeOffset(database, offset) && !isObjectOffset(database, offset) &&
      !isTypeOffset(database, offset))
    return false;
  record = database.data + offset;
  kind = recordKind(record);
  if (isScopeOffset(database, offset))
    return kind == TALOS_RT_DESIGN_RECORD_SCOPE;
  if (isTypeOffset(database, offset))
    return kind == TALOS_RT_DESIGN_RECORD_TYPE;
  return (kind >= TALOS_RT_DESIGN_RECORD_STORAGE &&
          kind <= TALOS_RT_DESIGN_RECORD_PROCESS) ||
         kind == TALOS_RT_DESIGN_RECORD_FUNCTION ||
         kind == TALOS_RT_DESIGN_RECORD_PORT ||
         kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
}

bool design::getString(const Database &database, uint64_t offset,
                       std::string_view &result) {
  if (offset < database.strings ||
      offset - database.strings >= database.stringSize)
    return false;
  const char *begin = reinterpret_cast<const char *>(database.data + offset);
  uint64_t remaining = database.stringSize - (offset - database.strings);
  const void *end = std::memchr(begin, 0, static_cast<size_t>(remaining));
  if (!end)
    return false;
  result = std::string_view(begin, static_cast<const char *>(end) - begin);
  return true;
}

bool design::findCallableSource(const Database &database,
                                uint32_t codeUnitObjectIndex,
                                uint32_t &packedSource,
                                uint64_t &sourceOffset) {
  using namespace talos::reflection;
  if (codeUnitObjectIndex >= database.objectCount)
    return false;
  const uint64_t offset =
      database.objects + uint64_t{codeUnitObjectIndex} * kObjectSize;
  const uint8_t *unit = database.data + offset;
  if (recordKind(unit) != TALOS_RT_DESIGN_RECORD_PROCESS &&
      recordKind(unit) != TALOS_RT_DESIGN_RECORD_FUNCTION)
    return false;
  const uint32_t kind = recordVPIKind(unit);
  if (kind == static_cast<uint32_t>(VPIObjectKind::Task) ||
      kind == static_cast<uint32_t>(VPIObjectKind::Function)) {
    sourceOffset = offset;
    return tryPackTableIndex(TableKind::Object, codeUnitObjectIndex,
                             packedSource);
  }
  const uint64_t id = read64(unit + 8);
  uint64_t low = 0, high = database.codeUnitScopeBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    CodeUnitScopeBindingView row(database.data +
                                 database.codeUnitScopeBindings +
                                 middle * kCodeUnitScopeBindingSize);
    if (row.getCodeUnitID() < id)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.codeUnitScopeBindingCount)
    return false;
  CodeUnitScopeBindingView row(database.data + database.codeUnitScopeBindings +
                               low * kCodeUnitScopeBindingSize);
  if (row.getCodeUnitID() != id)
    return false;
  packedSource = row.getSourceIndexAndTable();
  return packedObjectReferenceOffset(database, packedSource, sourceOffset);
}

namespace {

// The node pools have globally unique source occurrences. A default cursor
// combines that occurrence with the querying instance binding, without an
// image row per instance. Ordinary expression cursors retain their root index.
bool definitionDefaultForNode(const Database &database, uint32_t globalNode,
                              uint32_t &rootIndex, uint32_t &ordinal,
                              const uint8_t *&root, const uint8_t *&recipe) {
  for (uint32_t index = 0; index != database.expressionRootBindingCount;
       ++index) {
    const uint8_t *candidate = expressionRoot(database, index);
    const uint8_t *type = expressionTemplate(database, candidate);
    if (!isDefinitionDefault(candidate) || !type)
      continue;
    uint32_t first = read32(type + 4);
    if (globalNode >= first &&
        uint64_t{globalNode} - first < read32(type + 8)) {
      rootIndex = index;
      ordinal = globalNode - first;
      root = candidate;
      recipe = type;
      return true;
    }
  }
  return false;
}

} // namespace
bool design::expressionForCursor(const Database &database, uint64_t cursor,
                                 uint32_t &rootIndex, uint32_t &ordinal,
                                 const uint8_t *&root, const uint8_t *&recipe,
                                 const uint8_t *&node,
                                 uint32_t *outDefaultBinding) {
  if (outDefaultBinding)
    *outDefaultBinding = UINT32_MAX;
  uint32_t payload = 0, context = 0;
  if (!decodeVirtualToken(cursor, kVirtualMemberTag, context, payload))
    return false;
  uint32_t domain = payload & kExpressionPayloadDomainMask;
  if (domain == kExpressionPayloadDomainMask) {
    if (!definitionDefaultForNode(database,
                                  payload & ~kExpressionPayloadDomainMask,
                                  rootIndex, ordinal, root, recipe))
      return false;
    uint32_t scope = 0, memberIndex = 0;
    const uint8_t *member = nullptr;
    if (!virtualMemberForCursor(
            database, virtualToken(kVirtualMemberTag, context, read32(root)),
            scope, memberIndex, member))
      return false;
    if (outDefaultBinding)
      *outDefaultBinding = context;
  } else {
    rootIndex = context;
    if (domain != kExpressionCursorFlag ||
        !(root = expressionRoot(database, rootIndex)) ||
        isDefinitionDefault(root) ||
        !(recipe = expressionTemplate(database, root)))
      return false;
    ordinal = payload & ~kExpressionCursorFlag;
  }
  node = expressionNode(database, recipe, ordinal);
  return node != nullptr;
}

bool design::expressionContext(const Database &database, const uint8_t *root,
                               uint32_t &scope, uint32_t *outKind,
                               uint64_t *outOwner, uint32_t defaultBinding) {
  using talos::reflection::TableKind;
  if (isDefinitionDefault(root)) {
    uint32_t memberIndex = 0;
    const uint8_t *member = nullptr;
    uint64_t cursor =
        virtualToken(kVirtualMemberTag, defaultBinding, read32(root));
    if (defaultBinding == UINT32_MAX ||
        !virtualMemberForCursor(database, cursor, scope, memberIndex, member))
      return false;
    if (outKind)
      *outKind = read16(member + 16);
    if (outOwner)
      *outOwner = cursor;
    return true;
  }
  uint32_t packed = read32(root),
           index = talos::reflection::unpackTableIndex(packed);
  uint64_t offset = 0;
  uint32_t kind = 0;
  switch (talos::reflection::unpackTableIndexKind(packed)) {
  case TableKind::Statement:
    if (index >= database.statementCount)
      return false;
    offset = database.statements + uint64_t{index} * kStatementSize;
    scope = read32(database.data + offset + 12);
    kind = read16(database.data + offset + 36);
    break;
  case TableKind::Object: {
    if (index >= database.objectCount)
      return false;
    offset = database.objects + uint64_t{index} * kObjectSize;
    uint64_t parent = read64(database.data + offset + 16);
    if (!isScopeOffset(database, parent))
      return false;
    scope = (parent - database.scopes) / kScopeSize;
    kind = recordVPIKind(database.data + offset);
    break;
  }
  case TableKind::StaticObject:
    if (index >= database.staticObjectCount)
      return false;
    offset = database.staticObjects + uint64_t{index} * kStaticObjectSize;
    scope = read32(database.data + offset + 8);
    kind = read16(database.data + offset + 28);
    break;
  default:
    return false;
  }
  if (scope >= database.scopeCount)
    return false;
  if (kind == uint32_t(talos::reflection::VPIObjectKind::Port) &&
      read16(root + 12) ==
          uint32_t(talos::reflection::VPIRelationKind::HighConnRel)) {
    uint64_t parent = read64(database.data + database.scopes +
                             uint64_t{scope} * kScopeSize + 16);
    if (!isScopeOffset(database, parent))
      return false;
    scope = (parent - database.scopes) / kScopeSize;
  }
  if (outKind)
    *outKind = kind;
  if (outOwner)
    *outOwner = offset;
  return true;
}

namespace {

struct RegisteredDatabase {
  Database database;
  size_t contextCount = 0;
};

// Descriptor-only reflection calls can share validation with a live context,
// but the descriptor ABI has no cache slot or standalone lifetime token.
// Retain views only while contexts establish that the immutable descriptor and
// image are alive, and remove the final reference during context destruction.
struct DatabaseRegistry {
  std::mutex mutex;
  std::unordered_map<const talos_rt_execution_descriptor_v1 *,
                     RegisteredDatabase>
      databases;
};

DatabaseRegistry &databaseRegistry() {
  static DatabaseRegistry registry;
  return registry;
}

bool sameDatabase(const Database &left, const Database &right) noexcept {
  return left.data == right.data && left.size == right.size &&
         left.profile == right.profile && left.root == right.root &&
         left.scopes == right.scopes && left.scopeCount == right.scopeCount &&
         left.objects == right.objects &&
         left.objectCount == right.objectCount && left.types == right.types &&
         left.typeCount == right.typeCount && left.strings == right.strings &&
         left.stringSize == right.stringSize && left.index == right.index &&
         left.indexCount == right.indexCount &&
         left.statements == right.statements &&
         left.statementCount == right.statementCount &&
         left.statementSites == right.statementSites &&
         left.statementSiteCount == right.statementSiteCount &&
         left.relations == right.relations &&
         left.relationCount == right.relationCount &&
         left.semanticTypes == right.semanticTypes &&
         left.semanticTypeCount == right.semanticTypeCount &&
         left.semanticTypeEdges == right.semanticTypeEdges &&
         left.semanticTypeEdgeCount == right.semanticTypeEdgeCount &&
         left.semanticRootBindings == right.semanticRootBindings &&
         left.semanticRootBindingCount == right.semanticRootBindingCount &&
         left.classTypeBindings == right.classTypeBindings &&
         left.classTypeBindingCount == right.classTypeBindingCount &&
         left.semanticClassBindings == right.semanticClassBindings &&
         left.semanticClassBindingCount == right.semanticClassBindingCount &&
         left.classMemberBindings == right.classMemberBindings &&
         left.classMemberBindingCount == right.classMemberBindingCount &&
         left.modportBindings == right.modportBindings &&
         left.modportBindingCount == right.modportBindingCount &&
         left.mailboxElementBindings == right.mailboxElementBindings &&
         left.mailboxElementBindingCount == right.mailboxElementBindingCount &&
         left.boxTypeBindings == right.boxTypeBindings &&
         left.boxTypeBindingCount == right.boxTypeBindingCount &&
         left.valueElementBindings == right.valueElementBindings &&
         left.valueElementBindingCount == right.valueElementBindingCount &&
         left.eventBindings == right.eventBindings &&
         left.eventBindingCount == right.eventBindingCount &&
         left.eventArrayStorageBindings == right.eventArrayStorageBindings &&
         left.eventArrayStorageBindingCount ==
             right.eventArrayStorageBindingCount &&
         left.threadOriginBindings == right.threadOriginBindings &&
         left.threadOriginBindingCount == right.threadOriginBindingCount &&
         left.callSiteBindings == right.callSiteBindings &&
         left.callSiteBindingCount == right.callSiteBindingCount &&
         left.frameLocalBindings == right.frameLocalBindings &&
         left.frameLocalBindingCount == right.frameLocalBindingCount &&
         left.callDispatchBindings == right.callDispatchBindings &&
         left.callDispatchBindingCount == right.callDispatchBindingCount &&
         left.classDispatchMethodBindings ==
             right.classDispatchMethodBindings &&
         left.classDispatchMethodBindingCount ==
             right.classDispatchMethodBindingCount &&
         left.classDispatchParentBindings ==
             right.classDispatchParentBindings &&
         left.classDispatchParentBindingCount ==
             right.classDispatchParentBindingCount &&
         left.interfaceCallables == right.interfaceCallables &&
         left.interfaceCallableCount == right.interfaceCallableCount &&
         left.interfaceInstances == right.interfaceInstances &&
         left.interfaceInstanceCount == right.interfaceInstanceCount &&
         left.interfaceCallableBindings == right.interfaceCallableBindings &&
         left.interfaceCallableBindingCount ==
             right.interfaceCallableBindingCount &&
         left.interfaceCallBindings == right.interfaceCallBindings &&
         left.interfaceCallBindingCount == right.interfaceCallBindingCount &&
         left.callableSignatureBindings == right.callableSignatureBindings &&
         left.codeUnitScopeBindings == right.codeUnitScopeBindings &&
         left.initializerBindings == right.initializerBindings &&
         left.callableSignatureBindingCount ==
             right.callableSignatureBindingCount &&
         left.codeUnitScopeBindingCount == right.codeUnitScopeBindingCount &&
         left.initializerBindingCount == right.initializerBindingCount &&
         left.expressionRootBindings == right.expressionRootBindings &&
         left.expressionRootBindingCount == right.expressionRootBindingCount &&
         left.expressionTemplates == right.expressionTemplates &&
         left.expressionTemplateCount == right.expressionTemplateCount &&
         left.expressionNodes == right.expressionNodes &&
         left.expressionNodeCount == right.expressionNodeCount &&
         left.expressionOperands == right.expressionOperands &&
         left.expressionOperandCount == right.expressionOperandCount &&
         left.expressionAttributes == right.expressionAttributes &&
         left.expressionAttributeCount == right.expressionAttributeCount &&
         left.expressionAttributeReverse == right.expressionAttributeReverse &&
         left.expressionLeaves == right.expressionLeaves &&
         left.expressionLeafCount == right.expressionLeafCount &&
         left.expressionBoundMembers == right.expressionBoundMembers &&
         left.expressionBoundMemberCount == right.expressionBoundMemberCount &&
         left.expressionLeafShapes == right.expressionLeafShapes &&
         left.expressionLeafShapeCount == right.expressionLeafShapeCount &&
         left.terminalDriverBindings == right.terminalDriverBindings &&
         left.terminalDriverBindingCount == right.terminalDriverBindingCount &&

         left.relationIndices == right.relationIndices &&
         left.relationIndexCount == right.relationIndexCount &&
         left.relationIndexDimensions == right.relationIndexDimensions &&
         left.relationIndexDimensionCount ==
             right.relationIndexDimensionCount &&
         left.relationIndexKeys == right.relationIndexKeys &&
         left.relationIndexKeyCount == right.relationIndexKeyCount &&
         left.relationIndexMembers == right.relationIndexMembers &&
         left.relationIndexMemberCount == right.relationIndexMemberCount &&
         left.fixedProperties == right.fixedProperties &&
         left.fixedPropertyCount == right.fixedPropertyCount &&
         left.resolvedNetRuns == right.resolvedNetRuns &&
         left.resolvedNetRunCount == right.resolvedNetRunCount &&
         left.netDelayRuns == right.netDelayRuns &&
         left.netDelayRunCount == right.netDelayRunCount &&
         left.staticObjects == right.staticObjects &&
         left.staticObjectCount == right.staticObjectCount &&
         left.definitions == right.definitions &&
         left.definitionCount == right.definitionCount &&
         left.definitionBindings == right.definitionBindings &&
         left.definitionBindingCount == right.definitionBindingCount &&
         left.definitionMembers == right.definitionMembers &&
         left.definitionMemberCount == right.definitionMemberCount &&
         left.definitionMemberRelations == right.definitionMemberRelations &&
         left.definitionMemberRelationCount ==
             right.definitionMemberRelationCount &&
         left.definitionMemberRelationTargets ==
             right.definitionMemberRelationTargets &&
         left.definitionMemberRelationTargetCount ==
             right.definitionMemberRelationTargetCount &&
         left.definitionSpecializations == right.definitionSpecializations &&
         left.definitionSpecializationCount ==
             right.definitionSpecializationCount &&
         left.definitionSpecializationBindings ==
             right.definitionSpecializationBindings &&
         left.definitionSpecializationBindingCount ==
             right.definitionSpecializationBindingCount &&
         left.definitionParameterValues == right.definitionParameterValues &&
         left.definitionParameterValueCount ==
             right.definitionParameterValueCount &&
         left.definitionMemberEndpoints == right.definitionMemberEndpoints &&
         left.definitionMemberEndpointCount ==
             right.definitionMemberEndpointCount &&
         left.definitionMemberInstanceRelations ==
             right.definitionMemberInstanceRelations &&
         left.definitionMemberInstanceRelationCount ==
             right.definitionMemberInstanceRelationCount &&
         left.definitionMemberInstanceRelationTargets ==
             right.definitionMemberInstanceRelationTargets &&
         left.definitionMemberInstanceRelationTargetCount ==
             right.definitionMemberInstanceRelationTargetCount &&
         left.definitionMemberInstanceRelationInverses ==
             right.definitionMemberInstanceRelationInverses &&
         left.definitionMemberInstanceRelationInverseCount ==
             right.definitionMemberInstanceRelationInverseCount &&
         left.frozenValues == right.frozenValues &&
         left.frozenValueCount == right.frozenValueCount &&
         left.frozenValueBindings == right.frozenValueBindings &&
         left.frozenValueBindingCount == right.frozenValueBindingCount &&
         left.frozenValuePayload == right.frozenValuePayload &&
         left.frozenValuePayloadSize == right.frozenValuePayloadSize &&
         left.stateBitCount == right.stateBitCount &&
         left.validated == right.validated;
}

bool registeredDatabase(const talos_rt_execution_descriptor_v1 *execution,
                        Database &database) {
  if (!execution)
    return false;
  DatabaseRegistry &registry = databaseRegistry();
  std::lock_guard<std::mutex> lock(registry.mutex);
  auto found = registry.databases.find(execution);
  if (found == registry.databases.end() ||
      !matchesExecution(found->second.database, execution))
    return false;
  database = found->second.database;
  return true;
}

} // namespace

talos_rt_status
design::loadValidatedDatabase(const talos_rt_execution_descriptor_v1 *execution,
                              Database &database) noexcept {
  TALOS_RT_TRY {
    if (registeredDatabase(execution, database))
      return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
  if (!parseHeader(execution, database))
    return TALOS_RT_INVALID_DESIGN;
  return validateDatabase(database);
}

talos_rt_status talos_rt_initialize_design_database(
    const talos_rt_execution_descriptor_v1 *execution,
    DesignDatabaseCache &cache, uint64_t validatedChecksum) noexcept {
  if (!execution)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    Database database;
    if (validatedChecksum) {
      // The compiler checked the complete immutable image. Verify its bytes,
      // profile and table bounds before publishing the same view as a host
      // descriptor that passed full validation.
      if (!parseHeader(execution, database) ||
          read64(database.data + offsetof(DatabaseHeader, checksum)) !=
              validatedChecksum)
        return TALOS_RT_INVALID_DESIGN;
    } else if (talos_rt_status status =
                   loadValidatedDatabase(execution, database);
               status != TALOS_RT_OK) {
      return status;
    }
    database.validated = true;
    cache = database;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

talos_rt_status talos_rt_register_design_database(
    const talos_rt_execution_descriptor_v1 *execution,
    const DesignDatabaseCache &cache) noexcept {
  if (!matchesExecution(cache, execution))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    DatabaseRegistry &registry = databaseRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto [entry, inserted] = registry.databases.try_emplace(execution);
    if (inserted)
      entry->second.database = cache;
    else if (!sameDatabase(entry->second.database, cache))
      return TALOS_RT_INVALID_DESIGN;
    if (entry->second.contextCount == std::numeric_limits<size_t>::max()) {
      if (inserted)
        registry.databases.erase(entry);
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    ++entry->second.contextCount;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

void talos_rt_unregister_design_database(
    const talos_rt_execution_descriptor_v1 *execution) noexcept {
  if (!execution)
    return;
  TALOS_RT_TRY {
    DatabaseRegistry &registry = databaseRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto found = registry.databases.find(execution);
    if (found == registry.databases.end())
      return;
    if (found->second.contextCount > 1) {
      --found->second.contextCount;
      return;
    }
    registry.databases.erase(found);
  }
  TALOS_RT_CATCH_ALL {
    // Context teardown cannot recover from a registry synchronization failure.
  }
}

std::optional<uint32_t> talos_rt_vpi_user_task_slot_count(
    const talos_rt_execution_descriptor_v1 &execution) noexcept {
  if (!(execution.flags & TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE))
    return 0;
  Database database;
  if (!parseHeader(&execution, database))
    return std::nullopt;
  using namespace talos::reflection;
  uint32_t count = 0;
  for (uint64_t index = 0; index != database.callSiteBindingCount; ++index) {
    CallSiteBindingView binding(database.data + database.callSiteBindings +
                                index * kCallSiteBindingSize);
    if ((binding.getFlags() & callSiteUserSystemTask) &&
        binding.getReserved() != count++)
      return std::nullopt;
  }
  return count;
}

bool talos_rt_checked_design_record(
    const talos_rt_execution_descriptor_v1 *execution, uint64_t offset,
    const uint8_t *&record, uint32_t &kind) noexcept {
  TALOS_RT_TRY {
    Database database;
    return loadValidatedDatabase(execution, database) == TALOS_RT_OK &&
           getRecord(database, offset, record, kind);
  }
  TALOS_RT_CATCH_ALL { return false; }
}
