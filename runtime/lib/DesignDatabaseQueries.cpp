//===- DesignDatabaseQueries.cpp - Design queries -------------------------===//
//
// Design hierarchy, type, semantic type, source and name queries, and their C
// entry points.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseShared.h"

using namespace talos::runtime::design;

namespace {

uint32_t descriptorKind(uint32_t recordKind) {
  switch (recordKind) {
  case TALOS_RT_DESIGN_RECORD_SCOPE:
    return TALOS_RT_DESCRIPTOR_SCOPE;
  case TALOS_RT_DESIGN_RECORD_STORAGE:
    return TALOS_RT_DESCRIPTOR_STORAGE;
  case TALOS_RT_DESIGN_RECORD_NET:
    return TALOS_RT_DESCRIPTOR_NET;
  case TALOS_RT_DESIGN_RECORD_DRIVER:
    return TALOS_RT_DESCRIPTOR_DRIVER;
  case TALOS_RT_DESIGN_RECORD_PROCESS:
    return TALOS_RT_DESCRIPTOR_PROCESS;
  case TALOS_RT_DESIGN_RECORD_FUNCTION:
    return TALOS_RT_DESCRIPTOR_FUNCTION;
  case TALOS_RT_DESIGN_RECORD_PORT:
    return TALOS_RT_DESCRIPTOR_PORT;
  case TALOS_RT_DESIGN_RECORD_STATIC_OBJECT:
    return TALOS_RT_DESCRIPTOR_INVALID;
  default:
    return TALOS_RT_DESCRIPTOR_INVALID;
  }
}

talos_rt_status mapInvalidDatabase(talos_rt_status status,
                                   talos_rt_status invalidStatus) noexcept {
  return status == TALOS_RT_INVALID_DESIGN ? invalidStatus : status;
}

talos_rt_status designRoot(const Database &database,
                           talos_rt_design_cursor_v1 *outCursor) {
  outCursor->offset = database.root;
  return TALOS_RT_OK;
}

} // namespace

talos_rt_status design::designParent(const Database &database,
                                     talos_rt_design_cursor_v1 cursor,
                                     talos_rt_design_cursor_v1 *outCursor) {
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0,
           defaultBinding = UINT32_MAX;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (expressionForCursor(database, cursor.offset, expressionRootIndex,
                          expressionOrdinal, root, recipe, node,
                          &defaultBinding)) {
    uint32_t scope = 0;
    if (!expressionContext(database, root, scope, nullptr, nullptr,
                           defaultBinding))
      return TALOS_RT_INVALID_DESIGN;
    outCursor->offset = database.scopes + uint64_t{scope} * kScopeSize;
    return TALOS_RT_OK;
  }

  uint32_t scopeIndex = 0;
  uint32_t memberIndex = 0;
  const uint8_t *member = nullptr;
  bool refObject = false;
  if (virtualMemberForCursor(database, cursor.offset, scopeIndex, memberIndex,
                             member, nullptr, nullptr, &refObject)) {
    if (refObject) {
      *outCursor = {};
      return TALOS_RT_EOF;
    }
    outCursor->offset = database.scopes + uint64_t{scopeIndex} * kScopeSize;
    return TALOS_RT_OK;
  }
  if (isStaticObjectOffset(database, cursor.offset)) {
    uint32_t scope = read32(database.data + cursor.offset + 8);
    if (scope == UINT32_MAX) {
      *outCursor = {};
      return TALOS_RT_EOF;
    }
    outCursor->offset = database.scopes + uint64_t{scope} * kScopeSize;
    return TALOS_RT_OK;
  }
  const uint8_t *record;
  uint32_t kind;
  if (!getRecord(database, cursor.offset, record, kind) ||
      (kind != TALOS_RT_DESIGN_RECORD_SCOPE &&
       !isObjectOffset(database, cursor.offset)))
    return TALOS_RT_INVALID_HANDLE;
  outCursor->offset = read64(record + 16);
  return outCursor->offset == 0 ? TALOS_RT_EOF : TALOS_RT_OK;
}

