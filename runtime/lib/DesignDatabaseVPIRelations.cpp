//===- DesignDatabaseVPIRelations.cpp - VPI relation queries --------------===//
//
// VPI relation queries: relation ranges, targets and indexes, array members,
// and the expression, use and connection queries built on them, with their C
// entry points.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseShared.h"

using namespace talos::runtime::design;

bool design::findDefinitionBinding(const Database &database,
                                   uint32_t scopeIndex, uint32_t &definition,
                                   uint32_t &specialization,
                                   uint32_t *bindingIndex) {
  uint32_t packedSource = 0;
  if (!talos::reflection::tryPackTableIndex(talos::reflection::TableKind::Scope,
                                            scopeIndex, packedSource))
    return false;
  uint64_t low = 0;
  uint64_t high = database.definitionBindingCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *binding = database.data + database.definitionBindings +
                             middle * kDefinitionBindingSize;
    if (read32(binding) < packedSource)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.definitionBindingCount)
    return false;
  const uint8_t *binding = database.data + database.definitionBindings +
                           low * kDefinitionBindingSize;
  if (read32(binding) != packedSource)
    return false;
  definition = read32(binding + 4);
  specialization = read32(binding + 8);
  if (bindingIndex)
    *bindingIndex = static_cast<uint32_t>(low);
  return true;
}

bool design::isDefinitionMemberInventory(
    const talos::reflection::VPITraversalDescriptor &edge) {
  using namespace talos::reflection;
  return edge.automaticRelation == VPIAutomaticRelation::DefinitionMember ||
         (edge.mode == VPITraversalMode::Iterate &&
          edge.automaticRelation == VPIAutomaticRelation::DirectChild &&
          (edge.selector == static_cast<uint32_t>(VPIObjectKind::Parameter) ||
           edge.selector ==
               static_cast<uint32_t>(VPIObjectKind::TypeParameter) ||
           edge.selector == static_cast<uint32_t>(VPIObjectKind::ParamAssign)));
}

uint32_t design::definitionEndpointCount(const Database &database,
                                         const uint8_t *definition,
                                         uint32_t limit) {
  uint32_t first = read32(definition + 16);
  uint32_t count = std::min(read32(definition + 20), limit);
  uint32_t result = 0;
  for (uint32_t index = 0; index != count; ++index) {
    const uint8_t *member = database.data + database.definitionMembers +
                            uint64_t{first + index} * kDefinitionMemberSize;
    result += definitionAssignment(member) ||
              read16(member + 16) ==
                  uint32_t(talos::reflection::VPIObjectKind::IODecl);
  }
  return result;
}

namespace {

bool relationKeyAtMost(const talos::reflection::RelationView &relation,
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
             relation.getSourceKindAndTable()) <= iterate;
}

} // namespace

uint64_t design::upperBoundRelation(const Database &database, uint64_t low,
                                    talos::reflection::TableKind table,
                                    uint32_t sourceIndex, uint16_t selector,
                                    bool iterate) {
  uint64_t high = database.relationCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (relationKeyAtMost(relationAt(database, middle), table, sourceIndex,
                          selector, iterate))
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

namespace {

uint32_t boundExpressionAttributes(const Database &database, uint32_t root,
                                   uint32_t node, bool upper) {
  std::pair key{root, node};
  uint32_t low = 0, high = database.expressionAttributeCount;
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    auto entry = expressionAttributeAt(database, middle);
    std::pair current{entry.getRoot(), entry.getNode()};
    if (current < key || (upper && current == key))
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

uint32_t expressionAttributeForObject(const Database &database,
                                      uint32_t object) {
  auto reverseRow = [&](uint32_t index) {
    return read32(database.data + database.expressionAttributeReverse +
                  uint64_t{index} * sizeof(uint32_t));
  };
  uint32_t low = 0, high = database.expressionAttributeCount;
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    if (expressionAttributeAt(database, reverseRow(middle)).getObject() <
        object)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.expressionAttributeCount)
    return UINT32_MAX;
  uint32_t row = reverseRow(low);
  return expressionAttributeAt(database, row).getObject() == object
             ? row
             : UINT32_MAX;
}

// Case items group labels; the LRM simple-expression Use target is the
// enclosing case statement, using the existing containment identity.
bool expressionUseOwner(const Database &database, const uint8_t *root,
                        uint32_t &kind, uint64_t &offset) {
  uint32_t scope = 0;
  if (!expressionContext(database, root, scope, &kind, &offset))
    return false;
  using Kind = talos::reflection::VPIObjectKind;
  if (kind != uint32_t(Kind::CaseItem))
    return true;
  if (!isStatementOffset(database, offset))
    return false;
  uint32_t parent = read32(database.data + offset + 16);
  if (parent >= database.statementCount)
    return false;
  offset = database.statements + uint64_t{parent} * kStatementSize;
  kind = read16(database.data + offset + 36);
  return kind == uint32_t(Kind::Case);
}

} // namespace

// A function declaration leaf has no value type. Its shape carries the exact
// scope of the written call in the otherwise unused semantic word.
bool design::lexicalCallScope(const Database &database, uint32_t packed,
                              uint64_t &scope, uint32_t &kind) {
  using namespace talos::reflection;
  auto table = unpackTableIndexKind(packed);
  uint32_t index = unpackTableIndex(packed);
  if (table == TableKind::Scope) {
    if (index >= database.scopeCount)
      return false;
    scope = database.scopes + uint64_t{index} * kScopeSize;
  } else if (!packedFrameLocalScopeOffset(database, packed, scope)) {
    return false;
  }
  kind = table == TableKind::Statement
             ? read16(database.data + scope + 36)
             : objectReferenceVPIKind(database, scope);
  const auto *edge = findVPITraversal(uint32_t(VPIObjectKind::FuncCall),
                                      uint32_t(VPIRelationKind::ScopeRel),
                                      VPITraversalMode::Handle);
  return vpiObjectSetContains(edge->targets, kind);
}

// A nested interface/program is the immediate instance, while vpiModule
// follows the enclosing scope chain to a module (37.10 details 2 and 3).
bool design::enclosingInstance(const Database &database, uint32_t scope,
                               bool requireModule, uint64_t &offset,
                               uint32_t &kind) {
  if (scope >= database.scopeCount)
    return false;
  offset = database.scopes + uint64_t{scope} * kScopeSize;
  using Kind = talos::reflection::VPIObjectKind;
  for (;;) {
    kind = recordVPIKind(database.data + offset);
    if (kind == uint32_t(Kind::Module) ||
        (!requireModule &&
         (kind == uint32_t(Kind::Interface) ||
          kind == uint32_t(Kind::Program) || kind == uint32_t(Kind::Package))))
      return true;
    offset = read64(database.data + offset + 16);
    if (!isScopeOffset(database, offset))
      return false;
  }
}

namespace {

bool expressionInstance(const Database &database, const uint8_t *root,
                        bool requireModule, uint64_t &offset, uint32_t &kind,
                        uint32_t defaultBinding = UINT32_MAX) {
  uint32_t scope = 0;
  return expressionContext(database, root, scope, nullptr, nullptr,
                           defaultBinding) &&
         enclosingInstance(database, scope, requireModule, offset, kind);
}

} // namespace
bool design::expressionLeaf(const Database &database, const uint8_t *root,
                            uint32_t ordinal, ExpressionLeafInfo &out,
                            uint32_t defaultBinding) {
  uint64_t index = uint64_t{read32(root + 8)} + ordinal;
  if (index >= database.expressionLeafCount)
    return false;
  uint32_t encoded = read32(database.data + database.expressionLeaves +
                            index * kExpressionLeafSize);
  if (encoded == UINT32_MAX)
    if (const uint8_t *recipe = expressionTemplate(database, root))
      if (const uint8_t *shape = expressionOperandShape(
              database, recipe, kExpressionOperandLeafFlag | ordinal);
          shape && !read16(shape + 4)) {
        out = {}; // Private built-in call metadata has no declaration target.
        return true;
      }
  uint32_t tag = encoded >> 30, payload = encoded & ((UINT32_C(1) << 30) - 1);
  if (tag == 1 || tag == 3) {
    uint32_t packed = 0;
    if (!talos::reflection::tryPackTableIndex(
            tag == 1 ? talos::reflection::TableKind::Object
                     : talos::reflection::TableKind::StaticObject,
            payload, packed) ||
        !packedObjectReferenceOffset(database, packed, out.cursor))
      return false;
    out.kind = objectReferenceVPIKind(database, out.cursor);
    if (out.kind == uint32_t(talos::reflection::VPIObjectKind::SequenceDecl) ||
        out.kind == uint32_t(talos::reflection::VPIObjectKind::Function) ||
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::InstanceObjects, out.kind) ||
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::InstanceArrayObjects,
            out.kind)) {
      out.semantic = UINT32_MAX;
      return true;
    }
    if (findSemanticRootBinding(database, packed, out.semantic))
      return true;
    // A match-item call (a task or void function) has no result type.
    out.semantic = UINT32_MAX;
    return talos::reflection::isVPIAssertionFormal(out.kind) ||
           talos::reflection::isVPIMatchCall(out.kind);
  }
  uint32_t binding = 0, memberIndex = payload;
  if (tag == 0) {
    uint32_t scope = 0, definition = 0, specialization = 0;
    if (!expressionContext(database, root, scope, nullptr, nullptr,
                           defaultBinding) ||
        !findDefinitionBinding(database, scope, definition, specialization,
                               &binding))
      return false;
  } else {
    if (payload >= database.expressionBoundMemberCount)
      return false;
    const uint8_t *pair = database.data + database.expressionBoundMembers +
                          uint64_t{payload} * kExpressionBoundMemberSize;
    binding = read32(pair);
    memberIndex = read32(pair + 4);
    using namespace talos::reflection;
    if (memberIndex == expressionWholeInstance) {
      if (expressionTemplate(database, root) ||
          binding >= database.definitionBindingCount)
        return false;
      const uint8_t *instance = database.data + database.definitionBindings +
                                uint64_t{binding} * kDefinitionBindingSize;
      uint32_t packedScope = read32(instance);
      if (unpackTableIndexKind(packedScope) != TableKind::Scope ||
          unpackTableIndex(packedScope) >= database.scopeCount)
        return false;
      out.cursor = database.scopes +
                   uint64_t{unpackTableIndex(packedScope)} * kScopeSize;
      out.kind = recordVPIKind(database.data + out.cursor);
      out.semantic = UINT32_MAX;
      return vpiObjectSetContains(VPIObjectSetID::DefinitionInstanceObjects,
                                  out.kind);
    }
  }
  out.cursor = virtualToken(kVirtualMemberTag, binding, memberIndex);
  uint32_t scope = 0, checkedMember = 0, specialization = 0;
  const uint8_t *member = nullptr;
  if (!virtualMemberForCursor(database, out.cursor, scope, checkedMember,
                              member, nullptr, &specialization) ||
      !findDefinitionMemberSemanticRoot(database, specialization, checkedMember,
                                        out.semantic))
    return false;
  out.kind = read16(member + 16);
  return true;
}

// Elaboration constancy is a syntactic property. Unknown/out-of-range constant
// indices remain constant even when they do not currently denote an object.
bool design::isZeroReplicationNode(const uint8_t *node) {
  return node && read32(node + 4) == UINT32_MAX &&
         talos::reflection::isVPIZeroReplication(read16(node), read16(node + 2),
                                                 read32(node + 28));
}

