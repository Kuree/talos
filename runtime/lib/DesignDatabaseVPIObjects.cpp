//===- DesignDatabaseVPIObjects.cpp - VPI object queries ------------------===//
//
// VPI object queries: fixed properties, scopes, statements, calls, frames,
// events, modports, classes, value types and nets, and their C entry points.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseShared.h"

using namespace talos::runtime::design;

namespace {

uint64_t tableOffset(const Database &database,
                     talos::reflection::TableKind table, uint32_t index) {
  switch (table) {
  case talos::reflection::TableKind::Scope:
    return database.scopes + uint64_t{index} * kScopeSize;
  case talos::reflection::TableKind::Object:
    return database.objects + uint64_t{index} * kObjectSize;
  case talos::reflection::TableKind::Statement:
    return database.statements + uint64_t{index} * kStatementSize;
  case talos::reflection::TableKind::StaticObject:
    return database.staticObjects + uint64_t{index} * kStaticObjectSize;
  }
  return 0;
}

} // namespace

bool design::findDefinitionParameterValue(const Database &database,
                                          uint32_t specialization,
                                          uint32_t member,
                                          VPIFrozenValue &value) {
  uint32_t semantic = 0, wanted = 0;
  if (!findDefinitionMemberSemanticRoot(database, specialization, member,
                                        semantic, &wanted))
    return false;
  uint32_t low = 0,
           high = static_cast<uint32_t>(database.definitionParameterValueCount);
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *row = database.data + database.definitionParameterValues +
                         uint64_t{middle} * kDefinitionParameterValueSize;
    if (read32(row) < wanted)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.definitionParameterValueCount)
    return false;
  const uint8_t *row = database.data + database.definitionParameterValues +
                       uint64_t{low} * kDefinitionParameterValueSize;
  return read32(row) == wanted &&
         frozenValueAt(database, read32(row + 4), value);
}

namespace {

// Resolve the immutable physical net behind a declared net spelling. The
// common case has no stored vpiSimNet edge and therefore remains the source
// object itself. Only collapsed aliases pay one relation-table binary search
// on this cold VPI/debugger path.
talos_rt_status simulatedNetObjectIndex(const Database &database,
                                        uint32_t sourceIndex,
                                        uint32_t &targetIndex) {
  if (sourceIndex >= database.objectCount)
    return TALOS_RT_INVALID_HANDLE;
  targetIndex = sourceIndex;
  constexpr uint16_t selector =
      static_cast<uint16_t>(talos::reflection::VPIRelationKind::SimNetRel);
  uint64_t index =
      lowerBoundRelation(database, talos::reflection::TableKind::Object,
                         sourceIndex, selector, false);
  if (index == database.relationCount)
    return TALOS_RT_OK;
  auto relation = relationAt(database, index);
  if (!relationMatches(relation, talos::reflection::TableKind::Object,
                       sourceIndex, selector, false))
    return TALOS_RT_OK;
  uint32_t packedTarget = relation.getTargetIndexAndTable();
  if (talos::reflection::unpackTableIndexKind(packedTarget) !=
      talos::reflection::TableKind::Object)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t candidate = talos::reflection::unpackTableIndex(packedTarget);
  if (candidate >= database.objectCount ||
      recordKind(database.data + database.objects +
                 uint64_t{candidate} * kObjectSize) !=
          TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_INVALID_DESIGN;
  targetIndex = candidate;
  return TALOS_RT_OK;
}

} // namespace

bool design::findInitializerSource(const Database &database,
                                   uint64_t codeUnitID, uint32_t &source) {
  using namespace talos::reflection;
  uint64_t low = 0, high = database.initializerBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    InitializerBindingView row(database.data + database.initializerBindings +
                               middle * kInitializerBindingSize);
    if (row.getCodeUnitID() < codeUnitID)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database.initializerBindingCount)
    return false;
  InitializerBindingView row(database.data + database.initializerBindings +
                             low * kInitializerBindingSize);
  if (row.getCodeUnitID() != codeUnitID)
    return false;
  source = row.getSourceIndexAndTable();
  return true;
}

uint64_t design::recordedScopeOffset(const Database &database,
                                     talos::reflection::TableKind table,
                                     const uint8_t *record) {
  using Table = talos::reflection::TableKind;
  switch (table) {
  case Table::Scope:
    return static_cast<uint64_t>(record - database.data);
  case Table::Object:
    return read64(record + 16);
  case Table::Statement:
    return database.scopes + uint64_t{read32(record + 12)} * kScopeSize;
  case Table::StaticObject:
    return database.scopes + uint64_t{read32(record + 8)} * kScopeSize;
  }
  return 0;
}

// IEEE 1800-2023 37.85: a gen scope contains the processes it generates. The
// process keeps its instance as physical scope and the gen scope in its
// retained hierarchy name.
bool design::generatedProcessScope(const Database &database,
                                   const uint8_t *process, uint32_t packedScope,
                                   uint64_t scopeOffset) {
  using namespace talos::reflection;
  TableKind table = unpackTableIndexKind(packedScope);
  uint64_t offset = 0;
  if (recordKind(process) != TALOS_RT_DESIGN_RECORD_PROCESS ||
      (table != TableKind::Object && table != TableKind::StaticObject) ||
      !packedObjectReferenceOffset(database, packedScope, offset) ||
      objectReferenceVPIKind(database, offset) !=
          uint32_t(VPIObjectKind::GenScope) ||
      recordedScopeOffset(database, table, database.data + offset) !=
          scopeOffset)
    return false;
  const uint8_t *generate = database.data + offset;
  uint64_t generateName = table == TableKind::StaticObject
                              ? database.strings + read32(generate + 16)
                              : read64(generate + 40);
  std::string_view parentName, processName;
  return getString(database, generateName, parentName) &&
         getString(database, read64(process + 40), processName) &&
         processMatchesGenerateScope(processName, parentName);
}