namespace {

talos_rt_status designChild(const Database &database,
                            talos_rt_design_cursor_v1 cursor,
                            talos_rt_design_cursor_v1 *outCursor) {
  const uint8_t *record;
  uint32_t kind;
  if (!getRecord(database, cursor.offset, record, kind) ||
      kind != TALOS_RT_DESIGN_RECORD_SCOPE)
    return TALOS_RT_INVALID_HANDLE;
  outCursor->offset = read64(record + 24);
  return outCursor->offset == 0 ? TALOS_RT_EOF : TALOS_RT_OK;
}

talos_rt_status designChildAt(const Database &database,
                              talos_rt_design_cursor_v1 cursor, uint64_t index,
                              talos_rt_design_cursor_v1 *outCursor) {
  const uint8_t *record;
  uint32_t kind;
  if (!getRecord(database, cursor.offset, record, kind) ||
      kind != TALOS_RT_DESIGN_RECORD_SCOPE)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t child = read64(record + 24);
  for (uint64_t ordinal = 0; ordinal != index && child != 0; ++ordinal) {
    const uint8_t *childRecord;
    uint32_t childKind;
    if (!getRecord(database, child, childRecord, childKind) ||
        childKind == TALOS_RT_DESIGN_RECORD_TYPE)
      return TALOS_RT_INVALID_DESIGN;
    child = nextOffset(childRecord, childKind);
  }
  outCursor->offset = child;
  return child == 0 ? TALOS_RT_EOF : TALOS_RT_OK;
}

talos_rt_status designSibling(const Database &database,
                              talos_rt_design_cursor_v1 cursor,
                              talos_rt_design_cursor_v1 *outCursor) {
  const uint8_t *record;
  uint32_t kind;
  if (!getRecord(database, cursor.offset, record, kind) ||
      kind == TALOS_RT_DESIGN_RECORD_TYPE)
    return TALOS_RT_INVALID_HANDLE;
  outCursor->offset = nextOffset(record, kind);
  return outCursor->offset == 0 ? TALOS_RT_EOF : TALOS_RT_OK;
}

talos_rt_status designLookup(const Database &database, const uint8_t *name,
                             uint64_t nameSize,
                             talos_rt_design_cursor_v1 *outCursor) {
  uint64_t wantedHash = nameHash(name, nameSize);
  uint64_t low = 0, high = database.indexCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    uint64_t hash =
        read64(database.data + database.index + middle * kIndexSize);
    if (hash < wantedHash)
      low = middle + 1;
    else
      high = middle;
  }
  for (uint64_t index = low; index != database.indexCount; ++index) {
    const uint8_t *entry = database.data + database.index + index * kIndexSize;
    if (read64(entry) != wantedHash)
      break;
    std::string_view candidate;
    if (!getString(database, read64(entry + 8), candidate))
      return TALOS_RT_INVALID_DESIGN;
    if (candidate.size() == nameSize &&
        (nameSize == 0 || std::memcmp(candidate.data(), name, nameSize) == 0)) {
      outCursor->offset = read64(entry + 16);
      return TALOS_RT_OK;
    }
  }
  // Shared declarations do not duplicate full hierarchical strings or index
  // rows per instance. Resolve their exact scope prefix and declaration name.
  for (uint32_t index = 0; index != database.definitionBindingCount; ++index) {
    const uint8_t *binding = database.data + database.definitionBindings +
                             uint64_t{index} * kDefinitionBindingSize;
    uint32_t packed = read32(binding);
    if (talos::reflection::unpackTableIndexKind(packed) !=
        talos::reflection::TableKind::Scope)
      continue;
    const uint8_t *scope =
        database.data + database.scopes +
        uint64_t{talos::reflection::unpackTableIndex(packed)} * kScopeSize;
    std::string_view prefix;
    if (!getString(database, read64(scope + 40), prefix) ||
        nameSize <= prefix.size() || name[prefix.size()] != '.' ||
        std::memcmp(name, prefix.data(), prefix.size()) != 0)
      continue;
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{read32(binding + 4)} * kDefinitionSize;
    for (uint32_t ordinal = 0; ordinal != read32(definition + 20); ++ordinal) {
      uint32_t memberIndex = read32(definition + 16) + ordinal;
      const uint8_t *member = database.data + database.definitionMembers +
                              uint64_t{memberIndex} * kDefinitionMemberSize;
      using Kind = talos::reflection::VPIObjectKind;
      if (read16(member + 16) != static_cast<uint16_t>(Kind::Parameter) &&
          read16(member + 16) != static_cast<uint16_t>(Kind::TypeParameter))
        continue;
      std::string_view local;
      if (!getString(database, database.strings + read32(member), local))
        return TALOS_RT_INVALID_DESIGN;
      if (local.size() == nameSize - prefix.size() - 1 &&
          std::memcmp(local.data(), name + prefix.size() + 1, local.size()) ==
              0) {
        outCursor->offset = virtualToken(kVirtualMemberTag, index, memberIndex);
        return TALOS_RT_OK;
      }
    }
  }
  outCursor->offset = 0;
  return TALOS_RT_INVALID_HANDLE;
}