bool design::expressionOperandIsConstant(const Database &database,
                                         const uint8_t *root,
                                         const uint8_t *recipe,
                                         uint32_t operand, bool authoredDelay) {
  TALOS_RT_TRY {
    std::vector<uint32_t> pending{operand};
    while (!pending.empty()) {
      uint32_t current = pending.back();
      pending.pop_back();
      if (current & kExpressionOperandLeafFlag) {
        ExpressionLeafInfo leaf;
        if (!expressionLeaf(database, root,
                            current & ~kExpressionOperandLeafFlag, leaf) ||
            !talos::reflection::isVPIConstantDeclaration(leaf.kind))
          return false;
        continue;
      }
      const uint8_t *expression = expressionNode(database, recipe, current);
      if (!expression)
        return false;
      auto kind =
          static_cast<talos::reflection::VPIObjectKind>(read16(expression));
      if (kind == talos::reflection::VPIObjectKind::Constant) {
        if (authoredDelay && read32(expression + 4) == UINT32_MAX)
          return false;
        continue;
      }
      if (kind == talos::reflection::VPIObjectKind::LetExpr) {
        if (read32(expression + 4) == UINT32_MAX || read32(expression + 12) < 2)
          return false;
        // IEEE 1800-2023 11.12. Constancy depends on the substituted body.
        uint64_t expansion =
            uint64_t{read32(recipe + 12)} + read32(expression + 8);
        pending.push_back(read32(database.data + database.expressionOperands +
                                 expansion * kExpressionOperandSize));
        continue;
      }
      bool delayList = authoredDelay && current == 0 &&
                       kind == talos::reflection::VPIObjectKind::Operation &&
                       read16(expression + 2) ==
                           talos::reflection::vpiPathDelayListOperation;
      if ((kind != talos::reflection::VPIObjectKind::Operation &&
           kind != talos::reflection::VPIObjectKind::PartSelect &&
           kind != talos::reflection::VPIObjectKind::IndexedPartSelect &&
           !talos::reflection::isVPIBitSelection(uint32_t(kind))) ||
          (!delayList && read32(expression + 4) == UINT32_MAX &&
           !isZeroReplicationNode(expression)))
        return false;
      uint64_t first = uint64_t{read32(recipe + 12)} + read32(expression + 8);
      uint32_t start = 0, end = read32(expression + 12);
      if (!authoredDelay &&
          kind == talos::reflection::VPIObjectKind::Operation &&
          read16(expression + 2) == talos::reflection::vpiMinTypMaxOperation) {
        start = talos::reflection::vpiMinTypMaxOperand(read32(expression + 28));
        if (start >= end)
          return false;
        end = start + 1;
      }
      for (uint32_t child = start; child != end; ++child)
        pending.push_back(read32(database.data + database.expressionOperands +
                                 (first + child) * kExpressionOperandSize));
    }
    return true;
  }
  TALOS_RT_CATCH_ALL { return false; }
}

namespace {

bool expressionOperandTarget(const Database &database, uint32_t rootIndex,
                             uint32_t operand, uint64_t &cursor, uint32_t &kind,
                             uint32_t defaultBinding = UINT32_MAX) {
  const uint8_t *root = expressionRoot(database, rootIndex);
  const uint8_t *recipe = root ? expressionTemplate(database, root) : nullptr;
  if (!root)
    return false;
  if (operand & kExpressionOperandLeafFlag) {
    ExpressionLeafInfo leaf;
    uint32_t ordinal = operand & ~kExpressionOperandLeafFlag;
    if (ordinal >= (recipe ? read32(recipe + 20) : 1) ||
        !expressionLeaf(database, root, ordinal, leaf, defaultBinding) ||
        !leaf.kind)
      return false;
    cursor = leaf.cursor;
    kind = leaf.kind;
    return true;
  }
  const uint8_t *node =
      recipe ? expressionNode(database, recipe, operand) : nullptr;
  if (!node)
    return false;
  if (isDefinitionDefault(root)) {
    uint32_t scope = 0;
    if (!expressionContext(database, root, scope, nullptr, nullptr,
                           defaultBinding))
      return false;
    cursor = virtualToken(kVirtualMemberTag, defaultBinding,
                          kExpressionPayloadDomainMask |
                              (read32(recipe + 4) + operand));
  } else
    cursor = virtualToken(kVirtualMemberTag, rootIndex,
                          kExpressionCursorFlag | operand);
  kind = read16(node);
  return true;
}

talos_rt_status designVPIRelationIndex(const Database &database,
                                       talos_rt_design_cursor_v1 source,
                                       VPIRelationIndexInfo *outInfo) {
  *outInfo = {};
  if (!isObjectOffset(database, source.offset))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t objectIndex =
      static_cast<uint32_t>((source.offset - database.objects) / kObjectSize);
  uint32_t low = 0;
  uint32_t high = static_cast<uint32_t>(database.relationIndexCount);
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *record = database.data + database.relationIndices +
                            uint64_t{middle} * kRelationIndexSize;
    if (read32(record) < objectIndex)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.relationIndexCount)
    return TALOS_RT_EOF;
  const uint8_t *record = database.data + database.relationIndices +
                          uint64_t{low} * kRelationIndexSize;
  if (read32(record) != objectIndex)
    return TALOS_RT_EOF;
  uint64_t elementCount = read64(database.data + database.objects +
                                 uint64_t{objectIndex} * kObjectSize + 56);
  outInfo->firstDimension = read32(record + 4);
  outInfo->dimensionCount = read16(record + 8);
  outInfo->sparse = read16(record + 10) != 0;
  outInfo->firstKey = read32(record + 12);
  outInfo->firstOrdinalKey = read32(record + 16);
  outInfo->elementCount = static_cast<uint32_t>(elementCount);
  return TALOS_RT_OK;
}

talos_rt_status designVPIRelationIndexDimension(
    const Database &database, const VPIRelationIndexInfo &info,
    uint32_t dimension, int64_t *outLeft, int64_t *outRight) {
  if (info.sparse || dimension >= info.dimensionCount ||
      info.firstDimension > database.relationIndexDimensionCount ||
      dimension >= database.relationIndexDimensionCount - info.firstDimension)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *record =
      database.data + database.relationIndexDimensions +
      uint64_t{info.firstDimension + dimension} * kRelationIndexDimensionSize;
  *outLeft = readI64(record);
  *outRight = readI64(record + 8);
  return TALOS_RT_OK;
}

talos_rt_status designVPIRelationIndexKey(const Database &database,
                                          const VPIRelationIndexInfo &info,
                                          int64_t index, uint32_t *outOrdinal) {
  if (!info.sparse || info.firstKey > database.relationIndexKeyCount ||
      info.elementCount > database.relationIndexKeyCount - info.firstKey)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t low = 0;
  uint32_t high = info.elementCount;
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *record =
        database.data + database.relationIndexKeys +
        uint64_t{info.firstKey + middle} * kRelationIndexKeySize;
    if (readI64(record) < index)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == info.elementCount)
    return TALOS_RT_EOF;
  const uint8_t *record = database.data + database.relationIndexKeys +
                          uint64_t{info.firstKey + low} * kRelationIndexKeySize;
  if (readI64(record) != index)
    return TALOS_RT_EOF;
  *outOrdinal = read32(record + 8);
  return TALOS_RT_OK;
}

talos_rt_status
designVPIRelationIndexOrdinalKey(const Database &database,
                                 const VPIRelationIndexInfo &info,
                                 uint32_t ordinal, int64_t *outIndex) {
  if (!info.sparse || ordinal >= info.elementCount ||
      info.firstOrdinalKey > database.relationIndexKeyCount ||
      info.elementCount > database.relationIndexKeyCount - info.firstOrdinalKey)
    return TALOS_RT_INVALID_HANDLE;
  const uint8_t *record =
      database.data + database.relationIndexKeys +
      uint64_t{info.firstOrdinalKey + ordinal} * kRelationIndexKeySize;
  if (read32(record + 8) != ordinal)
    return TALOS_RT_INVALID_DESIGN;
  *outIndex = readI64(record);
  return TALOS_RT_OK;
}

talos_rt_status designVPIArrayMember(const Database &database,
                                     talos_rt_design_cursor_v1 member,
                                     VPIArrayMemberInfo *outInfo) {
  *outInfo = {};
  talos::reflection::TableKind targetTable;
  uint32_t targetIndex = 0;
  if (!relationSourceForCursor(database, member.offset, targetTable,
                               targetIndex) ||
      targetTable == talos::reflection::TableKind::Statement)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t packedTarget = 0;
  if (!talos::reflection::tryPackTableIndex(targetTable, targetIndex,
                                            packedTarget))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t low = 0;
  uint32_t high = static_cast<uint32_t>(database.relationIndexMemberCount);
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *record = database.data + database.relationIndexMembers +
                            uint64_t{middle} * kRelationIndexMemberSize;
    if (read32(record) < packedTarget)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.relationIndexMemberCount)
    return TALOS_RT_EOF;
  const uint8_t *record = database.data + database.relationIndexMembers +
                          uint64_t{low} * kRelationIndexMemberSize;
  if (read32(record) != packedTarget)
    return TALOS_RT_EOF;
  uint32_t relationIndex = read32(record + 4);
  const uint8_t *indexRecord = database.data + database.relationIndices +
                               uint64_t{relationIndex} * kRelationIndexSize;
  uint32_t arrayIndex = read32(indexRecord);
  outInfo->array.offset = database.objects + uint64_t{arrayIndex} * kObjectSize;
  outInfo->arrayType = recordVPIKind(database.data + outInfo->array.offset);
  outInfo->ordinal = read32(record + 8);
  return designVPIRelationIndex(database, outInfo->array, &outInfo->index);
}

bool findDefinitionMemberInstanceInverse(const Database &database,
                                         uint32_t packedPort,
                                         uint16_t forwardSelector,
                                         uint32_t &bindingIndex,
                                         uint32_t &memberIndex) {
  uint32_t low = 0;
  uint32_t high = static_cast<uint32_t>(
      database.definitionMemberInstanceRelationInverseCount);
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *inverse =
        database.data + database.definitionMemberInstanceRelationInverses +
        uint64_t{middle} * kDefinitionMemberInstanceRelationInverseSize;
    uint32_t targetIndex = read32(inverse);
    const uint8_t *target =
        database.data + database.definitionMemberInstanceRelationTargets +
        uint64_t{targetIndex} * kDefinitionMemberInstanceRelationTargetSize;
    if (read32(target) < packedPort)
      low = middle + 1;
    else
      high = middle;
  }
  for (uint32_t inverseIndex = low;
       inverseIndex != database.definitionMemberInstanceRelationInverseCount;
       ++inverseIndex) {
    const uint8_t *inverse =
        database.data + database.definitionMemberInstanceRelationInverses +
        uint64_t{inverseIndex} * kDefinitionMemberInstanceRelationInverseSize;
    uint32_t targetIndex = read32(inverse);
    const uint8_t *target =
        database.data + database.definitionMemberInstanceRelationTargets +
        uint64_t{targetIndex} * kDefinitionMemberInstanceRelationTargetSize;
    if (read32(target) != packedPort)
      break;
    uint32_t relationLow = 0;
    uint32_t relationHigh =
        static_cast<uint32_t>(database.definitionMemberInstanceRelationCount);
    while (relationLow != relationHigh) {
      uint32_t middle = relationLow + (relationHigh - relationLow) / 2;
      const uint8_t *relation =
          database.data + database.definitionMemberInstanceRelations +
          uint64_t{middle} * kDefinitionMemberInstanceRelationSize;
      if (targetIndex >= read32(relation + 12) + read32(relation + 16))
        relationLow = middle + 1;
      else
        relationHigh = middle;
    }
    if (relationLow == database.definitionMemberInstanceRelationCount)
      return false;
    const uint8_t *relation =
        database.data + database.definitionMemberInstanceRelations +
        uint64_t{relationLow} * kDefinitionMemberInstanceRelationSize;
    uint16_t reverseSelector = read16(relation + 8);
    const auto *reverseEdge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj),
        reverseSelector, talos::reflection::VPITraversalMode::Iterate);
    if (!reverseEdge || reverseEdge->inverseSelector != forwardSelector)
      continue;
    uint32_t memberAndFlags = read32(relation + 4);
    if ((memberAndFlags & kVirtualRefObjectFlag) == 0)
      return false;
    bindingIndex = read32(relation);
    memberIndex = memberAndFlags & ~kVirtualRefObjectFlag;
    return true;
  }
  return false;
}

} // namespace