bool design::effectiveStatementScope(const Database &database,
                                     uint32_t sourceIndex,
                                     talos::reflection::TableKind &targetTable,
                                     uint32_t &targetIndex) {
  if (sourceIndex >= database.statementCount)
    return false;
  const uint8_t *source = database.data + database.statements +
                          uint64_t{sourceIndex} * kStatementSize;
  using namespace talos::reflection;
  bool generatedScope = (read16(source + 38) & statementGeneratedScope) != 0;
  uint32_t parent = read32(source + 16);
  for (uint64_t depth = 0; parent != UINT32_MAX; ++depth) {
    if (depth >= database.statementCount || parent >= database.statementCount)
      return false;
    const uint8_t *record =
        database.data + database.statements + uint64_t{parent} * kStatementSize;
    if ((read16(record + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE) != 0) {
      targetTable = talos::reflection::TableKind::Statement;
      targetIndex = parent;
      return !generatedScope;
    }
    parent = read32(record + 16);
  }

  uint32_t owner = read32(source + 8);
  if (owner != UINT32_MAX) {
    if (owner >= database.objectCount)
      return false;
    const uint8_t *record =
        database.data + database.objects + uint64_t{owner} * kObjectSize;
    const auto *kind =
        talos::reflection::findVPIObjectKind(recordVPIKind(record));
    if (kind && (kind->families &
                 talos::reflection::vpiFamilyMask(
                     talos::reflection::VPIObjectFamily::Scope)) != 0) {
      targetTable = talos::reflection::TableKind::Object;
      targetIndex = owner;
      return !generatedScope;
    }
  }

  uint32_t scope = read32(source + 12);
  if (scope >= database.scopeCount)
    return false;
  if (!generatedScope) {
    targetTable = TableKind::Scope;
    targetIndex = scope;
    return true;
  }
  if (owner == UINT32_MAX)
    return false;
  constexpr uint16_t scopeSelector = uint16_t(VPIRelationKind::ScopeRel);
  uint64_t row = lowerBoundRelation(database, TableKind::Statement, sourceIndex,
                                    scopeSelector, false);
  if (row == database.relationCount)
    return false;
  auto edge = relationAt(database, row);
  if (!relationMatches(edge, TableKind::Statement, sourceIndex, scopeSelector,
                       false))
    return false;
  uint32_t target = edge.getTargetIndexAndTable();
  targetTable = unpackTableIndexKind(target);
  targetIndex = unpackTableIndex(target);
  // Check the independently retained process hierarchy against the selected
  // lexical scope. The relation is produced from the source anchor.
  return generatedProcessScope(
      database,
      database.data + database.objects + uint64_t{owner} * kObjectSize, target,
      database.scopes + uint64_t{scope} * kScopeSize);
}

// Assertion directives keep the physical instance even when a generate or
// procedural scope owns their lexical occurrence. A package's physical
// scope is the design root, so its exact owner comes from the relation table.
bool design::physicalAssertionInstance(const Database &database,
                                       talos::reflection::TableKind table,
                                       const uint8_t *source, uint32_t kind,
                                       uint64_t &offset,
                                       uint32_t &instanceKind) {
  using namespace talos::reflection;
  if (table == TableKind::Statement) {
    if (!vpiObjectSetContains(VPIObjectSetID::ImmediateAssertionObjects, kind))
      return false;
  } else if ((table != TableKind::Object && table != TableKind::StaticObject) ||
             (!vpiObjectSetContains(VPIObjectSetID::EarlyConcurrentAssertions,
                                    kind) &&
              kind != uint32_t(VPIObjectKind::PropertyInst))) {
    return false;
  }
  offset = recordedScopeOffset(database, table, source);
  if (!isScopeOffset(database, offset))
    return false;
  instanceKind = recordVPIKind(database.data + offset);
  return vpiObjectSetContains(VPIObjectSetID::InstanceObjects, instanceKind);
}

bool design::expressionFrozen(const Database &database, uint32_t index,
                              VPIFrozenValue &out) {
  return frozenValueAt(database, index, out);
}

talos_rt_status design::designVPIType(const Database &database,
                                      talos_rt_design_cursor_v1 cursor,
                                      uint32_t *outType) {
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (expressionForCursor(database, cursor.offset, expressionRootIndex,
                          expressionOrdinal, root, recipe, node)) {
    *outType = read16(node);
    return TALOS_RT_OK;
  }

  uint32_t scopeIndex = 0;
  uint32_t memberIndex = 0;
  const uint8_t *member = nullptr;
  bool refObject = false;
  if (virtualMemberForCursor(database, cursor.offset, scopeIndex, memberIndex,
                             member, nullptr, nullptr, &refObject)) {
    *outType =
        refObject
            ? static_cast<uint32_t>(talos::reflection::VPIObjectKind::RefObj)
            : read16(member + 16);
    return TALOS_RT_OK;
  }
  if (isStatementOffset(database, cursor.offset)) {
    *outType = read16(database.data + cursor.offset + 36);
    return TALOS_RT_OK;
  }
  if (isStaticObjectOffset(database, cursor.offset)) {
    *outType = read16(database.data + cursor.offset + 28);
    return TALOS_RT_OK;
  }
  if (!isScopeOffset(database, cursor.offset) &&
      !isObjectOffset(database, cursor.offset))
    return TALOS_RT_INVALID_HANDLE;
  *outType = recordVPIKind(database.data + cursor.offset);
  return TALOS_RT_OK;
}

talos_rt_status design::designVPIFixedProperty(
    const Database &database, talos_rt_design_cursor_v1 cursor,
    uint32_t selector, VPIFixedPropertyValue *outValue) {
  *outValue = {};
  if (selector > UINT16_MAX)
    return TALOS_RT_EOF;
  if ((selector == 2 || selector == 15 || selector == 16 || selector == 55) &&
      isStaticObjectOffset(database, cursor.offset)) {
    using namespace talos::reflection;
    const uint8_t *record = database.data + cursor.offset;
    if (read16(record + 28) == uint16_t(VPIObjectKind::Attribute)) {
      if (selector == 55) {
        outValue->kind = uint8_t(VPIPropertyValueKind::Boolean);
        outValue->payload = (read16(record + 30) & attributeOnDefinition) != 0;
      } else if (selector == 16) {
        outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
        outValue->payload = read32(record + 20);
      } else {
        uint32_t offset = read32(record + (selector == 2 ? 16 : 12));
        if (!offset)
          return TALOS_RT_EOF;
        std::string_view text;
        if (!getString(database, database.strings + offset, text))
          return TALOS_RT_INVALID_DESIGN;
        outValue->kind = uint8_t(VPIPropertyValueKind::String);
        outValue->stringData = reinterpret_cast<const uint8_t *>(text.data());
        outValue->stringSize = text.size();
      }
      return TALOS_RT_OK;
    }
  }
  if (uint16_t flag = talos::reflection::statementAssertionFlag(selector)) {
    if (!isStatementOffset(database, cursor.offset))
      return TALOS_RT_EOF;
    const uint8_t *statement = database.data + cursor.offset;
    if (!talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ImmediateAssertionObjects,
            read16(statement + 36)))
      return TALOS_RT_EOF;
    uint16_t flags = read16(statement + 38);
    if (!(flags & talos::reflection::statementAssertionTimingKnown))
      return TALOS_RT_EOF;
    outValue->kind = uint8_t(talos::reflection::VPIPropertyValueKind::Integer);
    outValue->payload = (flags & flag) != 0;
    return TALOS_RT_OK;
  }
  if (selector == 603) { // vpiJoinType
    using namespace talos::reflection;
    if (!isStatementOffset(database, cursor.offset))
      return TALOS_RT_EOF;
    const uint8_t *statement = database.data + cursor.offset;
    uint16_t code = statementJoinTypeCode(read16(statement + 38));
    if (!code || !vpiObjectSetContains(VPIObjectSetID::ForkObjects,
                                       read16(statement + 36)))
      return TALOS_RT_EOF;
    outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
    outValue->payload = code - 1;
    return TALOS_RT_OK;
  }
  if (selector == 41 && isStatementOffset(database, cursor.offset)) {
    using namespace talos::reflection;
    const uint8_t *statement = database.data + cursor.offset;
    if (read16(statement + 36) == uint16_t(VPIObjectKind::EventStmt)) {
      uint16_t flags = read16(statement + 38);
      if (!(flags & statementEventBlockingKnown))
        return TALOS_RT_EOF;
      outValue->kind = uint8_t(VPIPropertyValueKind::Boolean);
      outValue->payload = (flags & statementEventBlocking) != 0;
      return TALOS_RT_OK;
    }
  }
  if (selector == 20 && isStaticObjectOffset(database, cursor.offset)) {
    const uint8_t *record = database.data + cursor.offset;
    if (talos::reflection::hasVPILocalDeclarationDirection(
            read16(record + 28))) {
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Integer);
      outValue->payload = talos::reflection::decodeAssertionFormalDirection(
          read16(record + 30));
      return TALOS_RT_OK;
    }
  }
  if (talos::reflection::isVPIClockingEdgeProperty(selector) &&
      isStaticObjectOffset(database, cursor.offset)) {
    using namespace talos::reflection;
    const uint8_t *record = database.data + cursor.offset;
    if (!isVPIClockingObject(read16(record + 28)))
      return TALOS_RT_EOF;
    uint16_t edge = clockingEdgeField(read16(record + 30), selector);
    if (!(edge & clockingEdgePresent))
      return TALOS_RT_EOF;
    outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
    outValue->payload = vpiClockingEdgeValue(edge);
    return TALOS_RT_OK;
  }
  if ((talos::reflection::isModulePathProperty(selector) ||
       talos::reflection::isPathTermProperty(selector)) &&
      isStaticObjectOffset(database, cursor.offset)) {
    using namespace talos::reflection;
    const uint8_t *record = database.data + cursor.offset;
    uint16_t kind = read16(record + 28);
    if (kind == uint16_t(VPIObjectKind::ModPath) &&
        isModulePathProperty(selector)) {
      outValue->kind = uint8_t(selector == 71 ? VPIPropertyValueKind::Boolean
                                              : VPIPropertyValueKind::Integer);
      outValue->payload = modulePathProperty(selector, read16(record + 30));
      return TALOS_RT_OK;
    }
    if (kind == uint16_t(VPIObjectKind::PathTerm) &&
        isPathTermProperty(selector)) {
      outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
      outValue->payload = pathTermProperty(selector, read16(record + 30));
      return TALOS_RT_OK;
    }
  }
  if ((selector == 36 || selector == 38) &&
      isStaticObjectOffset(database, cursor.offset)) {
    using namespace talos::reflection;
    const uint8_t *record = database.data + cursor.offset;
    uint16_t kind = read16(record + 28);
    if ((selector == 36 && kind == uint16_t(VPIObjectKind::TchkTerm)) ||
        (selector == 38 && kind == uint16_t(VPIObjectKind::Tchk))) {
      outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
      outValue->payload =
          read16(record + 30) &
          (selector == 36 ? timingCheckEdgeMask : timingCheckTypeMask);
      return TALOS_RT_OK;
    }
  }
  auto assertionBits =
      talos::reflection::concurrentAssertionPropertyBits(selector);
  if (assertionBits.known && isStaticObjectOffset(database, cursor.offset)) {
    if (!talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcurrentAssertionObjects,
            read16(database.data + cursor.offset + 28)))
      return TALOS_RT_EOF;
    uint16_t flags = read16(database.data + cursor.offset + 30);
    if (!(flags & assertionBits.known))
      return TALOS_RT_EOF;
    outValue->kind = uint8_t(talos::reflection::VPIPropertyValueKind::Boolean);
    outValue->payload = (flags & assertionBits.value) != 0;
    return TALOS_RT_OK;
  }
  uint32_t expressionRootIndex = 0, expressionOrdinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (expressionForCursor(database, cursor.offset, expressionRootIndex,
                          expressionOrdinal, root, recipe, node)) {
    if (!talos::reflection::findVPIProperty(read16(node), selector))
      return TALOS_RT_EOF;
    if (selector == 2 && isClockingReferenceNode(node)) {
      uint64_t offset = database.strings + read32(node + 28);
      std::string_view name;
      if (!getString(database, offset, name))
        return TALOS_RT_INVALID_DESIGN;
      outValue->kind = uint8_t(talos::reflection::VPIPropertyValueKind::String);
      outValue->payload = offset;
      outValue->stringData = reinterpret_cast<const uint8_t *>(name.data());
      outValue->stringSize = name.size();
      return TALOS_RT_OK;
    }
    if ((selector == 39 &&
         (read16(node) ==
              uint32_t(talos::reflection::VPIObjectKind::Operation) ||
          talos::reflection::isVPIMatchAssignment(read16(node)))) ||
        (selector == 40 &&
         read16(node) ==
             uint32_t(talos::reflection::VPIObjectKind::Constant)) ||
        (selector == 72 &&
         read16(node) ==
             uint32_t(talos::reflection::VPIObjectKind::IndexedPartSelect))) {
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Integer);
      uint16_t code = read16(node + 2);
      outValue->payload =
          selector == 40 && talos::reflection::isVPIUnbasedLiteralCode(code)
              ? talos::reflection::vpiIntegerConstant
              : code;
      return TALOS_RT_OK;
    }
    if (selector == 41 &&
        talos::reflection::isVPIMatchAssignment(read16(node))) {
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Boolean);
      outValue->payload = 1; // Match assignments are blocking.
      return TALOS_RT_OK;
    }
    if (selector == 656 /* vpiOpStrong */ && read32(node + 4) == UINT32_MAX) {
      auto flags = talos::reflection::expressionSourceFlags(read32(node + 28));
      if (!(flags & talos::reflection::expressionStrengthKnown))
        return TALOS_RT_EOF;
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Boolean);
      outValue->payload = (flags & talos::reflection::expressionStrong) != 0;
      return TALOS_RT_OK;
    }
    if (selector == 6 && read32(node + 20)) {
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Integer);
      outValue->payload = read32(node + 20);
      return TALOS_RT_OK;
    }
    if (selector == 5 && read32(node + 16) != UINT32_MAX) {
      std::string_view value;
      if (!getString(database, database.strings + read32(node + 16), value))
        return TALOS_RT_INVALID_DESIGN;
      outValue->kind = uint8_t(talos::reflection::VPIPropertyValueKind::String);
      outValue->stringData = reinterpret_cast<const uint8_t *>(value.data());
      outValue->stringSize = value.size();
      outValue->payload = database.strings + read32(node + 16);
      return TALOS_RT_OK;
    }
    return TALOS_RT_EOF;
  }
  uint32_t virtualScope = 0;
  uint32_t virtualMember = 0;
  const uint8_t *member = nullptr;
  if (virtualMemberForCursor(database, cursor.offset, virtualScope,
                             virtualMember, member)) {
    using Kind = talos::reflection::VPIObjectKind;
    bool parameter =
        read16(member + 16) == static_cast<uint16_t>(Kind::Parameter) ||
        read16(member + 16) == static_cast<uint16_t>(Kind::TypeParameter);
    if (definitionAssignment(member) && selector == 21 /* vpiConnByName */) {
      outValue->kind =
          uint8_t(talos::reflection::VPIPropertyValueKind::Boolean);
      outValue->payload =
          (read16(member + 18) & kDefinitionAssignmentNamed) != 0;
      return TALOS_RT_OK;
    }
    if (!parameter)
      return TALOS_RT_EOF;
    if (selector == 2 /* vpiName */) {
      std::string_view name;
      if (!getString(database, database.strings + read32(member), name))
        return TALOS_RT_INVALID_DESIGN;
      outValue->kind =
          static_cast<uint8_t>(talos::reflection::VPIPropertyValueKind::String);
      outValue->payload = database.strings + read32(member);
      outValue->stringData = reinterpret_cast<const uint8_t *>(name.data());
      outValue->stringSize = name.size();
      return TALOS_RT_OK;
    }
    if (selector == 70 /* vpiLocalParam */) {
      outValue->kind = static_cast<uint8_t>(
          talos::reflection::VPIPropertyValueKind::Boolean);
      outValue->payload =
          (read16(member + 18) & kDefinitionParameterLocal) != 0;
      return TALOS_RT_OK;
    }
    return TALOS_RT_EOF;
  }
  talos::reflection::TableKind table;
  uint32_t sourceIndex = 0;
  if (!relationSourceForCursor(database, cursor.offset, table, sourceIndex))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t packedSource = 0;
  if (!talos::reflection::tryPackTableIndex(table, sourceIndex, packedSource))
    return TALOS_RT_INVALID_HANDLE;

  // Definition-backed properties are the common path for elaborated module,
  // interface, program, and built-in primitive instances. Validated images
  // cannot also carry a fixed row for these selectors on a bound source, so
  // avoid a guaranteed miss in the larger general property table.
  bool definitionDirective = table == talos::reflection::TableKind::Scope &&
                             (selector == 13 || selector == 14);
  if (selector == 9 || selector == 15 || selector == 16 || selector == 33 ||
      definitionDirective) {
    uint32_t low = 0;
    uint32_t high = static_cast<uint32_t>(database.definitionBindingCount);
    while (low != high) {
      uint32_t middle = low + (high - low) / 2;
      const uint8_t *binding = database.data + database.definitionBindings +
                               uint64_t{middle} * kDefinitionBindingSize;
      if (read32(binding) < packedSource)
        low = middle + 1;
      else
        high = middle;
    }
    if (low != database.definitionBindingCount) {
      const uint8_t *binding = database.data + database.definitionBindings +
                               uint64_t{low} * kDefinitionBindingSize;
      if (read32(binding) == packedSource) {
        uint32_t definitionIndex = read32(binding + 4);
        if (definitionIndex >= database.definitionCount)
          return TALOS_RT_INVALID_DESIGN;
        const uint8_t *definition = database.data + database.definitions +
                                    uint64_t{definitionIndex} * kDefinitionSize;
        if (selector == 13 || selector == 14 || selector == 33) {
          using namespace talos::reflection;
          bool instance = vpiObjectSetContains(
              VPIObjectSetID::DefinitionInstanceObjects, read16(definition));
          if (instance == (selector == 33))
            return TALOS_RT_EOF;
          uint16_t flags = read16(definition + 2);
          uint16_t value = selector == 13   ? definitionDefaultNetType(flags)
                           : selector == 14 ? definitionUnconnectedDrive(flags)
                                            : flags;
          if (!value)
            return TALOS_RT_EOF;
          outValue->kind = uint8_t(VPIPropertyValueKind::Integer);
          outValue->payload = value;
          return TALOS_RT_OK;
        }
        if (selector == 16) {
          uint32_t line = read32(definition + 12);
          if (line == 0)
            return TALOS_RT_EOF;
          outValue->kind = static_cast<uint8_t>(
              talos::reflection::VPIPropertyValueKind::Integer);
          outValue->payload = line;
          return TALOS_RT_OK;
        }
        uint32_t relative = read32(definition + (selector == 9 ? 4 : 8));
        if (relative == 0)
          return TALOS_RT_EOF;
        outValue->kind = static_cast<uint8_t>(
            talos::reflection::VPIPropertyValueKind::String);
        outValue->payload = database.strings + relative;
        std::string_view value;
        if (!getString(database, outValue->payload, value))
          return TALOS_RT_INVALID_DESIGN;
        outValue->stringData = reinterpret_cast<const uint8_t *>(value.data());
        outValue->stringSize = value.size();
        return TALOS_RT_OK;
      }
    }
  }

  uint32_t low = 0;
  uint32_t high = static_cast<uint32_t>(database.fixedPropertyCount);
  uint16_t compactSelector = static_cast<uint16_t>(selector);
  while (low != high) {
    uint32_t middle = low + (high - low) / 2;
    const uint8_t *record = database.data + database.fixedProperties +
                            uint64_t{middle} * kFixedPropertySize;
    uint32_t recordSource = read32(record);
    uint16_t recordSelector = read16(record + 4);
    if (recordSource < packedSource ||
        (recordSource == packedSource && recordSelector < compactSelector))
      low = middle + 1;
    else
      high = middle;
  }
  if (low != database.fixedPropertyCount) {
    const uint8_t *record = database.data + database.fixedProperties +
                            uint64_t{low} * kFixedPropertySize;
    if (read32(record) == packedSource &&
        read16(record + 4) == compactSelector) {
      outValue->kind = static_cast<uint8_t>(read16(record + 6));
      outValue->payload = read64(record + 8);
      if (outValue->kind ==
          static_cast<uint8_t>(
              talos::reflection::VPIPropertyValueKind::String)) {
        std::string_view value;
        if (!getString(database, outValue->payload, value))
          return TALOS_RT_INVALID_DESIGN;
        outValue->stringData = reinterpret_cast<const uint8_t *>(value.data());
        outValue->stringSize = value.size();
      }
      return TALOS_RT_OK;
    }
  }

  // Static driver defaults need no per-instance property rows. Explicit
  // overrides above take precedence; gate defaults reuse the shared subtype.
  if (selector == 31 || selector == 32) {
    uint32_t kind = 0;
    if (designVPIType(database, cursor, &kind) != TALOS_RT_OK)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t strength = 0;
    using Kind = talos::reflection::VPIObjectKind;
    if (kind == static_cast<uint32_t>(Kind::ContAssign))
      strength = 64;
    else if (kind == static_cast<uint32_t>(Kind::Gate)) {
      VPIFixedPropertyValue primitive{};
      auto status = designVPIFixedProperty(database, cursor, 33, &primitive);
      if (status != TALOS_RT_OK)
        return status;
      const auto *subtype = talos::reflection::findVPIBuiltinPrimitive(
          static_cast<uint32_t>(primitive.payload));
      if (subtype && subtype->objectKind == kind)
        strength = subtype->defaultDriveStrength;
    }
    if (strength) {
      outValue->kind = static_cast<uint8_t>(
          talos::reflection::VPIPropertyValueKind::Integer);
      outValue->payload = strength;
      return TALOS_RT_OK;
    }
  }

  return TALOS_RT_EOF;
}