talos_rt_status designInfo(const Database &database,
                           talos_rt_design_cursor_v1 cursor,
                           talos_rt_design_info_v1 *outInfo) {
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (expressionForCursor(database, cursor.offset, expressionRootIndex,
                          expressionOrdinal, root, recipe, node)) {
    *outInfo = {};
    outInfo->kind = TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    if (read32(node + 4) != UINT32_MAX &&
        semanticPackedBitWidth(database, read32(node + 4),
                               &outInfo->bit_width) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    return TALOS_RT_OK;
  }

  uint32_t scopeIndex = 0;
  uint32_t memberIndex = 0;
  uint32_t specializationIndex = UINT32_MAX;
  const uint8_t *member = nullptr;
  bool refObject = false;
  if (virtualMemberForCursor(database, cursor.offset, scopeIndex, memberIndex,
                             member, nullptr, &specializationIndex,
                             &refObject)) {
    *outInfo = {};
    uint16_t exactKind =
        refObject
            ? static_cast<uint16_t>(talos::reflection::VPIObjectKind::RefObj)
            : read16(member + 16);
    outInfo->kind = exactKind == static_cast<uint16_t>(
                                     talos::reflection::VPIObjectKind::IODecl)
                        ? TALOS_RT_DESIGN_RECORD_PORT
                        : TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    if (!refObject &&
        exactKind ==
            static_cast<uint16_t>(talos::reflection::VPIObjectKind::IODecl)) {
      uint16_t direction = read16(member + 18);
      outInfo->capabilities = static_cast<uint32_t>(direction)
                              << TALOS_RT_DESIGN_CAP_IO_DIRECTION_SHIFT;
      switch (direction) {
      case 1:
        outInfo->capabilities |= TALOS_RT_DESIGN_CAP_PORT_INPUT;
        break;
      case 2:
        outInfo->capabilities |= TALOS_RT_DESIGN_CAP_PORT_OUTPUT;
        break;
      case 3:
        outInfo->capabilities |=
            TALOS_RT_DESIGN_CAP_PORT_INPUT | TALOS_RT_DESIGN_CAP_PORT_OUTPUT;
        break;
      default:
        break;
      }
    }
    if (!refObject &&
        (exactKind == static_cast<uint16_t>(
                          talos::reflection::VPIObjectKind::Parameter) ||
         exactKind == static_cast<uint16_t>(
                          talos::reflection::VPIObjectKind::TypeParameter))) {
      uint16_t flags = read16(member + 18);
      if (flags & kDefinitionParameterRange)
        outInfo->capabilities |= TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE;
      if (flags & kDefinitionParameterDefaultUnavailable)
        outInfo->capabilities |=
            TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT;
    }
    if (!refObject && definitionAssignment(member) &&
        (read16(member + 18) & kDefinitionParameterDefaultUnavailable))
      outInfo->capabilities |=
          TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS;
    uint32_t semanticType = 0;
    if (findDefinitionMemberSemanticRoot(database, specializationIndex,
                                         memberIndex, semanticType)) {
      const uint8_t *semantic = database.data + database.semanticTypes +
                                uint64_t{semanticType} * kSemanticTypeSize;
      outInfo->bit_width = read64(semantic + 48);
      outInfo->range_left = readI64(semantic + 32);
      outInfo->range_right = readI64(semantic + 40);
      uint32_t encodedSemantic = read32(semantic);
      uint32_t semanticKind = encodedSemantic & UINT32_C(0xff);
      if (outInfo->bit_width == 0 &&
          (semanticKind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
           semanticKind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
           semanticKind == TALOS_RT_DESIGN_SEMANTIC_REG ||
           (encodedSemantic & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0)) {
        uint64_t distance =
            outInfo->range_left >= outInfo->range_right
                ? static_cast<uint64_t>(outInfo->range_left) -
                      static_cast<uint64_t>(outInfo->range_right)
                : static_cast<uint64_t>(outInfo->range_right) -
                      static_cast<uint64_t>(outInfo->range_left);
        if (distance != UINT64_MAX)
          outInfo->bit_width = distance + 1;
      }
      if (outInfo->bit_width == 0)
        switch (semanticKind) {
        case TALOS_RT_DESIGN_SEMANTIC_BYTE:
          outInfo->bit_width = 8;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
          outInfo->bit_width = 16;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_INT:
        case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
        case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
          outInfo->bit_width = 32;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
        case TALOS_RT_DESIGN_SEMANTIC_TIME:
        case TALOS_RT_DESIGN_SEMANTIC_REAL:
        case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
          outInfo->bit_width = 64;
          break;
        default:
          break;
        }
    }
    outInfo->handle = {TALOS_RT_DESCRIPTOR_INVALID, 0, cursor.offset};
    return TALOS_RT_OK;
  }
  if (isStaticObjectOffset(database, cursor.offset)) {
    const uint8_t *record = database.data + cursor.offset;
    *outInfo = {};
    outInfo->kind = TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    outInfo->capabilities = compactStaticCapabilities(record);
    uint16_t exactKind = read16(record + 28);
    if (exactKind == uint16_t(talos::reflection::VPIObjectKind::IODecl)) {
      // Both standalone and shared IO declaration views expose port shape.
      outInfo->kind = TALOS_RT_DESIGN_RECORD_PORT;
      outInfo->capabilities |=
          uint32_t(read16(record + 30) & talos::reflection::staticIODirectionMask)
          << TALOS_RT_DESIGN_CAP_IO_DIRECTION_SHIFT;
      uint32_t packed = 0, root = 0;
      if (!packedObjectReferenceForCursor(database, cursor.offset, packed) ||
          !findSemanticRootBinding(database, packed, root))
        return TALOS_RT_INVALID_DESIGN;
      const uint8_t *type =
          database.data + database.semanticTypes + uint64_t{root} * kSemanticTypeSize;
      outInfo->range_left = readI64(type + 32);
      outInfo->range_right = readI64(type + 40);
      semanticPackedBitWidth(database, root, &outInfo->bit_width);
    }
    const auto *descriptor = talos::reflection::findVPIObjectKind(exactKind);
    if (read32(record + 16) != 0 && descriptor &&
        (descriptor->families &
         talos::reflection::vpiFamilyMask(
             talos::reflection::VPIObjectFamily::Typespec)) != 0)
      outInfo->capabilities |= TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC;
    outInfo->handle = {TALOS_RT_DESCRIPTOR_INVALID, 0, read64(record)};
    if (exactKind == uint16_t(talos::reflection::VPIObjectKind::ModPath) ||
        exactKind == uint16_t(talos::reflection::VPIObjectKind::Tchk) ||
        (outInfo->capabilities & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL))
      return TALOS_RT_OK;
    uint32_t packedSource = 0;
    VPIFrozenValue frozen{};
    if (packedObjectReferenceForCursor(database, cursor.offset, packedSource) &&
        findFrozenValue(database, packedSource, frozen) &&
        !talos::reflection::isVPIPrimitiveTiming(frozen.kindAndFlags))
      outInfo->bit_width = frozen.bitWidth;
    return TALOS_RT_OK;
  }
  const uint8_t *record;
  uint32_t kind;
  if (!getRecord(database, cursor.offset, record, kind) ||
      kind == TALOS_RT_DESIGN_RECORD_TYPE)
    return TALOS_RT_INVALID_HANDLE;
  *outInfo = {};
  outInfo->kind = kind;
  outInfo->capabilities = read32(record + 4);
  outInfo->handle = {descriptorKind(kind), 0, read64(record + 8)};
  if (kind != TALOS_RT_DESIGN_RECORD_SCOPE) {
    outInfo->type_offset = read64(record + 48);
    outInfo->bit_width = read64(record + 56);
    outInfo->range_left = readI64(record + 64);
    outInfo->range_right =
        kind == TALOS_RT_DESIGN_RECORD_PROCESS ? 0 : readI64(record + 72);
  }
  if (kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT) {
    // Class-owned parameters use full records to retain their distinct
    // lexical and specialization identities, with the same frozen value
    // metadata as compact parameters and no executable storage type.
    uint32_t packedSource = 0;
    VPIFrozenValue frozen{};
    if (packedObjectReferenceForCursor(database, cursor.offset, packedSource) &&
        findFrozenValue(database, packedSource, frozen) &&
        !talos::reflection::isVPIPrimitiveTiming(frozen.kindAndFlags))
      outInfo->bit_width = frozen.bitWidth;
  }
  return TALOS_RT_OK;
}

talos_rt_status designTypeInfo(const Database &database,
                               talos_rt_design_cursor_v1 cursor,
                               talos_rt_design_type_info_v1 *outInfo) {
  const uint8_t *record;
  uint32_t recordKind;
  if (!getRecord(database, cursor.offset, record, recordKind) ||
      recordKind != TALOS_RT_DESIGN_RECORD_TYPE)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t encoded = read32(record + 4);
  *outInfo = {};
  outInfo->kind = encoded & UINT32_C(0xff);
  outInfo->flags = encoded >> 8;
  outInfo->bit_width = read64(record + 8);
  outInfo->range_left = readI64(record + 16);
  outInfo->range_right = readI64(record + 24);
  outInfo->element_type.offset = read64(record + 32);
  outInfo->first_child.offset = read64(record + 40);
  outInfo->child_count = read64(record + 48);
  if (outInfo->kind == TALOS_RT_DESIGN_TYPE_FIELD)
    outInfo->ordinal = read64(record + 56);
  if (outInfo->kind == TALOS_RT_DESIGN_TYPE_UNION)
    outInfo->tag_bits = read64(record + 56);
  outInfo->packed_offset = read64(record + 64);
  return TALOS_RT_OK;
}

talos_rt_status designTypeChild(const Database &database,
                                talos_rt_design_cursor_v1 cursor,
                                uint64_t index,
                                talos_rt_design_cursor_v1 *outCursor) {
  const uint8_t *record;
  uint32_t recordKind;
  if (!getRecord(database, cursor.offset, record, recordKind) ||
      recordKind != TALOS_RT_DESIGN_RECORD_TYPE)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t count = read64(record + 48);
  if (index >= count) {
    outCursor->offset = 0;
    return TALOS_RT_EOF;
  }
  uint64_t child = read64(record + 40) + index * kTypeSize;
  if (!isTypeOffset(database, child) ||
      (read32(database.data + child + 4) & UINT32_C(0xff)) !=
          TALOS_RT_DESIGN_TYPE_FIELD)
    return TALOS_RT_INVALID_DESIGN;
  outCursor->offset = child;
  return TALOS_RT_OK;
}

talos_rt_status designSemanticRoot(const Database &database,
                                   talos_rt_design_cursor_v1 object,
                                   talos_rt_design_cursor_v1 *outCursor) {
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0;
  const uint8_t *expressionRootRecord = nullptr, *recipe = nullptr,
                *node = nullptr;
  if (expressionForCursor(database, object.offset, expressionRootIndex,
                          expressionOrdinal, expressionRootRecord, recipe,
                          node)) {
    if (read32(node + 4) == UINT32_MAX) {
      *outCursor = {};
      return TALOS_RT_EOF;
    }
    outCursor->offset = uint64_t{read32(node + 4)} + 1;
    return TALOS_RT_OK;
  }

  uint32_t scopeIndex = 0;
  uint32_t memberIndex = 0;
  uint32_t specializationIndex = UINT32_MAX;
  const uint8_t *member = nullptr;
  if (virtualMemberForCursor(database, object.offset, scopeIndex, memberIndex,
                             member, nullptr, &specializationIndex)) {
    uint32_t root = UINT32_MAX;
    if (!findDefinitionMemberSemanticRoot(database, specializationIndex,
                                          memberIndex, root)) {
      outCursor->offset = 0;
      return TALOS_RT_EOF;
    }
    outCursor->offset = uint64_t{root} + 1;
    return TALOS_RT_OK;
  }
  uint32_t packedObject = 0;
  if (!packedObjectReferenceForCursor(database, object.offset, packedObject))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t root = UINT32_MAX;
  if (!findSemanticRootBinding(database, packedObject, root)) {
    outCursor->offset = 0;
    return TALOS_RT_EOF;
  }
  if (root >= database.semanticTypeCount)
    return TALOS_RT_INVALID_DESIGN;
  outCursor->offset = uint64_t{root} + 1;
  return TALOS_RT_OK;
}

talos_rt_status
designSemanticTypeInfo(const Database &database,
                       talos_rt_design_cursor_v1 cursor,
                       talos_rt_design_semantic_type_info_v1 *outInfo) {
  if (cursor.offset == 0 || cursor.offset > database.semanticTypeCount)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *record = database.data + database.semanticTypes +
                          (cursor.offset - 1) * kSemanticTypeSize;
  uint32_t encoded = read32(record);
  *outInfo = {};
  outInfo->kind = encoded & UINT32_C(0xff);
  outInfo->flags =
      encoded &
      (TALOS_RT_DESIGN_SEMANTIC_SIGNED | TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
       TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE | TALOS_RT_DESIGN_SEMANTIC_TAGGED |
       TALOS_RT_DESIGN_SEMANTIC_SOFT | TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX |
       TALOS_RT_DESIGN_SEMANTIC_PROJECTED);
  outInfo->public_vpi_kind =
      (encoded & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
      TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
  outInfo->first_edge = read32(record + 4);
  outInfo->edge_count = read32(record + 8);
  uint32_t aliasObject = read32(record + 12);
  uint32_t identityTarget = read32(record + 16);
  auto setObjectReference = [&](uint32_t packed,
                                talos_rt_design_cursor_v1 &result) {
    if (packed == UINT32_MAX) {
      result.offset = 0;
      return true;
    }
    return packedObjectReferenceOffset(database, packed, result.offset);
  };
  if (!setObjectReference(aliasObject, outInfo->alias_object) ||
      !setObjectReference(identityTarget, outInfo->identity_target))
    return TALOS_RT_INVALID_DESIGN;
  auto setString = [&](uint32_t relative, const uint8_t *&data,
                       uint64_t &size) {
    if (relative == 0) {
      data = nullptr;
      size = 0;
      return true;
    }
    std::string_view text;
    if (!getString(database, database.strings + relative, text))
      return false;
    data = reinterpret_cast<const uint8_t *>(text.data());
    size = text.size();
    return true;
  };
  if (!setString(read32(record + 20), outInfo->name, outInfo->name_size) ||
      !setString(read32(record + 24), outInfo->modport, outInfo->modport_size))
    return TALOS_RT_INVALID_DESIGN;
  outInfo->queue_bound = read32(record + 28);
  outInfo->range_left = readI64(record + 32);
  outInfo->range_right = readI64(record + 40);
  outInfo->bit_width = read64(record + 48);
  outInfo->tag_bits = read64(record + 56);
  return TALOS_RT_OK;
}

talos_rt_status
designSemanticTypeEdge(const Database &database,
                       talos_rt_design_cursor_v1 cursor, uint64_t index,
                       talos_rt_design_semantic_type_edge_v1 *outEdge) {
  if (cursor.offset == 0 || cursor.offset > database.semanticTypeCount)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *type = database.data + database.semanticTypes +
                        (cursor.offset - 1) * kSemanticTypeSize;
  uint32_t first = read32(type + 4);
  uint32_t count = read32(type + 8);
  if (index >= count)
    return TALOS_RT_EOF;
  const uint8_t *edge =
      database.data + database.semanticTypeEdges +
      uint64_t{first + static_cast<uint32_t>(index)} * kSemanticTypeEdgeSize;
  *outEdge = {};
  outEdge->child.offset = uint64_t{read32(edge)} + 1;
  uint32_t roleAndFlags = read32(edge + 4);
  outEdge->role = roleAndFlags & UINT32_C(0xff);
  outEdge->flags = roleAndFlags >> 8;
  outEdge->ordinal = read32(edge + 8);
  uint32_t name = read32(edge + 12);
  if (name != 0) {
    std::string_view text;
    if (!getString(database, database.strings + name, text))
      return TALOS_RT_INVALID_DESIGN;
    outEdge->name = reinterpret_cast<const uint8_t *>(text.data());
    outEdge->name_size = text.size();
  }
  outEdge->packed_offset = read64(edge + 16);
  return TALOS_RT_OK;
}

talos_rt_status designName(const Database &database,
                           talos_rt_design_cursor_v1 cursor,
                           const uint8_t **outData, uint64_t *outSize) {
  uint32_t scopeIndex = 0;
  uint32_t memberIndex = 0;
  const uint8_t *member = nullptr;
  if (virtualMemberForCursor(database, cursor.offset, scopeIndex, memberIndex,
                             member)) {
    std::string_view name;
    if (read32(member) &&
        !getString(database, database.strings + read32(member), name))
      return TALOS_RT_INVALID_DESIGN;
    *outData = reinterpret_cast<const uint8_t *>(name.data());
    *outSize = name.size();
    return TALOS_RT_OK;
  }
  if (isStatementOffset(database, cursor.offset)) {
    const uint8_t *statement = database.data + cursor.offset;
    uint32_t relative = read32(statement + 24);
    if (relative == 0) {
      *outData = nullptr;
      *outSize = 0;
      return TALOS_RT_OK;
    }
    std::string_view name;
    if (!getString(database, database.strings + relative, name))
      return TALOS_RT_INVALID_HANDLE;
    *outData = reinterpret_cast<const uint8_t *>(name.data());
    *outSize = name.size();
    return TALOS_RT_OK;
  }
  if (isStaticObjectOffset(database, cursor.offset)) {
    uint32_t relative = read32(database.data + cursor.offset + 16);
    if (relative == 0) {
      *outData = nullptr;
      *outSize = 0;
      return TALOS_RT_OK;
    }
    std::string_view name;
    if (!getString(database, database.strings + relative, name))
      return TALOS_RT_INVALID_HANDLE;
    *outData = reinterpret_cast<const uint8_t *>(name.data());
    *outSize = name.size();
    return TALOS_RT_OK;
  }
  const uint8_t *record;
  uint32_t kind;
  std::string_view name;
  if (!getRecord(database, cursor.offset, record, kind) ||
      !getString(
          database,
          read64(record + (kind == TALOS_RT_DESIGN_RECORD_TYPE ? 72 : 40)),
          name))
    return TALOS_RT_INVALID_HANDLE;
  *outData = reinterpret_cast<const uint8_t *>(name.data());
  *outSize = name.size();
  return TALOS_RT_OK;
}

} // namespace

talos_rt_status
talos_rt_cached_design_root(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designRoot(*database, outCursor) : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status
talos_rt_cached_design_parent(const talos_rt_context *context,
                              talos_rt_design_cursor_v1 cursor,
                              talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designParent(*database, cursor, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_design_child(const talos_rt_context *context,
                             talos_rt_design_cursor_v1 cursor,
                             talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designChild(*database, cursor, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_child_at(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designChildAt(*database, cursor, index, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_design_sibling(const talos_rt_context *context,
                               talos_rt_design_cursor_v1 cursor,
                               talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designSibling(*database, cursor, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_design_lookup(const talos_rt_context *context,
                              const uint8_t *name, uint64_t nameSize,
                              talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor || (nameSize != 0 && !name))
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designLookup(*database, name, nameSize, outCursor)
                  : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status
talos_rt_cached_design_info(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 cursor,
                            talos_rt_design_info_v1 *outInfo) noexcept {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designInfo(*database, cursor, outInfo)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_type_info(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_type_info_v1 *outInfo) noexcept {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designTypeInfo(*database, cursor, outInfo)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_type_child(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designTypeChild(*database, cursor, index, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_semantic_root(
    const talos_rt_context *context, talos_rt_design_cursor_v1 object,
    talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designSemanticRoot(*database, object, outCursor)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_semantic_type_info(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_semantic_type_info_v1 *outInfo) noexcept {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designSemanticTypeInfo(*database, cursor, outInfo)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_design_semantic_bit_width(const talos_rt_context *context,
                                          talos_rt_design_cursor_v1 cursor,
                                          uint64_t *outWidth) noexcept {
  if (!outWidth)
    return TALOS_RT_INVALID_ARGUMENT;
  *outWidth = 0;
  const Database *database = cachedDatabase(context);
  if (!database || cursor.offset == 0 ||
      cursor.offset > database->semanticTypeCount)
    return TALOS_RT_INVALID_HANDLE;
  return semanticPackedBitWidth(
      *database, static_cast<uint32_t>(cursor.offset - 1), outWidth);
}

talos_rt_status talos_rt_cached_design_semantic_type_edge(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_semantic_type_edge_v1 *outEdge) noexcept {
  if (!outEdge)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designSemanticTypeEdge(*database, cursor, index, outEdge)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_design_source(const talos_rt_context *context,
                                              talos_rt_design_cursor_v1 cursor,
                                              const uint8_t **outFile,
                                              uint64_t *outFileSize,
                                              uint32_t *outLine,
                                              uint32_t *outColumn) noexcept {
  if (!outFile || !outFileSize || !outLine || !outColumn)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  const uint8_t *record = nullptr;
  uint32_t kind = 0;
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t fileOffset = 0;
  uint32_t line = 0;
  uint32_t column = 0;
  uint32_t virtualScope = 0;
  uint32_t virtualMember = 0;
  const uint8_t *memberRecord = nullptr;
  if (virtualMemberForCursor(*database, cursor.offset, virtualScope,
                             virtualMember, memberRecord)) {
    uint32_t relative = read32(memberRecord + 4);
    fileOffset = relative == 0 ? 0 : database->strings + relative;
    line = read32(memberRecord + 8);
    column = read32(memberRecord + 12);
  } else if (isStatementOffset(*database, cursor.offset)) {
    record = database->data + cursor.offset;
    uint32_t relative = read32(record + 20);
    fileOffset = relative == 0 ? 0 : database->strings + relative;
    line = read32(record + 28);
    column = read32(record + 32);
  } else if (isStaticObjectOffset(*database, cursor.offset)) {
    record = database->data + cursor.offset;
    uint32_t relative = read32(record + 12);
    fileOffset = relative == 0 ? 0 : database->strings + relative;
    line = read32(record + 20);
    column = read32(record + 24);
  } else if (getRecord(*database, cursor.offset, record, kind) &&
             kind != TALOS_RT_DESIGN_RECORD_TYPE) {
    fileOffset =
        read64(record + (kind == TALOS_RT_DESIGN_RECORD_SCOPE ? 48 : 32));
    uint64_t lineColumn =
        read64(record + (kind == TALOS_RT_DESIGN_RECORD_SCOPE ? 56 : 88));
    line = static_cast<uint32_t>(lineColumn >> 32);
    column = static_cast<uint32_t>(lineColumn);
  } else {
    uint32_t rootIndex = 0, ordinal = 0;
    const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
    if (!expressionForCursor(*database, cursor.offset, rootIndex, ordinal, root,
                             recipe, node))
      return TALOS_RT_INVALID_HANDLE;
    using Kind = talos::reflection::VPIObjectKind;
    auto expressionKind = static_cast<Kind>(read16(node));
    if (expressionKind != Kind::EventControl &&
        expressionKind != Kind::DelayControl &&
        !talos::reflection::isVPILexicalFunctionCall(
            uint32_t(expressionKind)) &&
        !isClockingReferenceNode(node))
      return TALOS_RT_INVALID_HANDLE;
    uint32_t relative = read32(node + 16);
    fileOffset = relative == UINT32_MAX ? 0 : database->strings + relative;
    line = read32(node + 20);
    column = read32(node + 24);
  }
  if (fileOffset == 0) {
    *outFile = nullptr;
    *outFileSize = 0;
  } else {
    std::string_view file;
    if (!getString(*database, fileOffset, file))
      return TALOS_RT_INVALID_DESIGN;
    *outFile = reinterpret_cast<const uint8_t *>(file.data());
    *outFileSize = file.size();
  }
  *outLine = line;
  *outColumn = column;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_design_name(const talos_rt_context *context,
                                            talos_rt_design_cursor_v1 cursor,
                                            const uint8_t **outData,
                                            uint64_t *outSize) noexcept {
  if (!outData || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designName(*database, cursor, outData, outSize)
                  : TALOS_RT_INVALID_HANDLE;
}

extern "C" talos_rt_status
talos_rt_v1_design_validate(const talos_rt_execution_descriptor_v1 *execution) {
  TALOS_RT_TRY {
    Database database;
    return loadValidatedDatabase(execution, database);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_design_root(const talos_rt_execution_descriptor_v1 *execution,
                        talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return status;
  return designRoot(database, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_child(const talos_rt_execution_descriptor_v1 *execution,
                         talos_rt_design_cursor_v1 cursor,
                         talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designChild(database, cursor, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_child_at(const talos_rt_execution_descriptor_v1 *execution,
                            talos_rt_design_cursor_v1 cursor, uint64_t index,
                            talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designChildAt(database, cursor, index, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_sibling(const talos_rt_execution_descriptor_v1 *execution,
                           talos_rt_design_cursor_v1 cursor,
                           talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designSibling(database, cursor, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_lookup(const talos_rt_execution_descriptor_v1 *execution,
                          const uint8_t *name, uint64_t nameSize,
                          talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor || (nameSize != 0 && !name))
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return status;
  return designLookup(database, name, nameSize, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_info(const talos_rt_execution_descriptor_v1 *execution,
                        talos_rt_design_cursor_v1 cursor,
                        talos_rt_design_info_v1 *outInfo) {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designInfo(database, cursor, outInfo);
}

extern "C" talos_rt_status
talos_rt_v1_design_type_info(const talos_rt_execution_descriptor_v1 *execution,
                             talos_rt_design_cursor_v1 cursor,
                             talos_rt_design_type_info_v1 *outInfo) {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designTypeInfo(database, cursor, outInfo);
}

extern "C" talos_rt_status
talos_rt_v1_design_type_child(const talos_rt_execution_descriptor_v1 *execution,
                              talos_rt_design_cursor_v1 cursor, uint64_t index,
                              talos_rt_design_cursor_v1 *outCursor) {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designTypeChild(database, cursor, index, outCursor);
}

extern "C" talos_rt_status
talos_rt_v1_design_name(const talos_rt_execution_descriptor_v1 *execution,
                        talos_rt_design_cursor_v1 cursor,
                        const uint8_t **outData, uint64_t *outSize) {
  if (!outData || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  Database database;
  talos_rt_status status = loadValidatedDatabase(execution, database);
  if (status != TALOS_RT_OK)
    return mapInvalidDatabase(status, TALOS_RT_INVALID_HANDLE);
  return designName(database, cursor, outData, outSize);
}