talos_rt_status design::designVPIRelationRange(const Database &database,
                                               talos_rt_design_cursor_v1 source,
                                               uint32_t selector, bool iterate,
                                               VPIRelationRange *outRange) {
  *outRange = {};
  if (selector > UINT16_MAX)
    return TALOS_RT_EOF;
  if (!iterate &&
      selector ==
          uint32_t(talos::reflection::VPIRelationKind::TchkNotifierRel) &&
      isStaticObjectOffset(database, source.offset) &&
      read16(database.data + source.offset + 28) ==
          uint32_t(talos::reflection::VPIObjectKind::Tchk) &&
      (read16(database.data + source.offset + 30) &
       talos::reflection::timingCheckHasNotifier)) {
    auto status = designVPIRelationRange(
        database, source, uint32_t(talos::reflection::VPIRelationKind::ExprRel),
        true, outRange);
    if (status == TALOS_RT_OK) {
      outRange->first += talos::reflection::vpiTimingCheckNotifierOrdinal(
          read16(database.data + source.offset + 30));
      outRange->count = 1;
    }
    return status;
  }
  if (!iterate &&
      selector == uint32_t(talos::reflection::VPIRelationKind::ParentRel) &&
      database.expressionAttributeCount &&
      isStaticObjectOffset(database, source.offset) &&
      read16(database.data + source.offset + 28) ==
          uint32_t(talos::reflection::VPIObjectKind::Attribute)) {
    uint32_t object =
        (source.offset - database.staticObjects) / kStaticObjectSize;
    uint32_t row = expressionAttributeForObject(database, object);
    if (row != UINT32_MAX) {
      outRange->first =
          database.relationCount + database.expressionAttributeCount + row;
      outRange->count = 1;
      return TALOS_RT_OK;
    }
  }
  auto mode = iterate ? talos::reflection::VPITraversalMode::Iterate
                      : talos::reflection::VPITraversalMode::Handle;
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0,
           defaultBinding = UINT32_MAX;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (expressionForCursor(database, source.offset, expressionRootIndex,
                          expressionOrdinal, root, recipe, node,
                          &defaultBinding)) {
    using Kind = talos::reflection::VPIObjectKind;
    using Rel = talos::reflection::VPIRelationKind;
    Kind kind = static_cast<Kind>(read16(node));
    if (talos::reflection::isVPILexicalFunctionCall(uint32_t(kind)) &&
        !iterate && selector == uint32_t(Rel::ScopeRel)) {
      uint64_t first = uint64_t{read32(recipe + 12)} + read32(node + 8);
      uint32_t callee = read32(database.data + database.expressionOperands +
                               first * kExpressionOperandSize);
      const auto *shape = expressionOperandShape(database, recipe, callee);
      if (!shape)
        return TALOS_RT_INVALID_DESIGN;
      uint32_t packed = read32(shape);
      outRange->first = virtualToken(
          kVirtualMemberTag, talos::reflection::unpackTableIndex(packed),
          kExpressionCallScopeRelation |
              uint32_t(talos::reflection::unpackTableIndexKind(packed)));
      outRange->count = 1;
      return TALOS_RT_OK;
    }
    if (iterate && selector == uint32_t(Kind::Attribute)) {
      if (kind != Kind::Operation || defaultBinding != UINT32_MAX ||
          database.expressionAttributeCount == 0)
        return TALOS_RT_EOF;
      uint32_t first = boundExpressionAttributes(database, expressionRootIndex,
                                                 expressionOrdinal, false);
      if (first == database.expressionAttributeCount)
        return TALOS_RT_EOF;
      auto entry = expressionAttributeAt(database, first);
      if (entry.getRoot() != expressionRootIndex ||
          entry.getNode() != expressionOrdinal)
        return TALOS_RT_EOF;
      uint32_t end = boundExpressionAttributes(database, expressionRootIndex,
                                               expressionOrdinal, true);
      outRange->first = database.relationCount + first;
      outRange->count = end - first;
      return TALOS_RT_OK;
    }
    bool matchProjection =
        !isClockingReferenceNode(node) && read32(node + 4) == UINT32_MAX &&
        read32(node + 28) == talos::reflection::expressionMatchProjection;
    bool assertionStructure =
        talos::reflection::isVPIStructuredAssertionExpression(uint32_t(kind));
    if (matchProjection &&
        (!iterate || selector != uint32_t(Rel::MatchItemRel)))
      return TALOS_RT_EOF;
    if (!iterate &&
        ((!assertionStructure && selector == uint32_t(Kind::Module)) ||
         ((!assertionStructure || kind == Kind::SequenceInst) &&
          selector == uint32_t(Rel::InstanceRel)))) {
      uint64_t instance = 0;
      uint32_t instanceKind = 0;
      bool module = selector == uint32_t(Kind::Module);
      if (!expressionInstance(database, root, module, instance, instanceKind,
                              defaultBinding))
        return TALOS_RT_EOF;
      outRange->first =
          defaultBinding == UINT32_MAX
              ? virtualToken(kVirtualMemberTag, expressionRootIndex,
                             module ? kExpressionModuleRelation
                                    : kExpressionInstanceRelation)
              : virtualToken(kVirtualMemberTag, defaultBinding,
                             module ? kDefaultModuleRelation
                                    : kDefaultInstanceRelation);
      outRange->count = 1;
      return TALOS_RT_OK;
    }
    if (!iterate && selector == uint32_t(Rel::ScopeRel) &&
        talos::reflection::isVPIBitSelection(uint32_t(kind)) &&
        talos::reflection::findVPITraversal(uint32_t(kind), selector, mode)) {
      uint64_t first = uint64_t{read32(recipe + 12)} + read32(node + 8);
      uint32_t parent = read32(database.data + database.expressionOperands +
                               first * kExpressionOperandSize);
      talos_rt_design_cursor_v1 declaration{};
      uint32_t parentKind = 0;
      if (!expressionOperandTarget(database, expressionRootIndex, parent,
                                   declaration.offset, parentKind))
        return TALOS_RT_INVALID_DESIGN;
      return designVPIRelationRange(database, declaration, selector, false,
                                    outRange);
    }
    uint32_t child = UINT32_MAX, count = 1;
    if (matchProjection) {
      child = 1;
      count = read32(node + 12) - 1;
    } else if (kind == Kind::Assignment && !iterate) {
      if (selector == uint32_t(Rel::LhsRel))
        child = 0;
      if (selector == uint32_t(Rel::RhsRel) && read32(node + 12) == 2)
        child = 1;
    } else if (assertionStructure) {
      // A built-in call keeps its private value operand first.
      uint32_t privateOperands = kind == Kind::SysFuncCall;
      for (auto slot : talos::reflection::vpiAssertionOperandRanges(
               uint32_t(kind), read32(node + 12) - privateOperands)) {
        if (slot.selector != selector || slot.iterate != iterate)
          continue;
        child = slot.first + privateOperands;
        count = slot.count;
        break;
      }
      if (!count)
        return TALOS_RT_EOF;
    } else if (selector == uint32_t(Rel::OperandRel) && iterate &&
               kind == Kind::Operation) {
      child = 0;
      count = read32(node + 12);
    } else if (kind == Kind::VarSelect ||
               talos::reflection::isVPIBitSelection(uint32_t(kind)) ||
               talos::reflection::isVPIExpressionMember(uint32_t(kind),
                                                        read16(node + 2))) {
      const auto *edge =
          talos::reflection::findVPITraversal(uint32_t(kind), selector, mode);
      if (edge && selector == uint32_t(Rel::ParentRel) && !iterate)
        child = 0;
      else if (edge && selector == uint32_t(Rel::IndexRel) &&
               (kind == Kind::VarSelect ||
                talos::reflection::isVPIBitSelection(uint32_t(kind)))) {
        // 37.19: only an iteration reaches the indices of a[i][j].
        const uint32_t indices = read32(node + 12) - 1;
        if (!iterate && indices != 1)
          return TALOS_RT_EOF;
        child = 1;
        count = indices;
      }
    } else if (!iterate &&
               (kind == Kind::PartSelect || kind == Kind::IndexedPartSelect)) {
      if (selector == uint32_t(Rel::ParentRel))
        child = 0;
      if (selector == uint32_t(kind == Kind::PartSelect ? Rel::LeftRangeRel
                                                        : Rel::BaseExprRel))
        child = 1;
      if (selector == uint32_t(kind == Kind::PartSelect ? Rel::RightRangeRel
                                                        : Rel::WidthExprRel))
        child = 2;
    }
    if (child == UINT32_MAX)
      return TALOS_RT_EOF;
    uint32_t operand = read32(recipe + 12) + read32(node + 8) + child;
    outRange->first =
        defaultBinding == UINT32_MAX
            ? virtualToken(kVirtualMemberTag, expressionRootIndex, operand)
            : virtualToken(kVirtualMemberTag, defaultBinding,
                           kExpressionCursorFlag | operand);
    outRange->count = count;
    return TALOS_RT_OK;
  }
  uint32_t virtualScope = 0;
  uint32_t virtualMember = 0;
  uint32_t virtualBinding = 0;
  const uint8_t *member = nullptr;
  bool virtualRefObject = false;
  if (virtualMemberForCursor(database, source.offset, virtualScope,
                             virtualMember, member, &virtualBinding, nullptr,
                             &virtualRefObject)) {
    uint32_t sourceType =
        virtualRefObject
            ? static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj)
            : read16(member + 16);
    const auto *edge =
        talos::reflection::findVPITraversal(sourceType, selector, mode);
    if (!edge)
      return TALOS_RT_EOF;
    if (!virtualRefObject && !iterate &&
        (sourceType == static_cast<uint32_t>(
                           talos::reflection::VPIObjectKind::Parameter) ||
         sourceType == static_cast<uint32_t>(
                           talos::reflection::VPIObjectKind::TypeParameter) ||
         sourceType ==
             uint32_t(talos::reflection::VPIObjectKind::ParamAssign)) &&
        (selector == static_cast<uint32_t>(
                         talos::reflection::VPIRelationKind::ScopeRel) ||
         selector ==
             static_cast<uint32_t>(talos::reflection::VPIObjectKind::Module) ||
         selector == static_cast<uint32_t>(
                         talos::reflection::VPIRelationKind::InstanceRel))) {
      if (selector == uint32_t(talos::reflection::VPIObjectKind::Module)) {
        uint64_t offset = 0;
        uint32_t kind = 0;
        if (!enclosingInstance(database, virtualScope, true, offset, kind))
          return TALOS_RT_EOF;
        outRange->first = virtualToken(kVirtualMemberTag, virtualBinding,
                                       kDefaultModuleRelation);
        outRange->count = 1;
        return TALOS_RT_OK;
      }
      uint32_t scopeKind = recordVPIKind(database.data + database.scopes +
                                         uint64_t{virtualScope} * kScopeSize);
      if (!talos::reflection::vpiObjectSetContains(edge->targets, scopeKind))
        return TALOS_RT_EOF;
      outRange->first = virtualToken(kVirtualReverseRelationTag, virtualBinding,
                                     virtualMember);
      outRange->count = 1;
      return TALOS_RT_OK;
    }
    if (!virtualRefObject && !iterate &&
        (sourceType == uint32_t(talos::reflection::VPIObjectKind::Parameter) ||
         sourceType ==
             uint32_t(talos::reflection::VPIObjectKind::TypeParameter) ||
         sourceType ==
             uint32_t(talos::reflection::VPIObjectKind::ParamAssign)) &&
        selector == definitionSourceSelector(member)) {
      uint32_t low = 0, high = database.expressionRootBindingCount;
      auto wanted = std::make_tuple(
          virtualMember, uint16_t(selector),
          talos::reflection::expressionRootDefinitionMember, uint32_t{0});
      while (low != high) {
        uint32_t middle = low + (high - low) / 2;
        const uint8_t *candidate = expressionRoot(database, middle);
        auto key =
            std::make_tuple(read32(candidate), read16(candidate + 12),
                            read16(candidate + 14), read32(candidate + 16));
        if (key < wanted)
          low = middle + 1;
        else
          high = middle;
      }
      const uint8_t *candidate = expressionRoot(database, low);
      if (!candidate || read32(candidate) != virtualMember ||
          read16(candidate + 12) != selector ||
          !isDefinitionDefault(candidate) || isConcreteTypeDefault(candidate))
        return TALOS_RT_EOF;
      // Upper zero is reserved for CaseItem groups. Binding+1 keeps their
      // root-group tokens disjoint from contextual default root tokens.
      outRange->first = virtualToken(kVirtualMemberTag, virtualBinding + 1,
                                     kExpressionRootGroupFlag | low);
      outRange->count = 1;
      return TALOS_RT_OK;
    }
    if (virtualRefObject) {
      if (edge->automaticRelation == talos::reflection::VPIAutomaticRelation::
                                         DefinitionMemberInstanceRelation) {
        uint32_t memberAndFlags = kVirtualRefObjectFlag | virtualMember;
        uint16_t compactSelector = static_cast<uint16_t>(selector);
        uint16_t compactMode = iterate ? 1 : 0;
        uint32_t low = 0;
        uint32_t high = static_cast<uint32_t>(
            database.definitionMemberInstanceRelationCount);
        while (low != high) {
          uint32_t middle = low + (high - low) / 2;
          const uint8_t *relation =
              database.data + database.definitionMemberInstanceRelations +
              uint64_t{middle} * kDefinitionMemberInstanceRelationSize;
          auto recordKey =
              std::make_tuple(read32(relation), read32(relation + 4),
                              read16(relation + 8), read16(relation + 10));
          auto wantedKey = std::make_tuple(virtualBinding, memberAndFlags,
                                           compactSelector, compactMode);
          if (recordKey < wantedKey)
            low = middle + 1;
          else
            high = middle;
        }
        if (low == database.definitionMemberInstanceRelationCount)
          return TALOS_RT_EOF;
        const uint8_t *relation =
            database.data + database.definitionMemberInstanceRelations +
            uint64_t{low} * kDefinitionMemberInstanceRelationSize;
        if (read32(relation) != virtualBinding ||
            read32(relation + 4) != memberAndFlags ||
            read16(relation + 8) != compactSelector ||
            read16(relation + 10) != compactMode)
          return TALOS_RT_EOF;
        outRange->first = virtualToken(
            kVirtualForwardRelationTag, virtualBinding,
            kVirtualInstanceRelationTargetFlag | read32(relation + 12));
        outRange->count = read32(relation + 16);
        return TALOS_RT_OK;
      }
      if (edge->automaticRelation ==
          talos::reflection::VPIAutomaticRelation::DefinitionMemberParent) {
        outRange->first = virtualToken(kVirtualReverseRelationTag,
                                       virtualBinding, virtualMember);
        outRange->count = 1;
        return TALOS_RT_OK;
      }
      if (edge->automaticRelation !=
          talos::reflection::VPIAutomaticRelation::DefinitionMemberExpr)
        return TALOS_RT_EOF;
    }
    if (edge->automaticRelation ==
        talos::reflection::VPIAutomaticRelation::DefinitionMemberParent) {
      outRange->first = virtualToken(kVirtualReverseRelationTag, virtualBinding,
                                     virtualMember);
      outRange->count = 1;
      return TALOS_RT_OK;
    }
    bool assignmentLhs =
        !virtualRefObject && definitionAssignment(member) &&
        selector == uint32_t(talos::reflection::VPIRelationKind::LhsRel) &&
        !iterate;
    if (!virtualRefObject && !assignmentLhs &&
        edge->automaticRelation !=
            talos::reflection::VPIAutomaticRelation::DefinitionMemberExpr)
      return TALOS_RT_EOF;
    const uint8_t *binding = database.data + database.definitionBindings +
                             uint64_t{virtualBinding} * kDefinitionBindingSize;
    uint32_t definitionIndex = read32(binding + 4);
    if (definitionIndex >= database.definitionCount)
      return TALOS_RT_INVALID_DESIGN;
    const uint8_t *definition = database.data + database.definitions +
                                uint64_t{definitionIndex} * kDefinitionSize;
    uint32_t firstMember = read32(definition + 16);
    uint32_t memberCount = read32(definition + 20);
    if (virtualMember < firstMember ||
        virtualMember - firstMember >= memberCount)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t endpointIndex =
        read32(binding + 12) +
        definitionEndpointCount(database, definition,
                                virtualMember - firstMember);
    if (endpointIndex >= database.definitionMemberEndpointCount)
      return TALOS_RT_INVALID_DESIGN;
    const uint8_t *endpoint =
        database.data + database.definitionMemberEndpoints +
        uint64_t{endpointIndex} * kDefinitionMemberEndpointSize;
    if (read32(endpoint) == UINT32_MAX)
      return TALOS_RT_EOF;
    uint32_t relationPayload = kVirtualEndpointRelationFlag | endpointIndex;
    if (!virtualRefObject && !assignmentLhs &&
        read16(member + 18) == kVPIIODirectionRef)
      relationPayload = kVirtualRefObjectRelationFlag | virtualMember;
    outRange->first = virtualToken(kVirtualReverseRelationTag, virtualBinding,
                                   relationPayload);
    outRange->count = 1;
    return TALOS_RT_OK;
  }
  talos::reflection::TableKind table;
  uint32_t sourceIndex = 0;
  if (!relationSourceForCursor(database, source.offset, table, sourceIndex))
    return TALOS_RT_INVALID_HANDLE;
  uint16_t compactSelector = static_cast<uint16_t>(selector);

  if (!iterate && table == talos::reflection::TableKind::Object &&
      (compactSelector == static_cast<uint16_t>(
                              talos::reflection::VPIRelationKind::LowConnRel) ||
       compactSelector ==
           static_cast<uint16_t>(
               talos::reflection::VPIRelationKind::HighConnRel))) {
    const uint8_t *record =
        database.data + database.objects + uint64_t{sourceIndex} * kObjectSize;
    uint32_t packedPort = 0;
    uint32_t bindingIndex = 0;
    uint32_t memberIndex = 0;
    if (recordVPIKind(record) ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::Port) &&
        talos::reflection::tryPackTableIndex(table, sourceIndex, packedPort) &&
        findDefinitionMemberInstanceInverse(
            database, packedPort, compactSelector, bindingIndex, memberIndex)) {
      outRange->first =
          virtualToken(kVirtualReverseRelationTag, bindingIndex,
                       kVirtualRefObjectRelationFlag | memberIndex);
      outRange->count = 1;
      return TALOS_RT_OK;
    }
  }

  if (table == talos::reflection::TableKind::Scope) {
    uint16_t sourceType = static_cast<uint16_t>(recordVPIKind(
        database.data + database.scopes + uint64_t{sourceIndex} * kScopeSize));
    const auto *edge =
        talos::reflection::findVPITraversal(sourceType, compactSelector, mode);
    if (!iterate &&
        compactSelector ==
            uint16_t(talos::reflection::VPIRelationKind::GlobalClockingRel)) {
      if (!edge)
        return TALOS_RT_EOF;
      // IEEE 1800-2023 14.14, 37.5 and 37.6. Only local declarations
      // occupy rows. Look for the nearest in the elaborated hierarchy.
      for (uint64_t offset =
               database.scopes + uint64_t{sourceIndex} * kScopeSize;
           offset != database.root && isScopeOffset(database, offset);
           offset = read64(database.data + offset + 16)) {
        uint32_t index = (offset - database.scopes) / kScopeSize;
        uint64_t first =
            lowerBoundRelation(database, table, index, compactSelector, false);
        if (first != database.relationCount &&
            relationMatches(relationAt(database, first), table, index,
                            compactSelector, false)) {
          *outRange = {first, 1};
          return TALOS_RT_OK;
        }
      }
      return TALOS_RT_EOF;
    }
    if (edge && isDefinitionMemberInventory(*edge)) {
      uint32_t definitionIndex = 0;
      uint32_t specializationIndex = 0;
      uint32_t bindingIndex = 0;
      if (!findDefinitionBinding(database, sourceIndex, definitionIndex,
                                 specializationIndex, &bindingIndex))
        goto physicalRelations;
      const uint8_t *definition = database.data + database.definitions +
                                  uint64_t{definitionIndex} * kDefinitionSize;
      uint32_t first = read32(definition + 24);
      uint32_t count = read32(definition + 28);
      uint32_t low = first;
      uint32_t high = first + count;
      while (low != high) {
        uint32_t middle = low + (high - low) / 2;
        const uint8_t *relation =
            database.data + database.definitionMemberRelations +
            uint64_t{middle} * kDefinitionMemberRelationSize;
        if (read16(relation) < compactSelector)
          low = middle + 1;
        else
          high = middle;
      }
      if (low == first + count)
        goto physicalRelations;
      const uint8_t *relation = database.data +
                                database.definitionMemberRelations +
                                uint64_t{low} * kDefinitionMemberRelationSize;
      if (read16(relation) != compactSelector)
        goto physicalRelations;
      outRange->first = virtualToken(kVirtualForwardRelationTag, bindingIndex,
                                     read32(relation + 4));
      outRange->count = read32(relation + 8);
      return TALOS_RT_OK;
    }
  }