namespace {

talos_rt_status designVPIResolvedNetType(const Database &database,
                                         talos_rt_design_cursor_v1 cursor,
                                         uint64_t bitOffset, uint64_t bitWidth,
                                         uint32_t *outType) {
  if (!isObjectOffset(database, cursor.offset) || bitWidth == 0)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t objectIndex =
      static_cast<uint32_t>((cursor.offset - database.objects) / kObjectSize);
  const uint8_t *object = database.data + cursor.offset;
  uint64_t width = read64(object + 56);
  if (recordKind(object) != TALOS_RT_DESIGN_RECORD_NET || bitOffset > width ||
      bitWidth > width - bitOffset)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_status simulated =
      simulatedNetObjectIndex(database, objectIndex, objectIndex);
  if (simulated != TALOS_RT_OK)
    return simulated;
  object =
      database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
  uint64_t simulatedWidth = read64(object + 56);
  if (bitOffset > simulatedWidth || bitWidth > simulatedWidth - bitOffset)
    return TALOS_RT_INVALID_DESIGN;

  // Find the last run whose start is not after the selected first bit.
  uint64_t low = 0;
  uint64_t high = database.resolvedNetRunCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *run = database.data + database.resolvedNetRuns +
                         uint64_t{middle} * kResolvedNetRunSize;
    uint32_t runObject = read32(run);
    uint64_t runFirst = read64(run + 8);
    if (runObject < objectIndex ||
        (runObject == objectIndex && runFirst <= bitOffset))
      low = middle + 1;
    else
      high = middle;
  }
  if (low == 0)
    return TALOS_RT_EOF;
  uint64_t index = low - 1;
  uint64_t selectedEnd = bitOffset + bitWidth;
  uint64_t covered = bitOffset;
  uint32_t selectedType = 0;
  while (covered != selectedEnd && index < database.resolvedNetRunCount) {
    const uint8_t *run = database.data + database.resolvedNetRuns +
                         uint64_t{index} * kResolvedNetRunSize;
    uint32_t runObject = read32(run);
    uint32_t runType = read32(run + 4);
    uint64_t runFirst = read64(run + 8);
    uint64_t runEnd = runFirst + read64(run + 16);
    if (runObject != objectIndex || runFirst > covered || runEnd <= covered ||
        (selectedType != 0 && runType != selectedType))
      return TALOS_RT_EOF;
    selectedType = runType;
    covered = std::min(selectedEnd, runEnd);
    ++index;
  }
  if (covered != selectedEnd || selectedType == 0)
    return TALOS_RT_EOF;
  *outType = selectedType;
  return TALOS_RT_OK;
}