physicalRelations: {
  uint32_t packed = 0;
  if (talos::reflection::tryPackTableIndex(table, sourceIndex, packed)) {
    uint32_t low = 0, high = database.expressionRootBindingCount;
    auto wanted = std::make_tuple(packed, uint16_t(selector), uint16_t(mode));
    auto group = [&](const uint8_t *root) {
      return std::make_tuple(read32(root), read16(root + 12),
                             read16(root + 14));
    };
    while (low != high) {
      uint32_t middle = low + (high - low) / 2;
      if (group(expressionRoot(database, middle)) < wanted)
        low = middle + 1;
      else
        high = middle;
    }
    if (low < database.expressionRootBindingCount &&
        group(expressionRoot(database, low)) == wanted) {
      uint32_t end = low + 1;
      while (iterate && end < database.expressionRootBindingCount &&
             group(expressionRoot(database, end)) == wanted)
        ++end;
      outRange->first = iterate
                            ? virtualToken(kVirtualMemberTag, 0,
                                           kExpressionRootGroupFlag | low)
                            : virtualToken(kVirtualMemberTag, low, UINT32_MAX);
      outRange->count = end - low;
      return TALOS_RT_OK;
    }
  }
}
  uint64_t first = lowerBoundRelation(database, table, sourceIndex,
                                      compactSelector, iterate);
  if (first == database.relationCount ||
      !relationMatches(relationAt(database, first), table, sourceIndex,
                       compactSelector, iterate)) {
    using namespace talos::reflection;
    if (!iterate && selector == uint32_t(VPIRelationKind::DelayRel) &&
        table == TableKind::Object &&
        vpiObjectSetContains(VPIObjectSetID::PrimitiveConcreteObjects,
                             objectReferenceVPIKind(database, source.offset))) {
      VPIArrayMemberInfo member{};
      if (designVPIArrayMember(database, source, &member) == TALOS_RT_OK &&
          vpiObjectSetContains(VPIObjectSetID::PrimitiveArrayObjects,
                               member.arrayType))
        // Primitive array members share the declaration's one delay occurrence.
        return designVPIRelationRange(database, member.array, selector, false,
                                      outRange);
    }
    return TALOS_RT_EOF;
  }
  auto relation = relationAt(database, first);
  uint16_t sourceType = talos::reflection::unpackRelationSourceKind(
      relation.getSourceKindAndTable());
  const auto *edge =
      talos::reflection::findVPITraversal(sourceType, selector, mode);
  if (!edge)
    return TALOS_RT_EOF;
  uint64_t end = upperBoundRelation(database, first, table, sourceIndex,
                                    compactSelector, iterate);
  outRange->first = first;
  outRange->count = iterate ? end - first : 1;
  return TALOS_RT_OK;
}