talos_rt_status designVPINetDelay(const Database &database,
                                  talos_rt_design_cursor_v1 cursor,
                                  uint64_t bitOffset, uint64_t bitWidth,
                                  VPINetDelayValue *outDelay) {
  if (!isObjectOffset(database, cursor.offset) || bitWidth == 0)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t objectIndex =
      static_cast<uint32_t>((cursor.offset - database.objects) / kObjectSize);
  const uint8_t *object = database.data + cursor.offset;
  uint64_t width = read64(object + 56);
  if (recordKind(object) != TALOS_RT_DESIGN_RECORD_NET || bitOffset > width ||
      bitWidth > width - bitOffset)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_status simulated =
      simulatedNetObjectIndex(database, objectIndex, objectIndex);
  if (simulated != TALOS_RT_OK)
    return simulated;
  object =
      database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
  uint64_t simulatedWidth = read64(object + 56);
  if (bitOffset > simulatedWidth || bitWidth > simulatedWidth - bitOffset)
    return TALOS_RT_INVALID_DESIGN;

  uint64_t low = 0;
  uint64_t high = database.netDelayRunCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *run =
        database.data + database.netDelayRuns + middle * kNetDelayRunSize;
    uint32_t runObject = read32(run);
    uint64_t runFirst = read64(run + 8);
    if (runObject < objectIndex ||
        (runObject == objectIndex && runFirst <= bitOffset))
      low = middle + 1;
    else
      high = middle;
  }
  uint64_t index = low;
  uint64_t selectedEnd = bitOffset + bitWidth;
  uint64_t covered = bitOffset;
  VPINetDelayValue selected{};
  if (low != 0) {
    const uint8_t *previous =
        database.data + database.netDelayRuns + (low - 1) * kNetDelayRunSize;
    uint64_t previousFirst = read64(previous + 8);
    uint64_t previousEnd = previousFirst + read64(previous + 16);
    if (read32(previous) == objectIndex && previousFirst <= bitOffset &&
        previousEnd > bitOffset) {
      selected = {readI64(previous + 24), readI64(previous + 32),
                  readI64(previous + 40)};
      covered = std::min(selectedEnd, previousEnd);
    }
  }
  while (covered != selectedEnd && index < database.netDelayRunCount) {
    const uint8_t *run =
        database.data + database.netDelayRuns + index * kNetDelayRunSize;
    uint32_t runObject = read32(run);
    uint64_t runFirst = read64(run + 8);
    uint64_t runEnd = runFirst + read64(run + 16);
    VPINetDelayValue delay{readI64(run + 24), readI64(run + 32),
                           readI64(run + 40)};
    if (runObject != objectIndex || runFirst >= selectedEnd)
      break;
    if (runEnd <= covered) {
      ++index;
      continue;
    }
    // A gap is an explicit zero-delay region.
    if (runFirst > covered) {
      if (selected.rise != 0 || selected.fall != 0 || selected.third != 0)
        return TALOS_RT_EOF;
      covered = runFirst;
    }
    if (selected.rise != delay.rise || selected.fall != delay.fall ||
        selected.third != delay.third)
      return TALOS_RT_EOF;
    covered = std::min(selectedEnd, runEnd);
    ++index;
  }
  if (covered != selectedEnd &&
      (selected.rise != 0 || selected.fall != 0 || selected.third != 0))
    return TALOS_RT_EOF;
  *outDelay = selected;
  return TALOS_RT_OK;
}

talos_rt_status designVPIStatementScope(const Database &database,
                                        talos_rt_design_cursor_v1 statement,
                                        talos_rt_design_cursor_v1 *outScope) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t scope = read32(database.data + statement.offset + 12);
  if (scope >= database.scopeCount)
    return TALOS_RT_INVALID_DESIGN;
  outScope->offset = database.scopes + uint64_t{scope} * kScopeSize;
  return TALOS_RT_OK;
}

talos_rt_status designVPIStatementEnclosingScope(
    const Database &database, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outScope, bool *outStatement) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t sourceIndex = static_cast<uint32_t>(
      (statement.offset - database.statements) / kStatementSize);
  talos::reflection::TableKind targetTable;
  uint32_t targetIndex = 0;
  if (!effectiveStatementScope(database, sourceIndex, targetTable, targetIndex))
    return TALOS_RT_INVALID_DESIGN;
  outScope->offset = tableOffset(database, targetTable, targetIndex);
  *outStatement = targetTable == talos::reflection::TableKind::Statement;
  return TALOS_RT_OK;
}

talos_rt_status designVPIStatementParent(const Database &database,
                                         talos_rt_design_cursor_v1 statement,
                                         talos_rt_design_cursor_v1 *outParent) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t parent = read32(database.data + statement.offset + 16);
  if (parent == UINT32_MAX) {
    *outParent = {};
    return TALOS_RT_EOF;
  }
  if (parent >= database.statementCount)
    return TALOS_RT_INVALID_DESIGN;
  outParent->offset = database.statements + uint64_t{parent} * kStatementSize;
  return TALOS_RT_OK;
}

talos_rt_status designVPIStatementOwner(const Database &database,
                                        talos_rt_design_cursor_v1 statement,
                                        talos_rt_design_cursor_v1 *outOwner) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  uint32_t owner = read32(database.data + statement.offset + 8);
  if (owner == UINT32_MAX) {
    *outOwner = {};
    return TALOS_RT_EOF;
  }
  if (owner >= database.objectCount)
    return TALOS_RT_INVALID_DESIGN;
  outOwner->offset = database.objects + uint64_t{owner} * kObjectSize;
  return TALOS_RT_OK;
}

talos_rt_status designVPIStatementIsScope(const Database &database,
                                          talos_rt_design_cursor_v1 statement,
                                          bool *outIsScope) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  *outIsScope = (read16(database.data + statement.offset + 38) &
                 TALOS_RT_DESIGN_STATEMENT_SCOPE) != 0;
  return TALOS_RT_OK;
}

talos_rt_status
designVPIStatementIsProtected(const Database &database,
                              talos_rt_design_cursor_v1 statement,
                              bool *outIsProtected) {
  if (!isStatementOffset(database, statement.offset))
    return TALOS_RT_INVALID_HANDLE;
  *outIsProtected = (read16(database.data + statement.offset + 38) &
                     TALOS_RT_DESIGN_STATEMENT_PROTECTED) != 0;
  return TALOS_RT_OK;
}

} // namespace

talos_rt_status
talos_rt_cached_vpi_scope(const talos_rt_context *context, uint64_t scopeID,
                          talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  if (scopeID == 0)
    return TALOS_RT_EOF;
  // Validation guarantees unique scope IDs, but deliberately permits any
  // physical table order. Do not binary-search compiler-specific ordering.
  for (uint64_t index = 0; index != database->scopeCount; ++index) {
    uint64_t offset = database->scopes + index * kScopeSize;
    talos::reflection::ScopeView scope(database->data + offset);
    if (scope.getID() == scopeID) {
      outCursor->offset = offset;
      return TALOS_RT_OK;
    }
  }
  return TALOS_RT_EOF;
}