namespace {

talos_rt_status designVPIRelationTarget(const Database &database,
                                        uint64_t relationIndex,
                                        talos_rt_design_cursor_v1 *outCursor,
                                        uint32_t *outType, bool *outStatement) {
  // The attribute table follows physical relations in the relation-index
  // domain. A second range identifies its inverse targets.
  if (relationIndex >= database.relationCount &&
      database.expressionAttributeCount) {
    uint64_t index = relationIndex - database.relationCount;
    if (index < database.expressionAttributeCount) {
      auto entry = expressionAttributeAt(database, index);
      outCursor->offset = database.staticObjects +
                          uint64_t{entry.getObject()} * kStaticObjectSize;
      *outType = uint32_t(talos::reflection::VPIObjectKind::Attribute);
      *outStatement = false;
      return TALOS_RT_OK;
    }
    index -= database.expressionAttributeCount;
    if (index < database.expressionAttributeCount) {
      auto entry = expressionAttributeAt(database, index);
      *outStatement = false;
      return expressionOperandTarget(database, entry.getRoot(), entry.getNode(),
                                     outCursor->offset, *outType)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
  }
  uint32_t bindingIndex = 0;
  uint32_t payload = 0;
  if (decodeVirtualToken(relationIndex, kVirtualMemberTag, bindingIndex,
                         payload)) {
    uint32_t defaultBinding = UINT32_MAX;
    if (payload == kDefaultInstanceRelation ||
        payload == kDefaultModuleRelation) {
      if (bindingIndex >= database.definitionBindingCount)
        return TALOS_RT_INVALID_HANDLE;
      const uint8_t *binding = database.data + database.definitionBindings +
                               uint64_t{bindingIndex} * kDefinitionBindingSize;
      uint32_t packed = read32(binding),
               scope = talos::reflection::unpackTableIndex(packed);
      if (talos::reflection::unpackTableIndexKind(packed) !=
              talos::reflection::TableKind::Scope ||
          scope >= database.scopeCount)
        return TALOS_RT_INVALID_HANDLE;
      if (!enclosingInstance(database, scope, payload == kDefaultModuleRelation,
                             outCursor->offset, *outType))
        return TALOS_RT_INVALID_HANDLE;
      *outStatement = false;
      return TALOS_RT_OK;
    }
    if ((payload & ~uint32_t{3}) == kExpressionCallScopeRelation) {
      uint32_t packed = UINT32_MAX;
      auto table = static_cast<talos::reflection::TableKind>(payload & 3);
      *outStatement = table == talos::reflection::TableKind::Statement;
      return talos::reflection::tryPackTableIndex(table, bindingIndex,
                                                  packed) &&
                     lexicalCallScope(database, packed, outCursor->offset,
                                      *outType)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
    if ((payload & kExpressionPayloadDomainMask) == kExpressionCursorFlag) {
      defaultBinding = bindingIndex;
      uint32_t position = payload & ~kExpressionPayloadDomainMask;
      bool found = false;
      for (uint32_t index = 0; index != database.expressionRootBindingCount;
           ++index) {
        const uint8_t *candidate = expressionRoot(database, index);
        const uint8_t *type = expressionTemplate(database, candidate);
        if (!isDefinitionDefault(candidate) || !type ||
            position < read32(type + 12) ||
            uint64_t{position} - read32(type + 12) >= read32(type + 16))
          continue;
        bindingIndex = index;
        found = true;
        break;
      }
      if (!found)
        return TALOS_RT_INVALID_HANDLE;
      payload = position;
    }
    if ((payload & kExpressionPayloadDomainMask) == kExpressionRootGroupFlag) {
      if (bindingIndex)
        defaultBinding = bindingIndex - 1;
      bindingIndex = payload & ~kExpressionPayloadDomainMask;
      const uint8_t *groupRoot = expressionRoot(database, bindingIndex);
      if (!groupRoot ||
          (defaultBinding == UINT32_MAX ? read16(groupRoot + 14) != 1
                                        : !isDefinitionDefault(groupRoot)))
        return TALOS_RT_INVALID_HANDLE;
      payload = UINT32_MAX;
    }
    const uint8_t *root = expressionRoot(database, bindingIndex);
    const uint8_t *recipe = root ? expressionTemplate(database, root) : nullptr;
    if (!root || (isDefinitionDefault(root) != (defaultBinding != UINT32_MAX)))
      return TALOS_RT_INVALID_HANDLE;
    if (payload == kExpressionUseOwnerRelation) {
      if (!expressionUseOwner(database, root, *outType, outCursor->offset))
        return TALOS_RT_INVALID_HANDLE;
      *outStatement = talos::reflection::unpackTableIndexKind(read32(root)) ==
                      talos::reflection::TableKind::Statement;
      return TALOS_RT_OK;
    }
    if (payload == kExpressionInstanceRelation ||
        payload == kExpressionModuleRelation) {
      *outStatement = false;
      return expressionInstance(database, root,
                                payload == kExpressionModuleRelation,
                                outCursor->offset, *outType)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_HANDLE;
    }
    uint32_t operand = recipe ? 0 : kExpressionOperandLeafFlag;
    if (payload != UINT32_MAX) {
      if (!recipe || payload < read32(recipe + 12) ||
          uint64_t{payload} - read32(recipe + 12) >= read32(recipe + 16))
        return TALOS_RT_INVALID_HANDLE;
      operand = read32(database.data + database.expressionOperands +
                       uint64_t{payload} * kExpressionOperandSize);
    }
    *outStatement = false;
    return expressionOperandTarget(database, bindingIndex, operand,
                                   outCursor->offset, *outType, defaultBinding)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_HANDLE;
  }
  if (decodeVirtualToken(relationIndex, kVirtualForwardRelationTag,
                         bindingIndex, payload)) {
    if ((payload & kVirtualInstanceRelationTargetFlag) != 0) {
      uint32_t targetIndex = payload & ~kVirtualInstanceRelationTargetFlag;
      if (bindingIndex >= database.definitionBindingCount ||
          targetIndex >= database.definitionMemberInstanceRelationTargetCount)
        return TALOS_RT_INVALID_HANDLE;
      const uint8_t *target =
          database.data + database.definitionMemberInstanceRelationTargets +
          uint64_t{targetIndex} * kDefinitionMemberInstanceRelationTargetSize;
      uint32_t packedTarget = read32(target);
      if (!packedObjectReferenceOffset(database, packedTarget,
                                       outCursor->offset))
        return TALOS_RT_INVALID_DESIGN;
      auto table = talos::reflection::unpackTableIndexKind(packedTarget);
      *outStatement = table == talos::reflection::TableKind::Statement;
      *outType = *outStatement
                     ? read16(database.data + outCursor->offset + 36)
                     : recordVPIKind(database.data + outCursor->offset);
      return TALOS_RT_OK;
    }
    if (bindingIndex >= database.definitionBindingCount ||
        payload >= database.definitionMemberRelationTargetCount)
      return TALOS_RT_INVALID_HANDLE;
    const uint8_t *target =
        database.data + database.definitionMemberRelationTargets +
        uint64_t{payload} * kDefinitionMemberRelationTargetSize;
    uint32_t memberIndex = read32(target);
    const uint8_t *member = nullptr;
    uint32_t scopeIndex = 0;
    uint32_t checkedMember = 0;
    uint64_t cursor =
        virtualToken(kVirtualMemberTag, bindingIndex, memberIndex);
    if (!virtualMemberForCursor(database, cursor, scopeIndex, checkedMember,
                                member))
      return TALOS_RT_INVALID_HANDLE;
    outCursor->offset = cursor;
    *outType = read16(member + 16);
    *outStatement = false;
    return TALOS_RT_OK;
  }
  if (decodeVirtualToken(relationIndex, kVirtualReverseRelationTag,
                         bindingIndex, payload)) {
    if ((payload & kVirtualEndpointRelationFlag) != 0) {
      uint32_t endpointIndex = payload & ~kVirtualEndpointRelationFlag;
      if (bindingIndex >= database.definitionBindingCount ||
          endpointIndex >= database.definitionMemberEndpointCount)
        return TALOS_RT_INVALID_HANDLE;
      const uint8_t *endpoint =
          database.data + database.definitionMemberEndpoints +
          uint64_t{endpointIndex} * kDefinitionMemberEndpointSize;
      uint32_t packedTarget = read32(endpoint);
      const uint8_t *binding = database.data + database.definitionBindings +
                               uint64_t{bindingIndex} * kDefinitionBindingSize;
      uint32_t definitionIndex = read32(binding + 4);
      if (definitionIndex >= database.definitionCount)
        return TALOS_RT_INVALID_HANDLE;
      const uint8_t *definition = database.data + database.definitions +
                                  uint64_t{definitionIndex} * kDefinitionSize;
      uint32_t slot = read32(binding + 12);
      const uint8_t *endpointMember = nullptr;
      for (uint32_t ordinal = 0; ordinal != read32(definition + 20);
           ++ordinal) {
        const uint8_t *candidate =
            database.data + database.definitionMembers +
            uint64_t{read32(definition + 16) + ordinal} * kDefinitionMemberSize;
        if (!definitionAssignment(candidate) &&
            read16(candidate + 16) !=
                uint32_t(talos::reflection::VPIObjectKind::IODecl))
          continue;
        if (slot++ == endpointIndex) {
          endpointMember = candidate;
          break;
        }
      }
      if (!endpointMember)
        return TALOS_RT_INVALID_HANDLE;
      if (definitionAssignment(endpointMember)) {
        if (packedTarget >= database.expressionBoundMemberCount)
          return TALOS_RT_INVALID_DESIGN;
        const uint8_t *pair =
            database.data + database.expressionBoundMembers +
            uint64_t{packedTarget} * kExpressionBoundMemberSize;
        outCursor->offset =
            virtualToken(kVirtualMemberTag, read32(pair), read32(pair + 4));
        *outType = definitionSourceKind(endpointMember);
        *outStatement = false;
        return TALOS_RT_OK;
      }
      if (packedTarget == UINT32_MAX ||
          !packedObjectReferenceOffset(database, packedTarget,
                                       outCursor->offset))
        return TALOS_RT_INVALID_DESIGN;
      auto table = talos::reflection::unpackTableIndexKind(packedTarget);
      *outStatement = table == talos::reflection::TableKind::Statement;
      *outType = *outStatement
                     ? read16(database.data + outCursor->offset + 36)
                     : recordVPIKind(database.data + outCursor->offset);
      return TALOS_RT_OK;
    }
    if ((payload & kVirtualRefObjectRelationFlag) != 0) {
      uint32_t memberIndex = payload & ~kVirtualRefObjectRelationFlag;
      const uint8_t *member = nullptr;
      uint32_t scopeIndex = 0;
      uint32_t checkedMember = 0;
      uint64_t cursor = virtualToken(kVirtualMemberTag, bindingIndex,
                                     kVirtualRefObjectFlag | memberIndex);
      if (!virtualMemberForCursor(database, cursor, scopeIndex, checkedMember,
                                  member) ||
          read16(member + 16) !=
              static_cast<uint16_t>(talos::reflection::VPIObjectKind::IODecl) ||
          read16(member + 18) != kVPIIODirectionRef)
        return TALOS_RT_INVALID_HANDLE;
      outCursor->offset = cursor;
      *outType =
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj);
      *outStatement = false;
      return TALOS_RT_OK;
    }
    const uint8_t *member = nullptr;
    uint32_t scopeIndex = 0;
    uint32_t checkedMember = 0;
    uint64_t cursor = virtualToken(kVirtualMemberTag, bindingIndex, payload);
    if (!virtualMemberForCursor(database, cursor, scopeIndex, checkedMember,
                                member))
      return TALOS_RT_INVALID_HANDLE;
    outCursor->offset = database.scopes + uint64_t{scopeIndex} * kScopeSize;
    *outType = recordVPIKind(database.data + outCursor->offset);
    *outStatement = false;
    return TALOS_RT_OK;
  }
  if (relationIndex >= database.relationCount)
    return TALOS_RT_INVALID_HANDLE;
  auto relation = relationAt(database, relationIndex);
  uint32_t packedTarget = relation.getTargetIndexAndTable();
  auto table = talos::reflection::unpackTableIndexKind(packedTarget);
  uint32_t target = talos::reflection::unpackTableIndex(packedTarget);
  *outStatement = false;
  switch (table) {
  case talos::reflection::TableKind::Scope:
    if (target >= database.scopeCount)
      return TALOS_RT_INVALID_DESIGN;
    outCursor->offset = database.scopes + uint64_t{target} * kScopeSize;
    *outType = recordVPIKind(database.data + outCursor->offset);
    return TALOS_RT_OK;
  case talos::reflection::TableKind::Object:
    if (target >= database.objectCount)
      return TALOS_RT_INVALID_DESIGN;
    outCursor->offset = database.objects + uint64_t{target} * kObjectSize;
    *outType = recordVPIKind(database.data + outCursor->offset);
    return TALOS_RT_OK;
  case talos::reflection::TableKind::Statement:
    if (target >= database.statementCount)
      return TALOS_RT_INVALID_DESIGN;
    outCursor->offset = database.statements + uint64_t{target} * kStatementSize;
    *outType = read16(database.data + outCursor->offset + 36);
    *outStatement = true;
    return TALOS_RT_OK;
  case talos::reflection::TableKind::StaticObject:
    if (target >= database.staticObjectCount)
      return TALOS_RT_INVALID_DESIGN;
    outCursor->offset =
        database.staticObjects + uint64_t{target} * kStaticObjectSize;
    *outType = read16(database.data + outCursor->offset + 28);
    return TALOS_RT_OK;
  }
  // The database validator rejects reserved table tags before publication.
  return TALOS_RT_INVALID_DESIGN;
}

} // namespace

talos_rt_status
talos_rt_cached_vpi_event_array_cell(const talos_rt_context *context,
                                     talos_rt_design_cursor_v1 event,
                                     VPIEventCellBinding *outBinding) noexcept {
  if (!outBinding)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBinding = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  VPIArrayMemberInfo member{};
  auto status = designVPIArrayMember(*database, event, &member);
  if (status != TALOS_RT_OK)
    return status;
  if (member.arrayType !=
      static_cast<uint32_t>(talos::reflection::VPIObjectKind::NamedEventArray))
    return TALOS_RT_EOF;
  uint32_t packedArray = 0;
  if (!packedObjectReferenceForCursor(*database, member.array.offset,
                                      packedArray))
    return TALOS_RT_INVALID_DESIGN;
  uint64_t low = 0, high = database->eventArrayStorageBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::EventArrayStorageBindingView binding(
        database->data + database->eventArrayStorageBindings +
        middle * kEventArrayStorageBindingSize);
    if (binding.getArrayIndexAndTable() < packedArray)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->eventArrayStorageBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::EventArrayStorageBindingView binding(
      database->data + database->eventArrayStorageBindings +
      low * kEventArrayStorageBindingSize);
  if (binding.getArrayIndexAndTable() != packedArray)
    return TALOS_RT_EOF;
  const uint64_t storage =
      database->objects + uint64_t{binding.getStorageIndex()} * kObjectSize;
  uint64_t physical = read64(database->data + storage + 48);
  uint64_t remaining = member.index.elementCount;
  uint64_t ordinal = member.ordinal, bitOffset = 0;
  for (uint32_t dimension = 0; dimension != member.index.dimensionCount;
       ++dimension) {
    const uint8_t *type = database->data + physical;
    uint64_t extent = 0;
    // Validation ties the physical ranges and dimension count to the public
    // relation-index inventory, and proves each stride contains its child.
    if (!rangeExtent(type, extent) || !extent || remaining % extent)
      return TALOS_RT_INVALID_DESIGN;
    remaining /= extent;
    if (!remaining)
      return TALOS_RT_INVALID_DESIGN;
    uint64_t coordinate = ordinal / remaining;
    ordinal %= remaining;
    bitOffset += coordinate * (read64(type + 8) / extent);
    physical = read64(type + 32);
  }
  outBinding->storage.offset = storage;
  outBinding->bitOffset = bitOffset;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_call_target(const talos_rt_context *context,
                                uint64_t callID,
                                uint64_t calleeCodeUnitID) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->callSiteBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::CallSiteBindingView binding(
        database->data + database->callSiteBindings +
        middle * kCallSiteBindingSize);
    if (binding.getID() < callID)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->callSiteBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::CallSiteBindingView binding(
      database->data + database->callSiteBindings + low * kCallSiteBindingSize);
  if (binding.getID() != callID)
    return TALOS_RT_EOF;
  if (binding.getFlags() & 2) {
    // A positive target row has already passed complete dispatch recomputation.
    // The zero row describes the source contract and is never an activation.
    if (!calleeCodeUnitID)
      return TALOS_RT_EOF;
    uint64_t first = 0, last = database->callDispatchBindingCount;
    const auto key = std::pair(callID, calleeCodeUnitID);
    while (first < last) {
      uint64_t middle = first + (last - first) / 2;
      talos::reflection::CallDispatchBindingView row(
          database->data + database->callDispatchBindings +
          middle * kCallDispatchBindingSize);
      if (std::pair(row.getCallID(), row.getCodeUnitID()) < key)
        first = middle + 1;
      else
        last = middle;
    }
    if (first == database->callDispatchBindingCount)
      return TALOS_RT_EOF;
    talos::reflection::CallDispatchBindingView row(
        database->data + database->callDispatchBindings +
        first * kCallDispatchBindingSize);
    return std::pair(row.getCallID(), row.getCodeUnitID()) == key
               ? TALOS_RT_OK
               : TALOS_RT_EOF;
  }
  if (binding.getFlags() & 4) {
    if (!calleeCodeUnitID)
      return TALOS_RT_EOF;
    uint64_t first = 0, last = database->interfaceCallBindingCount;
    while (first < last) {
      uint64_t middle = first + (last - first) / 2;
      talos::reflection::InterfaceCallBindingView contract(
          database->data + database->interfaceCallBindings +
          middle * kInterfaceCallBindingSize);
      if (contract.getCallID() < callID)
        first = middle + 1;
      else
        last = middle;
    }
    if (first == database->interfaceCallBindingCount)
      return TALOS_RT_EOF;
    talos::reflection::InterfaceCallBindingView contract(
        database->data + database->interfaceCallBindings +
        first * kInterfaceCallBindingSize);
    if (contract.getCallID() != callID)
      return TALOS_RT_EOF;
    const uint32_t member = contract.getMemberIndex();
    first = 0;
    last = database->interfaceCallableBindingCount;
    while (first < last) {
      uint64_t middle = first + (last - first) / 2;
      talos::reflection::InterfaceCallableBindingView implementation(
          database->data + database->interfaceCallableBindings +
          middle * kInterfaceCallableBindingSize);
      if (implementation.getMemberIndex() < member)
        first = middle + 1;
      else
        last = middle;
    }
    // Rows have been proved complete for this exact nominal member. Provider
    // identities may be shared by multiple interface instances.
    for (; first != database->interfaceCallableBindingCount; ++first) {
      talos::reflection::InterfaceCallableBindingView implementation(
          database->data + database->interfaceCallableBindings +
          first * kInterfaceCallableBindingSize);
      if (implementation.getMemberIndex() != member)
        break;
      const uint8_t *unit =
          database->data + database->objects +
          uint64_t{implementation.getImplementationIndex()} * kObjectSize;
      if (read64(unit + 8) == calleeCodeUnitID)
        return TALOS_RT_OK;
    }
    return TALOS_RT_EOF;
  }
  if (binding.getFlags() & 1)
    return TALOS_RT_EOF;
  talos_rt_design_cursor_v1 call{};
  uint64_t owner = 0;
  bool statement = false;
  auto status =
      talos_rt_cached_vpi_call(context, callID, &call, &owner, &statement);
  if (status != TALOS_RT_OK)
    return status;
  uint32_t kind = 0;
  status = talos_rt_cached_vpi_type(context, call, &kind);
  if (status != TALOS_RT_OK)
    return status;
  using Kind = talos::reflection::VPIObjectKind;
  uint32_t selector;
  if (kind == static_cast<uint32_t>(Kind::TaskCall) ||
      kind == static_cast<uint32_t>(Kind::MethodTaskCall))
    selector = static_cast<uint32_t>(Kind::Task);
  else if (kind == static_cast<uint32_t>(Kind::FuncCall) ||
           kind == static_cast<uint32_t>(Kind::MethodFuncCall))
    selector = static_cast<uint32_t>(Kind::Function);
  else
    return TALOS_RT_EOF;
  VPIRelationRange range{};
  status = talos_rt_cached_vpi_relation_range(context, call, selector, false,
                                              &range);
  if (status != TALOS_RT_OK || !range.count)
    return status == TALOS_RT_OK ? TALOS_RT_EOF : status;
  talos_rt_design_cursor_v1 target{};
  uint32_t targetKind = 0;
  status = talos_rt_cached_vpi_relation_target(context, range.first, &target,
                                               &targetKind, &statement);
  if (status != TALOS_RT_OK)
    return status;
  if (statement)
    return TALOS_RT_EOF;
  for (uint32_t index = 0; index != database->objectCount; ++index) {
    const uint8_t *unit =
        database->data + database->objects + uint64_t{index} * kObjectSize;
    if ((recordKind(unit) != TALOS_RT_DESIGN_RECORD_PROCESS &&
         recordKind(unit) != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
        read64(unit + 8) != calleeCodeUnitID)
      continue;
    uint32_t packed = 0;
    uint64_t source = 0;
    return findCallableSource(*database, index, packed, source) &&
                   source == target.offset
               ? TALOS_RT_OK
               : TALOS_RT_EOF;
  }
  return TALOS_RT_EOF;
}

talos_rt_status talos_rt_cached_vpi_net_resolution(
    const talos_rt_context *context, uint64_t netID,
    talos_rt_design_cursor_v1 *outNet,
    talos_rt_design_cursor_v1 *outFunction) noexcept {
  if (!outNet || !outFunction)
    return TALOS_RT_INVALID_ARGUMENT;
  *outNet = {};
  *outFunction = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_design_cursor_v1 net{};
  for (uint64_t index = 0; index != database->objectCount; ++index) {
    uint64_t offset = database->objects + index * kObjectSize;
    const uint8_t *object = database->data + offset;
    if (recordKind(object) == TALOS_RT_DESIGN_RECORD_NET &&
        read64(object + 8) == netID) {
      const auto *origin = talos::reflection::findVPITraversal(
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::Frame),
          static_cast<uint32_t>(talos::reflection::VPIRelationKind::OriginRel),
          talos::reflection::VPITraversalMode::Handle);
      if (!origin || !talos::reflection::vpiObjectSetContains(
                         origin->targets, recordVPIKind(object)))
        return TALOS_RT_EOF;
      net.offset = offset;
      break;
    }
  }
  if (!net.offset)
    return TALOS_RT_EOF;
  auto target = [&](talos_rt_design_cursor_v1 source, uint32_t selector,
                    uint32_t expected, talos_rt_design_cursor_v1 &result) {
    VPIRelationRange range{};
    auto status = talos_rt_cached_vpi_relation_range(context, source, selector,
                                                     false, &range);
    if (status != TALOS_RT_OK)
      return status;
    if (range.count != 1)
      return TALOS_RT_INVALID_DESIGN;
    uint32_t kind = 0;
    bool statement = false;
    status = talos_rt_cached_vpi_relation_target(context, range.first, &result,
                                                 &kind, &statement);
    if (status != TALOS_RT_OK)
      return status;
    return !statement && kind == expected ? TALOS_RT_OK : TALOS_RT_EOF;
  };
  using Kind = talos::reflection::VPIObjectKind;
  talos_rt_design_cursor_v1 nettype{}, function{};
  auto status = target(net, static_cast<uint32_t>(Kind::Typespec),
                       static_cast<uint32_t>(Kind::NettypeDecl), nettype);
  if (status != TALOS_RT_OK)
    return status;
  status =
      target(nettype,
             static_cast<uint32_t>(talos::reflection::VPIRelationKind::WithRel),
             static_cast<uint32_t>(Kind::Function), function);
  if (status != TALOS_RT_OK)
    return status;
  *outNet = net;
  *outFunction = function;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_modport(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 scope,
                            const uint8_t *name, uint64_t nameSize,
                            talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  if (nameSize && !name)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  if (!database || !isScopeOffset(*database, scope.offset) ||
      recordVPIKind(database->data + scope.offset) !=
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::Interface))
    return TALOS_RT_INVALID_HANDLE;
  if (!nameSize)
    return TALOS_RT_EOF;
  VPIRelationRange range{};
  talos_rt_status status = talos_rt_cached_vpi_relation_range(
      context, scope,
      static_cast<uint32_t>(talos::reflection::VPIObjectKind::Modport), true,
      &range);
  if (status != TALOS_RT_OK)
    return status;
  for (uint64_t index = 0; index != range.count; ++index) {
    talos_rt_design_cursor_v1 modport{};
    uint32_t type = 0;
    bool statement = false;
    status = talos_rt_cached_vpi_relation_target(context, range.first + index,
                                                 &modport, &type, &statement);
    if (status != TALOS_RT_OK)
      return status;
    VPIModportBinding binding{};
    if (statement ||
        type !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::Modport) ||
        talos_rt_cached_vpi_modport_binding(context, modport, &binding) !=
            TALOS_RT_OK ||
        binding.scope.offset != scope.offset)
      return TALOS_RT_INVALID_DESIGN;
    if (binding.nameSize == nameSize &&
        std::memcmp(binding.name, name, nameSize) == 0) {
      *outCursor = modport;
      return TALOS_RT_OK;
    }
  }
  return TALOS_RT_EOF;
}

talos_rt_status talos_rt_cached_vpi_relation_range(
    const talos_rt_context *context, talos_rt_design_cursor_v1 source,
    uint32_t selector, bool iterate, VPIRelationRange *outRange) noexcept {
  if (!outRange)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIRelationRange(*database, source, selector, iterate,
                                           outRange)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_relation_target(
    const talos_rt_context *context, uint64_t relationIndex,
    talos_rt_design_cursor_v1 *outCursor, uint32_t *outType,
    bool *outStatement) noexcept {
  if (!outCursor || !outType || !outStatement)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIRelationTarget(*database, relationIndex, outCursor,
                                            outType, outStatement)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_lexical_instance(
    const talos_rt_context *context, talos_rt_design_cursor_v1 declaration,
    talos_rt_design_cursor_v1 &instance, uint32_t &kind) noexcept {
  using namespace talos::reflection;
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  // IEEE 1800-2023 37.10, 37.25, and 37.31. Follow exact lexical owners.
  // The checkpoint detects cycles without storage.
  talos_rt_design_cursor_v1 owner = declaration;
  uint64_t checkpoint = owner.offset, checkpointDistance = 1, traversed = 0;
  for (;;) {
    VPIRelationRange range{};
    auto status = designVPIRelationRange(
        *database, owner, uint32_t(VPIRelationKind::ScopeRel), false, &range);
    if (status == TALOS_RT_EOF) {
      // Older images can omit the lexical row for a physical code unit.
      const uint8_t *record = nullptr;
      uint32_t recordType = 0;
      if (owner.offset != declaration.offset ||
          !getRecord(*database, owner.offset, record, recordType) ||
          (recordType != TALOS_RT_DESIGN_RECORD_PROCESS &&
           recordType != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
          !vpiObjectSetContains(VPIObjectSetID::TaskFunctionDeclObjects,
                                recordVPIKind(record)))
        return TALOS_RT_EOF;
      while (designParent(*database, owner, &owner) == TALOS_RT_OK) {
        kind = objectReferenceVPIKind(*database, owner.offset);
        if (vpiObjectSetContains(VPIObjectSetID::InstanceObjects, kind)) {
          instance = owner;
          return TALOS_RT_OK;
        }
      }
      return TALOS_RT_EOF;
    }
    bool statement = false;
    if (status != TALOS_RT_OK || range.count != 1 ||
        designVPIRelationTarget(*database, range.first, &owner, &kind,
                                &statement) != TALOS_RT_OK)
      return TALOS_RT_INVALID_DESIGN;
    if (!statement &&
        vpiObjectSetContains(VPIObjectSetID::InstanceObjects, kind)) {
      instance = owner;
      return TALOS_RT_OK;
    }
    if (owner.offset == checkpoint)
      return TALOS_RT_INVALID_DESIGN;
    if (++traversed == checkpointDistance) {
      checkpoint = owner.offset;
      checkpointDistance *= 2;
      traversed = 0;
    }
  }
}

talos_rt_status
talos_rt_cached_vpi_relation_index(const talos_rt_context *context,
                                   talos_rt_design_cursor_v1 source,
                                   VPIRelationIndexInfo *outInfo) noexcept {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIRelationIndex(*database, source, outInfo)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_relation_index_dimension(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    uint32_t dimension, int64_t *outLeft, int64_t *outRight) noexcept {
  if (!outLeft || !outRight)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIRelationIndexDimension(*database, info, dimension,
                                                    outLeft, outRight)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_relation_index_key(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    int64_t index, uint32_t *outOrdinal) noexcept {
  if (!outOrdinal)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database
             ? designVPIRelationIndexKey(*database, info, index, outOrdinal)
             : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_relation_index_ordinal_key(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    uint32_t ordinal, int64_t *outIndex) noexcept {
  if (!outIndex)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIRelationIndexOrdinalKey(*database, info, ordinal,
                                                     outIndex)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_vpi_array_member(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 member,
                                 VPIArrayMemberInfo *outInfo) noexcept {
  if (!outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIArrayMember(*database, member, outInfo)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_vpi_type_default(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 cursor,
                                 VPITypeDefaultInfo *outInfo) noexcept {
  if (!context || !outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  *outInfo = {};
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t scope = 0, memberIndex = 0;
  const uint8_t *member = nullptr;
  bool refObject = false;
  if (!virtualMemberForCursor(*database, cursor.offset, scope, memberIndex,
                              member, nullptr, nullptr, &refObject) ||
      refObject ||
      definitionSourceKind(member) !=
          uint32_t(talos::reflection::VPIObjectKind::TypeParameter))
    return TALOS_RT_EOF;
  constexpr uint16_t mode =
      talos::reflection::expressionRootDefinitionMember |
      talos::reflection::expressionRootConcreteTypeDefault;
  auto wanted =
      std::make_tuple(memberIndex, definitionSourceSelector(member), mode);
  uint32_t low = 0, high = database->expressionRootBindingCount;
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *candidate = expressionRoot(*database, middle);
    auto key = std::make_tuple(read32(candidate), read16(candidate + 12),
                               read16(candidate + 14));
    if (key < wanted)
      low = middle + 1;
    else
      high = middle;
  }
  const uint8_t *root = expressionRoot(*database, low);
  if (!root || std::make_tuple(read32(root), read16(root + 12),
                               read16(root + 14)) != wanted)
    return TALOS_RT_EOF;
  outInfo->semantic.offset = uint64_t{read32(root + 4)} + 1;
  outInfo->line = read32(root + 16);
  if (read32(root + 8) != UINT32_MAX) {
    std::string_view file;
    if (!getString(*database, database->strings + read32(root + 8), file))
      return TALOS_RT_INVALID_DESIGN;
    outInfo->file = reinterpret_cast<const uint8_t *>(file.data());
    outInfo->fileSize = file.size();
  }
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_expression(const talos_rt_context *context,
                               talos_rt_design_cursor_v1 cursor,
                               VPIExpressionInfo *outInfo) noexcept {
  if (!context || !outInfo)
    return TALOS_RT_INVALID_ARGUMENT;
  *outInfo = {};
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t rootIndex = 0, ordinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (!expressionForCursor(*database, cursor.offset, rootIndex, ordinal, root,
                           recipe, node))
    return TALOS_RT_EOF;
  outInfo->kind = read16(node);
  outInfo->code = read16(node + 2);
  outInfo->operandCount = read32(node + 12);
  outInfo->sourceOnly = read32(node + 4) == UINT32_MAX;
  if (outInfo->sourceOnly) {
    if (!isClockingReferenceNode(node))
      outInfo->sourceFlags =
          talos::reflection::expressionSourceFlags(read32(node + 28));
    return TALOS_RT_OK;
  }
  if (outInfo->kind == uint32_t(talos::reflection::VPIObjectKind::Operation) &&
      outInfo->code == talos::reflection::vpiMinTypMaxOperation)
    outInfo->sourceFlags = read32(node + 28);
  outInfo->semantic.offset = uint64_t{read32(node + 4)} + 1;
  if (semanticPackedBitWidth(*database, read32(node + 4), &outInfo->bitWidth) !=
      TALOS_RT_OK)
    return TALOS_RT_INVALID_DESIGN;
  outInfo->constantSelect = true;
  if (outInfo->kind == uint32_t(talos::reflection::VPIObjectKind::VarSelect)) {
    uint64_t first = uint64_t{read32(recipe + 12)} + read32(node + 8);
    uint32_t parent = read32(database->data + database->expressionOperands +
                             first * kExpressionOperandSize);
    auto *shape = expressionOperandShape(*database, recipe, parent);
    if (!shape || read32(shape) >= database->semanticTypeCount)
      return TALOS_RT_INVALID_DESIGN;
    const uint8_t *type = database->data + database->semanticTypes +
                          uint64_t{read32(shape)} * kSemanticTypeSize;
    outInfo->constantSelect =
        (read32(type) & 0xff) == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY;
    for (uint32_t child = 1; child != read32(node + 12); ++child) {
      uint32_t index = read32(database->data + database->expressionOperands +
                              (first + child) * kExpressionOperandSize);
      outInfo->constantSelect =
          outInfo->constantSelect &&
          expressionOperandIsConstant(*database, root, recipe, index);
    }
  }
  const uint8_t *selection = node;
  while (talos::reflection::isVPIBitSelection(read16(selection)) ||
         read16(selection) ==
             uint32_t(talos::reflection::VPIObjectKind::PartSelect) ||
         read16(selection) ==
             uint32_t(talos::reflection::VPIObjectKind::IndexedPartSelect)) {
    uint64_t first = uint64_t{read32(recipe + 12)} + read32(selection + 8);
    if (talos::reflection::isVPIBitSelection(read16(selection)) ||
        read16(selection) ==
            uint32_t(talos::reflection::VPIObjectKind::IndexedPartSelect)) {
      uint32_t base = read32(database->data + database->expressionOperands +
                             (first + 1) * kExpressionOperandSize);
      if (!expressionOperandIsConstant(*database, root, recipe, base))
        outInfo->constantSelect = false;
    }
    uint32_t parent = read32(database->data + database->expressionOperands +
                             first * kExpressionOperandSize);
    if (parent & kExpressionOperandLeafFlag)
      break;
    selection = expressionNode(*database, recipe, parent);
  }
  return TALOS_RT_OK;
}
talos_rt_status
talos_rt_cached_vpi_matched_subject(const talos_rt_context *context,
                                    talos_rt_design_cursor_v1 cursor,
                                    talos_rt_design_cursor_v1 *out) noexcept {
  uint32_t rootIndex = 0, ordinal = 0;
  if (!decodeVirtualToken(cursor.offset, kVirtualMemberTag, rootIndex,
                          ordinal) ||
      (ordinal & kExpressionPayloadDomainMask) != kExpressionCursorFlag)
    return TALOS_RT_EOF;
  const auto *database = cachedDatabase(context);
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (!database ||
      !expressionForCursor(*database, cursor.offset, rootIndex, ordinal, root,
                           recipe, node) ||
      isClockingReferenceNode(node) || read32(node + 4) != UINT32_MAX ||
      read32(node + 28) != talos::reflection::expressionMatchProjection)
    return TALOS_RT_EOF;
  uint64_t position = uint64_t{read32(recipe + 12)} + read32(node + 8);
  uint32_t operand = read32(database->data + database->expressionOperands +
                            position * kExpressionOperandSize);
  uint32_t kind = 0;
  return expressionOperandTarget(*database, rootIndex, operand, out->offset,
                                 kind)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status talos_rt_cached_vpi_expression_operand(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t index, talos_rt_design_cursor_v1 *outCursor,
    uint32_t *outKind) noexcept {
  if (!context || !outCursor || !outKind)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t rootIndex = 0, ordinal = 0, defaultBinding = UINT32_MAX;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (!expressionForCursor(*database, cursor.offset, rootIndex, ordinal, root,
                           recipe, node, &defaultBinding) ||
      index >= read32(node + 12))
    return TALOS_RT_EOF;
  uint64_t position = uint64_t{read32(recipe + 12)} + read32(node + 8) + index;
  uint32_t operand = read32(database->data + database->expressionOperands +
                            position * kExpressionOperandSize);
  return expressionOperandTarget(*database, rootIndex, operand,
                                 outCursor->offset, *outKind, defaultBinding)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status talos_rt_cached_vpi_expression_use_ranges(
    const talos_rt_context *context, talos_rt_design_cursor_v1 source,
    std::vector<VPIRelationRange> &ranges) noexcept {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ranges.clear();
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  using Rel = talos::reflection::VPIRelationKind;
  uint32_t kind = 0;
  if (designVPIType(*database, source, &kind) != TALOS_RT_OK)
    return TALOS_RT_INVALID_HANDLE;
  const auto *edge = talos::reflection::findVPITraversal(
      kind, uint32_t(Rel::UseRel),
      talos::reflection::VPITraversalMode::Iterate);
  if (!edge || !database->expressionRootBindingCount)
    return TALOS_RT_EOF;
  TALOS_RT_TRY {
    std::unordered_set<uint64_t> seen;
    VPIRelationRange physical{};
    auto status = designVPIRelationRange(
        *database, source, uint32_t(Rel::UseRel), true, &physical);
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
      return status;
    if (status == TALOS_RT_OK) {
      for (uint64_t index = 0; index != physical.count; ++index) {
        talos_rt_design_cursor_v1 target{};
        uint32_t targetKind = 0;
        bool statement = false;
        if (designVPIRelationTarget(*database, physical.first + index, &target,
                                    &targetKind, &statement) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        seen.insert(target.offset);
      }
      ranges.push_back(physical);
    }
    bool found = false;
    for (uint32_t index = 0; index != database->expressionRootBindingCount;
         ++index) {
      const uint8_t *root = expressionRoot(*database, index);
      if (isDefinitionDefault(root))
        continue;
      const uint8_t *recipe = expressionTemplate(*database, root);
      uint32_t leafCount = recipe ? read32(recipe + 20) : 1;
      bool matches = false;
      for (uint32_t ordinal = 0; ordinal != leafCount; ++ordinal) {
        ExpressionLeafInfo leaf;
        if (!expressionLeaf(*database, root, ordinal, leaf))
          return TALOS_RT_INVALID_DESIGN;
        if (leaf.cursor == source.offset) {
          matches = true;
          break;
        }
      }
      if (!matches)
        continue;
      found = true;
      uint32_t ownerKind = 0;
      uint64_t owner = 0;
      if (!expressionUseOwner(*database, root, ownerKind, owner))
        return TALOS_RT_INVALID_DESIGN;
      if (!talos::reflection::vpiObjectSetContains(edge->targets, ownerKind) ||
          !seen.insert(owner).second)
        continue;
      ranges.push_back(
          {virtualToken(kVirtualMemberTag, index, kExpressionUseOwnerRelation),
           1});
    }
    if (!found || ranges.empty()) {
      ranges.clear();
      return TALOS_RT_EOF;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    ranges.clear();
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    ranges.clear();
    return TALOS_RT_INVALID_DESIGN;
  }
}

talos_rt_status talos_rt_cached_vpi_selected_use_candidates(
    const talos_rt_context *context, talos_rt_design_cursor_v1 source,
    uint32_t selectedKind,
    std::vector<VPISelectedUseCandidate> &candidates) noexcept {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  candidates.clear();
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  using Kind = talos::reflection::VPIObjectKind;
  using Rel = talos::reflection::VPIRelationKind;
  const auto *edge = talos::reflection::findVPITraversal(
      selectedKind, uint32_t(Rel::UseRel),
      talos::reflection::VPITraversalMode::Iterate);
  if (!edge)
    return TALOS_RT_EOF;
  TALOS_RT_TRY {
    VPIRelationRange physical{};
    auto status = designVPIRelationRange(
        *database, source, uint32_t(Rel::UseRel), true, &physical);
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
      return status;
    if (status == TALOS_RT_OK)
      candidates.push_back({physical, {}});
    for (uint32_t index = 0; index != database->expressionRootBindingCount;
         ++index) {
      const uint8_t *root = expressionRoot(*database, index);
      if (isDefinitionDefault(root))
        continue;
      uint32_t ownerKind = 0;
      uint64_t owner = 0;
      if (!expressionUseOwner(*database, root, ownerKind, owner))
        return TALOS_RT_INVALID_DESIGN;
      if (!talos::reflection::vpiObjectSetContains(edge->targets, ownerKind))
        continue;
      const uint8_t *recipe = expressionTemplate(*database, root);
      uint32_t leafCount = recipe ? read32(recipe + 20) : 1;
      for (uint32_t ordinal = 0; ordinal != leafCount; ++ordinal) {
        ExpressionLeafInfo leaf;
        if (!expressionLeaf(*database, root, ordinal, leaf))
          return TALOS_RT_INVALID_DESIGN;
        if (leaf.cursor != source.offset)
          continue;
        uint64_t selection = 0;
        if (recipe) {
          uint32_t current = kExpressionOperandLeafFlag | ordinal;
          // Only Parent slots narrow a declaration use. Index/bound operands
          // and ordinary operator operands remain uses of the whole leaf.
          for (;;) {
            bool advanced = false;
            for (uint32_t nodeOrdinal = 0; nodeOrdinal != read32(recipe + 8);
                 ++nodeOrdinal) {
              const uint8_t *node =
                  expressionNode(*database, recipe, nodeOrdinal);
              uint32_t kind = read16(node);
              if (kind != uint32_t(Kind::PartSelect) &&
                  kind != uint32_t(Kind::IndexedPartSelect) &&
                  !talos::reflection::isVPIBitSelection(kind))
                continue;
              uint64_t first = uint64_t{read32(recipe + 12)} + read32(node + 8);
              if (read32(database->data + database->expressionOperands +
                         first * kExpressionOperandSize) != current)
                continue;
              current = nodeOrdinal;
              uint32_t targetKind = 0;
              if (!expressionOperandTarget(*database, index, current, selection,
                                           targetKind))
                return TALOS_RT_INVALID_DESIGN;
              advanced = true;
              break;
            }
            if (!advanced)
              break;
          }
        }
        candidates.push_back({{virtualToken(kVirtualMemberTag, index,
                                            kExpressionUseOwnerRelation),
                               1},
                              {selection}});
      }
    }
    return candidates.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

talos_rt_status talos_rt_cached_vpi_net_connection_candidates(
    const talos_rt_context *context, bool drivers,
    std::vector<VPINetConnectionCandidate> &candidates) noexcept {
  candidates.clear();
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  using Kind = talos::reflection::VPIObjectKind;
  using Rel = talos::reflection::VPIRelationKind;
  TALOS_RT_TRY {
    auto relation = [&](talos_rt_design_cursor_v1 owner, uint32_t selector,
                        talos_rt_design_cursor_v1 &target, uint32_t &kind) {
      VPIRelationRange range{};
      auto status =
          designVPIRelationRange(*database, owner, selector, false, &range);
      if (status != TALOS_RT_OK)
        return status;
      bool statement = false;
      if (range.count != 1 ||
          designVPIRelationTarget(*database, range.first, &target, &kind,
                                  &statement) != TALOS_RT_OK)
        return TALOS_RT_INVALID_DESIGN;
      return TALOS_RT_OK;
    };
    auto add = [&](uint64_t offset, uint32_t kind, uint64_t scope) {
      VPINetConnectionCandidate candidate;
      candidate.owner = {offset};
      candidate.ownerKind = kind;
      uint32_t selector = uint32_t(Rel::ExprRel);
      if (kind == uint32_t(Kind::PrimTerm)) {
        VPIFixedPropertyValue direction{};
        if (designVPIFixedProperty(*database, candidate.owner, 20,
                                   &direction) != TALOS_RT_OK)
          return TALOS_RT_INVALID_DESIGN;
        if (drivers && direction.payload != 2 && direction.payload != 3)
          return TALOS_RT_OK;
        // An output terminal's address may read nets even though its data
        // expression drives them. Input/inout reads include their addresses.
        candidate.addressOnly = !drivers && direction.payload == 2;
      } else if (kind == uint32_t(Kind::ContAssign)) {
        selector = uint32_t(drivers ? Rel::LhsRel : Rel::RhsRel);
      } else if (kind == uint32_t(Kind::Port)) {
        uint32_t caps = read32(database->data + offset + 4);
        if ((caps & TALOS_RT_DESIGN_CAP_PORT_REF) ||
            !(caps & (drivers ? TALOS_RT_DESIGN_CAP_PORT_OUTPUT
                              : TALOS_RT_DESIGN_CAP_PORT_INPUT)))
          return TALOS_RT_OK;
        selector = uint32_t(Rel::HighConnRel);
        if (drivers) {
          // A port driven by a non-net low connection is itself a driver
          // of the externally connected net (LRM lines 67132–67133).
          uint32_t lowKind = 0;
          talos_rt_design_cursor_v1 low{};
          auto status = relation(candidate.owner, uint32_t(Rel::LowConnRel),
                                 low, lowKind);
          if (status == TALOS_RT_EOF)
            return TALOS_RT_OK;
          if (status != TALOS_RT_OK)
            return status;
          if (talos::reflection::vpiObjectSetContains(
                  talos::reflection::VPIObjectSetID::NetObjects, lowKind) ||
              lowKind == uint32_t(Kind::NetBit))
            return TALOS_RT_OK;
        }
        if (isScopeOffset(*database, scope))
          scope = read64(database->data + scope + 16);
      }
      auto status = relation(candidate.owner, selector, candidate.expression,
                             candidate.expressionKind);
      if (status == TALOS_RT_EOF)
        return TALOS_RT_OK;
      if (status != TALOS_RT_OK)
        return status;
      if (kind == uint32_t(Kind::Port) && !drivers) {
        // A complex input is a load of its read operands (LRM lines
        // 69387–69395). Directly connected nets already have a structural
        // connection and the ordinary collapse rules apply to them.
        uint32_t rootIndex = 0, ordinal = 0;
        const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
        if (!expressionForCursor(*database, candidate.expression.offset,
                                 rootIndex, ordinal, root, recipe, node) ||
            read16(node) != uint32_t(Kind::Operation))
          return TALOS_RT_OK;
        constexpr uint32_t concatOp = 33;
        constexpr uint32_t multiConcatOp = 34;
        uint32_t op = read16(node + 2);
        if (op == concatOp || op == multiConcatOp)
          return TALOS_RT_OK;
      }
      if (kind == uint32_t(Kind::ContAssign)) {
        status = relation(candidate.owner,
                          uint32_t(drivers ? Rel::RhsRel : Rel::LhsRel),
                          candidate.peer, candidate.peerKind);
        if (status != TALOS_RT_OK && status != TALOS_RT_EOF)
          return status;
      }
      while (isScopeOffset(*database, scope)) {
        auto scopeKind = recordVPIKind(database->data + scope);
        if (scopeKind == uint32_t(Kind::Module)) {
          candidate.module = {scope};
          break;
        }
        if (scopeKind == uint32_t(Kind::Interface) ||
            scopeKind == uint32_t(Kind::Program))
          break;
        scope = read64(database->data + scope + 16);
      }
      candidates.push_back(candidate);
      if (!drivers && kind == uint32_t(Kind::ContAssign) &&
          candidate.peer.offset) {
        candidate.expression = candidate.peer;
        candidate.expressionKind = candidate.peerKind;
        candidate.addressOnly = true;
        candidates.push_back(candidate);
      }
      return TALOS_RT_OK;
    };
    for (uint64_t index = 0; index != database->statementCount; ++index) {
      uint64_t offset = database->statements + index * kStatementSize;
      const uint8_t *row = database->data + offset;
      if (read16(row + 36) == uint32_t(Kind::ContAssign)) {
        auto status =
            add(offset, uint32_t(Kind::ContAssign),
                database->scopes + uint64_t{read32(row + 12)} * kScopeSize);
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    for (uint64_t index = 0; index != database->objectCount; ++index) {
      uint64_t offset = database->objects + index * kObjectSize;
      const uint8_t *row = database->data + offset;
      uint32_t kind = recordVPIKind(row);
      if (kind == uint32_t(Kind::PrimTerm) || kind == uint32_t(Kind::Port)) {
        auto status = add(offset, kind, read64(row + 16));
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    for (uint64_t index = 0; index != database->staticObjectCount; ++index) {
      uint64_t offset = database->staticObjects + index * kStaticObjectSize;
      const uint8_t *row = database->data + offset;
      if (read16(row + 28) == uint32_t(Kind::PrimTerm)) {
        auto status =
            add(offset, uint32_t(Kind::PrimTerm),
                database->scopes + uint64_t{read32(row + 8)} * kScopeSize);
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    return candidates.empty() ? TALOS_RT_EOF : TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

talos_rt_status talos_rt_cached_vpi_expression_operand_identifier(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t index, const uint8_t **outData, uint64_t *outSize) noexcept {
  if (!context || !outData || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  *outData = nullptr;
  *outSize = 0;
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t rootIndex = 0, ordinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (!expressionForCursor(*database, cursor.offset, rootIndex, ordinal, root,
                           recipe, node) ||
      index >= read32(node + 12))
    return TALOS_RT_EOF;
  uint64_t position = uint64_t{read32(recipe + 12)} + read32(node + 8) + index;
  uint32_t operand = read32(database->data + database->expressionOperands +
                            position * kExpressionOperandSize);
  if (!(operand & kExpressionOperandLeafFlag))
    return TALOS_RT_EOF;
  const uint8_t *shape = database->data + database->expressionLeafShapes +
                         (uint64_t{read32(recipe + 24)} +
                          (operand & ~kExpressionOperandLeafFlag)) *
                             kExpressionLeafShapeSize;
  uint32_t name = read32(shape + 8);
  if (name == UINT32_MAX)
    return TALOS_RT_EOF;
  std::string_view identifier;
  if (!getString(*database, database->strings + name, identifier))
    return TALOS_RT_INVALID_DESIGN;
  *outData = reinterpret_cast<const uint8_t *>(identifier.data());
  *outSize = identifier.size();
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_vpi_terminal_driver(
    const talos_rt_context *context, talos_rt_design_cursor_v1 terminal,
    VPITerminalDriverBinding *outBinding) noexcept {
  if (!context || !outBinding)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBinding = {};
  const auto *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t packed = 0;
  if (!packedObjectReferenceForCursor(*database, terminal.offset, packed))
    return TALOS_RT_EOF;
  uint64_t low = 0, high = database->terminalDriverBindingCount;
  auto row = [&](uint64_t index) {
    return talos::reflection::TerminalDriverBindingView(
        database->data + database->terminalDriverBindings +
        index * kTerminalDriverBindingSize);
  };
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (row(middle).getTerminalIndexAndTable() < packed)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->terminalDriverBindingCount ||
      row(low).getTerminalIndexAndTable() != packed)
    return TALOS_RT_EOF;
  auto binding = row(low);
  auto selectedOffset = [&](uint32_t index, uint64_t &offset) {
    if (index >= database->objectCount || !context->execution)
      return false;
    const uint8_t *driver =
        database->data + database->objects + uint64_t{index} * kObjectSize;
    uint64_t base = read64(driver + 80);
    uint64_t width = read64(driver + 56);
    if (recordKind(driver) != TALOS_RT_DESIGN_RECORD_DRIVER ||
        binding.getBitOffset() >= width ||
        base > context->execution->state_bit_count ||
        width > context->execution->state_bit_count - base)
      return false;
    offset = base + binding.getBitOffset();
    return true;
  };
  VPITerminalDriverBinding result{};
  if (!selectedOffset(binding.getLowDriverIndex(), result.lowStateOffset) ||
      (binding.getHighDriverIndex() != UINT32_MAX &&
       !selectedOffset(binding.getHighDriverIndex(), result.highStateOffset)))
    return TALOS_RT_INVALID_DESIGN;
  *outBinding = result;
  return TALOS_RT_OK;
}