std::optional<uint64_t> talos_rt_cached_vpi_coverage_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 instance) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database || !isScopeOffset(*database, instance.offset))
    return std::nullopt;
  uint64_t scopeIndex = (instance.offset - database->scopes) / kScopeSize;
  auto bindings = coverageScopeTable(*database);
  uint64_t first = 0, last = bindings.count;
  while (first < last) {
    uint64_t middle = first + (last - first) / 2;
    auto row = bindings.row(middle);
    if (row.getScopeIndex() == scopeIndex)
      return row.getCoverageID();
    if (row.getScopeIndex() < scopeIndex)
      first = middle + 1;
    else
      last = middle;
  }
  return std::nullopt;
}

std::optional<int32_t> talos_rt_cached_vpi_module_time_precision(
    const talos_rt_context *context) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database || context->dpiScopes.empty())
    return std::nullopt;
  std::optional<int32_t> precision;
  for (uint64_t index = 0; index != database->scopeCount; ++index) {
    const uint8_t *record =
        database->data + database->scopes + index * kScopeSize;
    if (recordVPIKind(record) !=
        uint32_t(talos::reflection::VPIObjectKind::Module))
      continue;
    uint64_t id = talos::reflection::ScopeView(record).getID();
    if (id >= context->dpiScopes.size())
      continue;
    int32_t candidate = context->dpiScopes[id]->timePrecision;
    if (!precision || candidate < *precision)
      precision = candidate;
    if (candidate == context->execution->dpi_time_precision)
      break;
  }
  return precision;
}

namespace {

void decodeFrameLocalBinding(const Database &database,
                             talos::reflection::FrameLocalBindingView binding,
                             VPIFrameLocalBinding &result) noexcept {
  result.id = binding.getID();
  result.declaration.offset =
      database.objects + uint64_t{binding.getObjectIndex()} * kObjectSize;
  result.lexicalCodeUnitID =
      read64(database.data + database.objects +
             uint64_t{binding.getOwnerCodeUnitIndex()} * kObjectSize + 8);
  (void)packedFrameLocalScopeOffset(database, binding.getScopeIndexAndTable(),
                                    result.scope.offset);
  result.ordinal = binding.getOrdinal();
}

} // namespace

talos_rt_status
talos_rt_cached_vpi_frame_local(const talos_rt_context *context, uint64_t id,
                                VPIFrameLocalBinding *outBinding) noexcept {
  if (!outBinding)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBinding = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->frameLocalBindingCount;
  while (low < high) {
    const uint64_t middle = low + (high - low) / 2;
    talos::reflection::FrameLocalBindingView binding(
        database->data + database->frameLocalBindings +
        middle * kFrameLocalBindingSize);
    if (binding.getID() < id)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->frameLocalBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::FrameLocalBindingView binding(
      database->data + database->frameLocalBindings +
      low * kFrameLocalBindingSize);
  if (binding.getID() != id)
    return TALOS_RT_EOF;
  decodeFrameLocalBinding(*database, binding, *outBinding);
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_vpi_frame_locals(
    const talos_rt_context *context, uint64_t lexicalCodeUnitID,
    talos_rt_design_cursor_v1 scope,
    std::vector<VPIFrameLocalBinding> &outBindings) noexcept {
  outBindings.clear();
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  talos::reflection::TableKind table;
  uint32_t index = 0, packed = 0;
  if (!relationSourceForCursor(*database, scope.offset, table, index) ||
      !talos::reflection::tryPackTableIndex(table, index, packed))
    return TALOS_RT_INVALID_HANDLE;
  TALOS_RT_TRY {
    std::vector<VPIFrameLocalBinding> bindings;
    for (uint64_t index = 0; index != database->frameLocalBindingCount;
         ++index) {
      talos::reflection::FrameLocalBindingView binding(
          database->data + database->frameLocalBindings +
          index * kFrameLocalBindingSize);
      if (binding.getScopeIndexAndTable() != packed)
        continue;
      VPIFrameLocalBinding local;
      decodeFrameLocalBinding(*database, binding, local);
      if (local.lexicalCodeUnitID == lexicalCodeUnitID)
        bindings.push_back(local);
    }
    std::sort(bindings.begin(), bindings.end(),
              [](const auto &left, const auto &right) {
                return left.ordinal < right.ordinal;
              });
    outBindings = std::move(bindings);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}

talos_rt_status
talos_rt_cached_vpi_statement(const talos_rt_context *context,
                              uint64_t statementID,
                              talos_rt_design_cursor_v1 *outCursor,
                              uint64_t *outOwnerCodeUnitID) noexcept {
  if (!outCursor || !outOwnerCodeUnitID)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  *outOwnerCodeUnitID = 0;
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->statementCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    const uint8_t *statement =
        database->data + database->statements + middle * kStatementSize;
    if (read64(statement) < statementID)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->statementCount)
    return TALOS_RT_EOF;
  const uint64_t offset = database->statements + low * kStatementSize;
  const uint8_t *statement = database->data + offset;
  if (read64(statement) != statementID)
    return TALOS_RT_EOF;
  uint32_t owner = read32(statement + 8);
  if (owner != UINT32_MAX)
    *outOwnerCodeUnitID = read64(database->data + database->objects +
                                 uint64_t{owner} * kObjectSize + 8);
  outCursor->offset = offset;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_initializer(const talos_rt_context *context,
                                uint64_t codeUnitID,
                                talos_rt_design_cursor_v1 *outSource) noexcept {
  if (!outSource)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSource = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t source = 0;
  if (!findInitializerSource(*database, codeUnitID, source))
    return TALOS_RT_EOF;
  return packedObjectReferenceOffset(*database, source, outSource->offset)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status talos_rt_cached_vpi_system_call_sites(
    const talos_rt_context *context,
    std::vector<VPISystemCallSite> &sites) noexcept {
  sites.clear();
  // A context without a design database has no source calls.
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    using namespace talos::reflection;
    for (uint64_t index = 0; index != database->callSiteBindingCount; ++index) {
      CallSiteBindingView binding(database->data + database->callSiteBindings +
                                  index * kCallSiteBindingSize);
      uint32_t packed = binding.getObjectIndexAndTable();
      uint64_t target = unpackTableIndex(packed);
      bool statement = unpackTableIndexKind(packed) == TableKind::Statement;
      uint64_t offset = statement
                            ? database->statements + target * kStatementSize
                            : database->objects + target * kObjectSize;
      uint32_t kind = statement ? read16(database->data + offset + 36)
                                : recordVPIKind(database->data + offset);
      if (kind != uint32_t(VPIObjectKind::SysTaskCall) &&
          kind != uint32_t(VPIObjectKind::SysFuncCall))
        continue;
      bool user = binding.getFlags() & callSiteUserSystemTask;
      sites.push_back({talos_rt_design_cursor_v1{offset}, statement,
                       user ? binding.getReserved() : UINT32_MAX});
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

talos_rt_status talos_rt_cached_vpi_call(const talos_rt_context *context,
                                         uint64_t callID,
                                         talos_rt_design_cursor_v1 *outCursor,
                                         uint64_t *outOwnerCodeUnitID,
                                         bool *outIsStatement) noexcept {
  if (!outCursor || !outOwnerCodeUnitID || !outIsStatement)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  *outOwnerCodeUnitID = 0;
  *outIsStatement = false;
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
  uint32_t packed = binding.getObjectIndexAndTable();
  uint32_t index = talos::reflection::unpackTableIndex(packed);
  *outIsStatement = talos::reflection::unpackTableIndexKind(packed) ==
                    talos::reflection::TableKind::Statement;
  outCursor->offset =
      *outIsStatement ? database->statements + uint64_t{index} * kStatementSize
                      : database->objects + uint64_t{index} * kObjectSize;
  *outOwnerCodeUnitID =
      read64(database->data + database->objects +
             uint64_t{binding.getOwnerCodeUnitIndex()} * kObjectSize + 8);
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_code_unit_transport(const talos_rt_context *context,
                                        uint64_t codeUnitID,
                                        bool *outIsTask) noexcept {
  if (!outIsTask)
    return TALOS_RT_INVALID_ARGUMENT;
  *outIsTask = false;
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  for (uint64_t index = 0; index != database->objectCount; ++index) {
    const uint8_t *object =
        database->data + database->objects + index * kObjectSize;
    const uint32_t kind = recordKind(object);
    if ((kind != TALOS_RT_DESIGN_RECORD_PROCESS &&
         kind != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
        read64(object + 8) != codeUnitID)
      continue;
    uint32_t packedSource = 0;
    uint64_t sourceOffset = 0;
    if (!findCallableSource(*database, static_cast<uint32_t>(index),
                            packedSource, sourceOffset))
      return TALOS_RT_EOF;
    // The validated mapping proves TaskViaFunction explicitly. The physical
    // record decides scheduler handoff; source identity still controls the
    // independent call-target proof and the public Frame scope.
    *outIsTask = kind == TALOS_RT_DESIGN_RECORD_PROCESS;
    return TALOS_RT_OK;
  }
  return TALOS_RT_EOF;
}

talos_rt_status
talos_rt_cached_vpi_code_unit_scope(const talos_rt_context *context,
                                    uint64_t codeUnitID,
                                    talos_rt_design_cursor_v1 *outCursor,
                                    uint64_t *outLexicalCodeUnitID) noexcept {
  if (!outCursor || !outLexicalCodeUnitID)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  *outLexicalCodeUnitID = 0;
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t found = 0;
  for (uint64_t index = 0; index != database->objectCount; ++index) {
    const uint64_t offset = database->objects + index * kObjectSize;
    const uint8_t *object = database->data + offset;
    if ((recordKind(object) != TALOS_RT_DESIGN_RECORD_PROCESS &&
         recordKind(object) != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
        read64(object + 8) != codeUnitID)
      continue;
    if (found)
      return TALOS_RT_INVALID_DESIGN;
    found = offset;
  }
  if (!found)
    return TALOS_RT_EOF;
  const uint8_t *object = database->data + found;
  uint32_t packedSource = 0;
  uint64_t sourceOffset = 0;
  if (findCallableSource(
          *database,
          static_cast<uint32_t>((found - database->objects) / kObjectSize),
          packedSource, sourceOffset)) {
    outCursor->offset = sourceOffset;
    *outLexicalCodeUnitID = codeUnitID;
    return TALOS_RT_OK;
  }
  if (read32(object + 4) & TALOS_RT_DESIGN_CAP_INTERNAL) {
    talos_rt_design_cursor_v1 origin{};
    auto status =
        talos_rt_cached_vpi_thread_origin(context, codeUnitID, &origin);
    if (status != TALOS_RT_OK)
      return status;
    const uint8_t *statement = database->data + origin.offset;
    uint32_t owner = read32(statement + 8);
    if (owner == UINT32_MAX)
      return TALOS_RT_EOF;
    const uint8_t *lexicalOwner =
        database->data + database->objects + uint64_t{owner} * kObjectSize;
    bool isStatement = false;
    status = talos_rt_cached_vpi_statement_enclosing_scope(
        context, origin, outCursor, &isStatement);
    if (status == TALOS_RT_OK)
      *outLexicalCodeUnitID = read64(lexicalOwner + 8);
    return status;
  }
  const auto *kind =
      talos::reflection::findVPIObjectKind(recordVPIKind(object));
  outCursor->offset =
      kind && (kind->families & talos::reflection::vpiFamilyMask(
                                    talos::reflection::VPIObjectFamily::Scope))
          ? found
          : read64(object + 16);
  *outLexicalCodeUnitID = codeUnitID;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_code_unit_name(const talos_rt_context *context,
                                               uint64_t codeUnitID,
                                               const uint8_t **outData,
                                               uint64_t *outSize) noexcept {
  if (!outData || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  *outData = nullptr;
  *outSize = 0;
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  for (uint64_t index = 0; index != database->objectCount; ++index) {
    const uint64_t offset = database->objects + index * kObjectSize;
    const uint8_t *object = database->data + offset;
    if ((recordKind(object) != TALOS_RT_DESIGN_RECORD_PROCESS &&
         recordKind(object) != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
        read64(object + 8) != codeUnitID)
      continue;
    return talos_rt_cached_design_name(context, {offset}, outData, outSize);
  }
  return TALOS_RT_EOF;
}

talos_rt_status
talos_rt_cached_vpi_resolution_target(const talos_rt_context *context,
                                      uint64_t netID,
                                      uint64_t calleeCodeUnitID) noexcept {
  talos_rt_design_cursor_v1 net{}, function{};
  auto status =
      talos_rt_cached_vpi_net_resolution(context, netID, &net, &function);
  if (status != TALOS_RT_OK)
    return status;
  const Database *database = cachedDatabase(context);
  for (uint32_t index = 0; index != database->objectCount; ++index) {
    const uint8_t *unit =
        database->data + database->objects + uint64_t{index} * kObjectSize;
    if (recordKind(unit) != TALOS_RT_DESIGN_RECORD_FUNCTION ||
        read64(unit + 8) != calleeCodeUnitID)
      continue;
    uint32_t packed = 0;
    uint64_t source = 0;
    return findCallableSource(*database, index, packed, source) &&
                   source == function.offset
               ? TALOS_RT_OK
               : TALOS_RT_EOF;
  }
  return TALOS_RT_EOF;
}

talos_rt_status
talos_rt_cached_vpi_export_target(const talos_rt_context *context,
                                  uint64_t codeUnitID, uint64_t scopeID,
                                  bool isTask) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  for (uint32_t index = 0; index != database->objectCount; ++index) {
    const uint8_t *unit =
        database->data + database->objects + uint64_t{index} * kObjectSize;
    if (recordKind(unit) != (isTask ? TALOS_RT_DESIGN_RECORD_PROCESS
                                    : TALOS_RT_DESIGN_RECORD_FUNCTION) ||
        read64(unit + 8) != codeUnitID)
      continue;
    uint32_t packed = 0;
    uint64_t source = 0;
    if (!findCallableSource(*database, index, packed, source) ||
        objectReferenceVPIKind(*database, source) !=
            static_cast<uint32_t>(
                isTask ? talos::reflection::VPIObjectKind::Task
                       : talos::reflection::VPIObjectKind::Function))
      return TALOS_RT_EOF;
    uint64_t scope = read64(unit + 16);
    return isScopeOffset(*database, scope) &&
                   read64(database->data + scope + 8) == scopeID
               ? TALOS_RT_OK
               : TALOS_RT_EOF;
  }
  return TALOS_RT_EOF;
}

talos_rt_status talos_rt_cached_vpi_frame_origin(
    const talos_rt_context *context, uint32_t originKind, uint64_t originID,
    talos_rt_design_cursor_v1 *outCursor, bool *outIsStatement) noexcept {
  if (!outCursor || !outIsStatement)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  *outIsStatement = false;
  switch (originKind) {
  case 4:
  case 0: {
    uint64_t lexicalOwner = 0;
    auto status = talos_rt_cached_vpi_code_unit_scope(context, originID,
                                                      outCursor, &lexicalOwner);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t kind = 0;
    status = talos_rt_cached_vpi_type(context, *outCursor, &kind);
    const auto *edge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Frame),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::OriginRel),
        talos::reflection::VPITraversalMode::Handle);
    if (status != TALOS_RT_OK || !edge ||
        !talos::reflection::vpiObjectSetContains(edge->targets, kind)) {
      *outCursor = {};
      return status == TALOS_RT_OK ? TALOS_RT_EOF : status;
    }
    *outIsStatement =
        isStatementOffset(*cachedDatabase(context), outCursor->offset);
    return TALOS_RT_OK;
  }
  case 1: {
    uint64_t owner = 0;
    talos_rt_design_cursor_v1 call{};
    bool statement = false;
    auto status =
        talos_rt_cached_vpi_call(context, originID, &call, &owner, &statement);
    if (status != TALOS_RT_OK)
      return status;
    uint32_t kind = 0;
    status = talos_rt_cached_vpi_type(context, call, &kind);
    if (status != TALOS_RT_OK)
      return status;
    const auto *edge = talos::reflection::findVPITraversal(
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Frame),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::OriginRel),
        talos::reflection::VPITraversalMode::Handle);
    if (!edge || !talos::reflection::vpiObjectSetContains(edge->targets, kind))
      return TALOS_RT_EOF;
    *outCursor = call;
    *outIsStatement = statement;
    return TALOS_RT_OK;
  }
  case 2: {
    uint64_t owner = 0;
    talos_rt_design_cursor_v1 statement{};
    auto status =
        talos_rt_cached_vpi_statement(context, originID, &statement, &owner);
    if (status != TALOS_RT_OK)
      return status;
    const Database *database = cachedDatabase(context);
    if (!(read16(database->data + statement.offset + 38) &
          TALOS_RT_DESIGN_STATEMENT_SCOPE))
      return TALOS_RT_EOF;
    *outCursor = statement;
    *outIsStatement = true;
    return TALOS_RT_OK;
  }
  case 3: {
    talos_rt_design_cursor_v1 function{};
    return talos_rt_cached_vpi_net_resolution(context, originID, outCursor,
                                              &function);
  }
  default:
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

talos_rt_status talos_rt_cached_vpi_thread_origin(
    const talos_rt_context *context, uint64_t codeUnitID,
    talos_rt_design_cursor_v1 *outStatement) noexcept {
  if (!outStatement)
    return TALOS_RT_INVALID_ARGUMENT;
  *outStatement = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->threadOriginBindingCount;
  while (low < high) {
    const uint64_t middle = low + (high - low) / 2;
    talos::reflection::ThreadOriginBindingView binding(
        database->data + database->threadOriginBindings +
        middle * kThreadOriginBindingSize);
    if (binding.getCodeUnitID() < codeUnitID)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->threadOriginBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::ThreadOriginBindingView binding(
      database->data + database->threadOriginBindings +
      low * kThreadOriginBindingSize);
  if (binding.getCodeUnitID() != codeUnitID)
    return TALOS_RT_EOF;
  outStatement->offset = database->statements +
                         uint64_t{binding.getStatementIndex()} * kStatementSize;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_event_binding(const talos_rt_context *context,
                                  talos_rt_design_cursor_v1 event,
                                  uint64_t *outEventID) noexcept {
  if (!outEventID)
    return TALOS_RT_INVALID_ARGUMENT;
  *outEventID = 0;
  const Database *database = cachedDatabase(context);
  uint32_t packed = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, event.offset, packed))
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->eventBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::EventBindingView binding(
        database->data + database->eventBindings + middle * kEventBindingSize);
    if (binding.getEventIndexAndTable() < packed)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->eventBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::EventBindingView binding(
      database->data + database->eventBindings + low * kEventBindingSize);
  if (binding.getEventIndexAndTable() != packed)
    return TALOS_RT_EOF;
  *outEventID = binding.getEventID();
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_modport_binding(const talos_rt_context *context,
                                    talos_rt_design_cursor_v1 modport,
                                    VPIModportBinding *outBinding) noexcept {
  if (!outBinding)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBinding = {};
  const Database *database = cachedDatabase(context);
  uint32_t packed = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, modport.offset, packed))
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->modportBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::ModportBindingView binding(database->data +
                                                  database->modportBindings +
                                                  middle * kModportBindingSize);
    if (binding.getModportIndexAndTable() < packed)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->modportBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::ModportBindingView binding(
      database->data + database->modportBindings + low * kModportBindingSize);
  if (binding.getModportIndexAndTable() != packed)
    return TALOS_RT_EOF;
  std::string_view name;
  if (!getString(*database, database->strings + binding.getName(), name))
    return TALOS_RT_INVALID_DESIGN;
  outBinding->scope.offset =
      database->scopes + uint64_t{binding.getScopeIndex()} * kScopeSize;
  outBinding->name = reinterpret_cast<const uint8_t *>(name.data());
  outBinding->nameSize = name.size();
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_vpi_class_typespec(
    const talos_rt_context *context, uint64_t classID,
    talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->classTypeBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::ClassTypeBindingView binding(
        database->data + database->classTypeBindings +
        middle * kClassTypeBindingSize);
    if (binding.getClassID() < classID)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->classTypeBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::ClassTypeBindingView binding(database->data +
                                                  database->classTypeBindings +
                                                  low * kClassTypeBindingSize);
  if (binding.getClassID() != classID)
    return TALOS_RT_EOF;
  return packedObjectReferenceOffset(
             *database, binding.getTypespecIndexAndTable(), outCursor->offset)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status
talos_rt_cached_vpi_class_member(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 member,
                                 VPIClassMemberBinding *outBinding) noexcept {
  if (!outBinding)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBinding = {};
  const Database *database = cachedDatabase(context);
  uint32_t packed = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, member.offset, packed))
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->classMemberBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::ClassMemberBindingView binding(
        database->data + database->classMemberBindings +
        middle * kClassMemberBindingSize);
    if (binding.getMemberIndexAndTable() < packed)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->classMemberBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::ClassMemberBindingView binding(
      database->data + database->classMemberBindings +
      low * kClassMemberBindingSize);
  if (binding.getMemberIndexAndTable() != packed)
    return TALOS_RT_EOF;
  outBinding->classID = binding.getClassID();
  outBinding->byteOffset = binding.getByteOffset();
  outBinding->staticEventID = binding.getEventID();
  outBinding->isStatic = (binding.getFlags() & 1) != 0;
  outBinding->isMethod = (binding.getFlags() & 2) != 0;
  std::string_view name;
  if (!getString(*database, database->strings + binding.getName(), name))
    return TALOS_RT_INVALID_DESIGN;
  outBinding->name = reinterpret_cast<const uint8_t *>(name.data());
  outBinding->nameSize = name.size();
  if (!packedObjectReferenceOffset(*database, binding.getOwnerIndexAndTable(),
                                   outBinding->ownerScope.offset) ||
      talos_rt_cached_vpi_class_typespec(context, binding.getClassID(),
                                         &outBinding->ownerTypespec) !=
          TALOS_RT_OK ||
      (binding.getStorageIndexAndTable() != UINT32_MAX &&
       !packedObjectReferenceOffset(*database,
                                    binding.getStorageIndexAndTable(),
                                    outBinding->backingStorage.offset)))
    return TALOS_RT_INVALID_DESIGN;
  return TALOS_RT_OK;
}

static talos_rt_status
cachedLegacyMailboxElementType(const talos_rt_context *context,
                               talos_rt_design_cursor_v1 typespec,
                               talos_rt_design_cursor_v1 semantic,
                               talos_rt_design_cursor_v1 *outType) noexcept {
  if (!outType)
    return TALOS_RT_INVALID_ARGUMENT;
  *outType = {};
  const Database *database = cachedDatabase(context);
  uint32_t packed = 0;
  if (!database || semantic.offset == 0 ||
      semantic.offset > database->semanticTypeCount ||
      !packedObjectReferenceForCursor(*database, typespec.offset, packed))
    return TALOS_RT_INVALID_HANDLE;
  const uint32_t semanticIndex = static_cast<uint32_t>(semantic.offset - 1);
  const uint64_t key = (uint64_t{packed} << 32) | semanticIndex;
  uint64_t low = 0, high = database->mailboxElementBindingCount;
  while (low != high) {
    const uint64_t middle = low + (high - low) / 2;
    talos::reflection::MailboxElementBindingView binding(
        database->data + database->mailboxElementBindings +
        middle * kMailboxElementBindingSize);
    const uint64_t candidate =
        (uint64_t{binding.getTypespecIndexAndTable()} << 32) |
        binding.getSemanticTypeIndex();
    if (candidate < key)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->mailboxElementBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::MailboxElementBindingView binding(
      database->data + database->mailboxElementBindings +
      low * kMailboxElementBindingSize);
  if (binding.getTypespecIndexAndTable() != packed ||
      binding.getSemanticTypeIndex() != semanticIndex)
    return TALOS_RT_EOF;
  outType->offset =
      database->types + uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_value_layout_owner(const talos_rt_context *context,
                                       talos_rt_design_cursor_v1 reflectedOwner,
                                       VPIValueLayoutOwner *outOwner) noexcept {
  if (!outOwner)
    return TALOS_RT_INVALID_ARGUMENT;
  *outOwner = {};
  const Database *database = cachedDatabase(context);
  uint32_t packed = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, reflectedOwner.offset, packed))
    return TALOS_RT_INVALID_HANDLE;
  outOwner->kind = talos::reflection::ValueLayoutOwnerKind::ReflectedObject;
  outOwner->index = packed;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_cached_vpi_box_type(const talos_rt_context *context, uint64_t id,
                             VPIBoxTypeBinding *outType) noexcept {
  if (!outType)
    return TALOS_RT_INVALID_ARGUMENT;
  *outType = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint64_t low = 0, high = database->boxTypeBindingCount;
  while (low != high) {
    const uint64_t middle = low + (high - low) / 2;
    talos::reflection::BoxTypeBindingView binding(database->data +
                                                  database->boxTypeBindings +
                                                  middle * kBoxTypeBindingSize);
    if (binding.getID() < id)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->boxTypeBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::BoxTypeBindingView binding(
      database->data + database->boxTypeBindings + low * kBoxTypeBindingSize);
  if (binding.getID() != id)
    return TALOS_RT_EOF;
  outType->layout = {talos::reflection::ValueLayoutOwnerKind::BoxDescriptor,
                     static_cast<uint32_t>(low)};
  outType->semantic.offset = uint64_t{binding.getSemanticTypeIndex()} + 1;
  outType->physical.offset =
      database->types + uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_cached_vpi_value_element_type(
    const talos_rt_context *context, VPIValueLayoutOwner owner,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept {
  if (!outType)
    return TALOS_RT_INVALID_ARGUMENT;
  *outType = {};
  const Database *database = cachedDatabase(context);
  uint64_t reflectedOffset = 0;
  using OwnerKind = talos::reflection::ValueLayoutOwnerKind;
  if (!database || semantic.offset == 0 ||
      semantic.offset > database->semanticTypeCount ||
      !talos::reflection::isValidValueLayoutOwnerKind(owner.kind) ||
      (owner.kind == OwnerKind::BoxDescriptor &&
       owner.index >= database->boxTypeBindingCount) ||
      (owner.kind == OwnerKind::ReflectedObject &&
       !packedObjectReferenceOffset(*database, owner.index, reflectedOffset)))
    return TALOS_RT_INVALID_HANDLE;
  const auto key =
      std::make_tuple(static_cast<uint32_t>(owner.kind), owner.index,
                      static_cast<uint32_t>(semantic.offset - 1));
  uint64_t low = 0, high = database->valueElementBindingCount;
  while (low != high) {
    const uint64_t middle = low + (high - low) / 2;
    talos::reflection::ValueElementBindingView binding(
        database->data + database->valueElementBindings +
        middle * kValueElementBindingSize);
    const auto candidate =
        std::make_tuple(binding.getOwnerKind(), binding.getOwnerIndex(),
                        binding.getSemanticTypeIndex());
    if (candidate < key)
      low = middle + 1;
    else
      high = middle;
  }
  if (low != database->valueElementBindingCount) {
    talos::reflection::ValueElementBindingView binding(
        database->data + database->valueElementBindings +
        low * kValueElementBindingSize);
    if (std::make_tuple(binding.getOwnerKind(), binding.getOwnerIndex(),
                        binding.getSemanticTypeIndex()) == key) {
      outType->offset = database->types +
                        uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize;
      return TALOS_RT_OK;
    }
  }
  return owner.kind == OwnerKind::ReflectedObject
             ? cachedLegacyMailboxElementType(context, {reflectedOffset},
                                              semantic, outType)
             : TALOS_RT_EOF;
}

talos_rt_status talos_rt_cached_vpi_value_element_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 reflectedOwner,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept {
  VPIValueLayoutOwner owner;
  auto status =
      talos_rt_cached_vpi_value_layout_owner(context, reflectedOwner, &owner);
  if (status != TALOS_RT_OK) {
    if (outType)
      *outType = {};
    return outType ? status : TALOS_RT_INVALID_ARGUMENT;
  }
  return talos_rt_cached_vpi_value_element_type(context, owner, semantic,
                                                outType);
}

talos_rt_status talos_rt_cached_vpi_mailbox_element_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 typespec,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept {
  return talos_rt_cached_vpi_value_element_type(context, typespec, semantic,
                                                outType);
}

talos_rt_status talos_rt_cached_vpi_semantic_class_typespec(
    const talos_rt_context *context, talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outCursor) noexcept {
  if (!outCursor)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = {};
  const Database *database = cachedDatabase(context);
  if (!database || semantic.offset == 0 ||
      semantic.offset > database->semanticTypeCount)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t semanticIndex = static_cast<uint32_t>(semantic.offset - 1);
  uint64_t low = 0, high = database->semanticClassBindingCount;
  while (low < high) {
    uint64_t middle = low + (high - low) / 2;
    talos::reflection::SemanticClassBindingView binding(
        database->data + database->semanticClassBindings +
        middle * kSemanticClassBindingSize);
    if (binding.getSemanticType() < semanticIndex)
      low = middle + 1;
    else
      high = middle;
  }
  if (low == database->semanticClassBindingCount)
    return TALOS_RT_EOF;
  talos::reflection::SemanticClassBindingView binding(
      database->data + database->semanticClassBindings +
      low * kSemanticClassBindingSize);
  if (binding.getSemanticType() != semanticIndex)
    return TALOS_RT_EOF;
  return packedObjectReferenceOffset(
             *database, binding.getTypespecIndexAndTable(), outCursor->offset)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_DESIGN;
}

talos_rt_status talos_rt_cached_vpi_sequence_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 declaration,
    talos_rt_design_cursor_v1 &scope, uint32_t &scopeKind) noexcept {
  using namespace talos::reflection;
  const Database *database = cachedDatabase(context);
  uint32_t target = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, declaration.offset, target))
    return TALOS_RT_INVALID_HANDLE;
  // The image retains the scope's vpiSequenceDecl iteration relation.
  // Follow that exact membership in reverse for this decompilation query.
  scope = {};
  for (uint64_t index = 0; index != database->relationCount; ++index) {
    auto relation = relationAt(*database, index);
    auto source = relation.getSourceKindAndTable();
    if (relation.getSelector() != uint32_t(VPIObjectKind::SequenceDecl) ||
        relation.getTargetIndexAndTable() != target ||
        !relationSourceIsIterate(source))
      continue;
    if (scope.offset)
      return TALOS_RT_INVALID_DESIGN;
    scopeKind = unpackRelationSourceKind(source);
    scope.offset = tableOffset(*database, unpackRelationSourceTable(source),
                               relation.getSourceIndex());
  }
  return scope.offset ? TALOS_RT_OK : TALOS_RT_EOF;
}

talos_rt_status talos_rt_cached_vpi_type(const talos_rt_context *context,
                                         talos_rt_design_cursor_v1 cursor,
                                         uint32_t *outType) noexcept {
  if (!outType)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIType(*database, cursor, outType)
                  : TALOS_RT_INVALID_HANDLE;
}

bool talos_rt_cached_vpi_physical_assertion_instance(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t sourceKind, talos_rt_design_cursor_v1 &instance,
    uint32_t &instanceKind) noexcept {
  const Database *database = cachedDatabase(context);
  talos::reflection::TableKind table;
  uint32_t index = 0;
  return database &&
         relationSourceForCursor(*database, cursor.offset, table, index) &&
         physicalAssertionInstance(*database, table,
                                   database->data + cursor.offset, sourceKind,
                                   instance.offset, instanceKind);
}

talos_rt_status talos_rt_cached_vpi_fixed_property(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t selector, VPIFixedPropertyValue *outValue) noexcept {
  if (!outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database
             ? designVPIFixedProperty(*database, cursor, selector, outValue)
             : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_definition_member_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_cursor_v1 *outScope) noexcept {
  if (!outScope)
    return TALOS_RT_INVALID_ARGUMENT;
  *outScope = {};
  const Database *database = cachedDatabase(context);
  if (!database)
    return TALOS_RT_INVALID_HANDLE;
  uint32_t scope = 0, memberIndex = 0;
  const uint8_t *member = nullptr;
  if (!virtualMemberForCursor(*database, cursor.offset, scope, memberIndex,
                              member))
    return TALOS_RT_EOF;
  outScope->offset = database->scopes + uint64_t{scope} * kScopeSize;
  return TALOS_RT_OK;
}

std::optional<uint16_t> talos_rt_cached_vpi_timing_check_flags(
    const talos_rt_context *context, talos_rt_design_cursor_v1 check) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database || !isStaticObjectOffset(*database, check.offset) ||
      read16(database->data + check.offset + 28) !=
          uint32_t(talos::reflection::VPIObjectKind::Tchk))
    return std::nullopt;
  return read16(database->data + check.offset + 30);
}

std::optional<uint64_t> talos_rt_cached_vpi_primitive_delay_actor(
    const talos_rt_context *context, talos_rt_design_cursor_v1 gate) noexcept {
  const Database *database = cachedDatabase(context);
  if (!database || !isObjectOffset(*database, gate.offset))
    return std::nullopt;
  const uint8_t *record = database->data + gate.offset;
  if (recordKind(record) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
      recordVPIKind(record) != uint32_t(talos::reflection::VPIObjectKind::Gate))
    return std::nullopt;
  uint64_t actor = read64(record + 80);
  if (!actor || actor > database->objectCount)
    return std::nullopt;
  return read64(database->data + database->objects + (actor - 1) * kObjectSize +
                8);
}

talos_rt_status
talos_rt_cached_vpi_frozen_value(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 cursor,
                                 VPIFrozenValue *outValue) noexcept {
  if (!outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  uint32_t rootIndex = 0, ordinal = 0;
  const uint8_t *root = nullptr, *recipe = nullptr, *node = nullptr;
  if (database && expressionForCursor(*database, cursor.offset, rootIndex,
                                      ordinal, root, recipe, node)) {
    using Kind = talos::reflection::VPIObjectKind;
    auto kind = static_cast<Kind>(read16(node));
    return (kind == Kind::Constant ||
            talos::reflection::isVPILexicalFunctionCall(uint32_t(kind))) &&
                   read32(node + 4) != UINT32_MAX &&
                   expressionFrozen(*database, read32(node + 28), *outValue)
               ? TALOS_RT_OK
               : TALOS_RT_EOF;
  }
  uint32_t scope = 0, memberIndex = 0, specialization = 0;
  const uint8_t *member = nullptr;
  if (database &&
      virtualMemberForCursor(*database, cursor.offset, scope, memberIndex,
                             member, nullptr, &specialization))
    return findDefinitionParameterValue(*database, specialization, memberIndex,
                                        *outValue)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_HANDLE;
  uint32_t packedSource = 0;
  if (!database ||
      !packedObjectReferenceForCursor(*database, cursor.offset, packedSource))
    return TALOS_RT_INVALID_HANDLE;
  return findFrozenValue(*database, packedSource, *outValue)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_resolved_net_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t bitOffset, uint64_t bitWidth, uint32_t *outType) noexcept {
  if (!outType)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIResolvedNetType(*database, cursor, bitOffset,
                                             bitWidth, outType)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_vpi_net_delay(const talos_rt_context *context,
                              talos_rt_design_cursor_v1 cursor,
                              uint64_t bitOffset, uint64_t bitWidth,
                              VPINetDelayValue *outDelay) noexcept {
  if (!outDelay)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPINetDelay(*database, cursor, bitOffset, bitWidth,
                                      outDelay)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_statement_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outScope) noexcept {
  if (!outScope)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementScope(*database, statement, outScope)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_statement_enclosing_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outScope, bool *outStatement) noexcept {
  if (!outScope || !outStatement)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementEnclosingScope(*database, statement,
                                                     outScope, outStatement)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_statement_parent(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outParent) noexcept {
  if (!outParent)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementParent(*database, statement, outParent)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_cached_vpi_statement_owner(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outOwner) noexcept {
  if (!outOwner)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementOwner(*database, statement, outOwner)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_vpi_statement_is_scope(const talos_rt_context *context,
                                       talos_rt_design_cursor_v1 statement,
                                       bool *outIsScope) noexcept {
  if (!outIsScope)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementIsScope(*database, statement, outIsScope)
                  : TALOS_RT_INVALID_HANDLE;
}

talos_rt_status
talos_rt_cached_vpi_statement_is_protected(const talos_rt_context *context,
                                           talos_rt_design_cursor_v1 statement,
                                           bool *outIsProtected) noexcept {
  if (!outIsProtected)
    return TALOS_RT_INVALID_ARGUMENT;
  const Database *database = cachedDatabase(context);
  return database ? designVPIStatementIsProtected(*database, statement,
                                                  outIsProtected)
                  : TALOS_RT_INVALID_HANDLE;
}
